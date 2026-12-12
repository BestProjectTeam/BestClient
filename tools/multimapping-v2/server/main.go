package main

import (
	"crypto/sha256"
	"crypto/subtle"
	"encoding/hex"
	"encoding/json"
	"errors"
	"flag"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

type server struct {
	mu        sync.Mutex
	dir       string
	rooms     map[string]*Room
	gate      chan struct{}
	seeds     chan struct{}
	accessKey string
}

type Snapshot struct {
	Rev     int      `json:"rev"`
	Width   int      `json:"width"`
	Height  int      `json:"height"`
	NextSeq int      `json:"next_seq"`
	Hash    string   `json:"hash"`
	Doc     Document `json:"doc"`
}

func (r *Room) snapshot(member string) Snapshot {
	r.mu.Lock()
	defer r.mu.Unlock()
	doc := Document{append([]Group(nil), r.doc.Groups...), append([]Layer(nil), r.doc.Layers...)}
	data, _ := json.Marshal(doc)
	hash := sha256.Sum256(data)
	return Snapshot{len(r.v), mapWidth, mapHeight, r.last[member].Seq + 1, hex.EncodeToString(hash[:]), doc}
}

func newServer(dir string) (*server, error) {
	if err := os.MkdirAll(dir, 0700); err != nil {
		return nil, err
	}
	files, err := os.ReadDir(dir)
	if err != nil {
		return nil, err
	}
	s := &server{dir: dir, rooms: make(map[string]*Room), gate: make(chan struct{}, 128), seeds: make(chan struct{}, 2)}
	for _, e := range files {
		nativeLog := strings.HasSuffix(e.Name(), ".native.log")
		code := strings.TrimSuffix(strings.TrimSuffix(e.Name(), ".log"), ".native")
		if !e.Type().IsRegular() || !strings.HasSuffix(e.Name(), ".log") || !hexToken(code, 32) {
			continue
		}
		if len(s.rooms) >= roomLimit {
			err = errQuota
			break
		}
		var r *Room
		path := filepath.Join(dir, e.Name())
		var native *NativeMap
		if nativeLog {
			native, err = readNative(path + ".mapseed")
			if err != nil {
				log.Printf("skipping room %s: base map unavailable: %v", code, err)
				err = nil
				continue
			}
		}
		if s.rooms[code] != nil {
			log.Printf("skipping duplicate room %s", code)
			continue
		}
		r, err = openNativeRoom(path, code, false, native)
		if err != nil {
			log.Printf("skipping room %s: journal unavailable: %v", code, err)
			err = nil
			continue
		}
		s.rooms[code] = r
	}
	if err != nil {
		s.close()
		return nil, err
	}
	return s, nil
}

func (s *server) close() {
	for _, r := range s.rooms {
		if r != nil {
			r.file.Close()
		}
	}
}

func (s *server) create() (*Room, error) { return s.createRoom(nil, nil) }

func (s *server) createRoom(native *NativeMap, seed []byte) (*Room, error) {
	code, err := token()
	if err != nil {
		return nil, err
	}
	s.mu.Lock()
	_, exists := s.rooms[code]
	if len(s.rooms) >= roomLimit || exists {
		s.mu.Unlock()
		return nil, errQuota
	}
	s.rooms[code] = nil
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		if s.rooms[code] == nil {
			delete(s.rooms, code)
		}
		s.mu.Unlock()
	}()

	path := filepath.Join(s.dir, code+".log")
	if native != nil {
		path = filepath.Join(s.dir, code+".native.log")
		if err := writeNative(path+".mapseed", seed); err != nil {
			return nil, err
		}
	}
	r, err := openNativeRoom(path, code, true, native)
	if err != nil && native != nil {
		_ = os.Remove(path + ".mapseed")
	}
	if err == nil {
		s.mu.Lock()
		s.rooms[code] = r
		s.mu.Unlock()
	}
	return r, err
}

func jsonResponse(w http.ResponseWriter, status int, data any) {
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(data)
}

func reject(w http.ResponseWriter, code int, label string) {
	jsonResponse(w, code, map[string]string{"error": label})
}

func readJSON(w http.ResponseWriter, r *http.Request, v any) error {
	d := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBodyBytes))
	d.DisallowUnknownFields()
	if err := d.Decode(v); err != nil {
		return err
	}
	if d.Decode(new(any)) != io.EOF {
		return errors.New("trailing data")
	}
	return nil
}

func (s *server) ServeHTTP(w http.ResponseWriter, h *http.Request) {
	if h.URL.Path == "/healthz" && h.Method == http.MethodGet {
		w.WriteHeader(204)
		return
	}
	if s.accessKey != "" && subtle.ConstantTimeCompare([]byte(s.accessKey), []byte(h.Header.Get("X-Multimapping-Key"))) != 1 {
		reject(w, 401, "deployment key required")
		return
	}
	select {
	case s.gate <- struct{}{}:
		defer func() { <-s.gate }()
	default:
		reject(w, 503, "busy")
		return
	}
	secret := strings.TrimPrefix(h.Header.Get("Authorization"), "Bearer ")
	if !strings.HasPrefix(h.Header.Get("Authorization"), "Bearer ") || !hexToken(secret, 32) {
		reject(w, 401, "member credential required")
		return
	}
	member := memberID(secret)
	if h.Method == http.MethodPost && h.URL.Path == "/v2/rooms" {
		var body struct{}
		if readJSON(w, h, &body) != nil {
			reject(w, 400, "bad request")
			return
		}
		r, err := s.create()
		if err != nil {
			reject(w, 503, "could not create room")
			return
		}
		r.touch(member, true)
		jsonResponse(w, 201, struct {
			Room     string   `json:"room"`
			Snapshot Snapshot `json:"snapshot"`
		}{r.code, r.snapshot(member)})
		return
	}
	if h.Method == http.MethodPost && h.URL.Path == "/v2/native-rooms" {
		s.createNative(w, h, member)
		return
	}
	p := strings.Split(h.URL.Path, "/")
	if len(p) != 5 || p[1] != "v2" || (p[2] != "rooms" && p[2] != "native-rooms") || !hexToken(p[3], 32) {
		reject(w, 404, "room not found")
		return
	}
	s.mu.Lock()
	r := s.rooms[p[3]]
	s.mu.Unlock()
	if r == nil || (p[2] == "native-rooms") != (r.native != nil) {
		reject(w, 404, "room not found")
		return
	}
	if h.Method == http.MethodPost && p[4] == "join" {
		if !r.touch(member, true) {
			reject(w, 409, "room full")
			return
		}
		if r.native != nil {
			jsonResponse(w, 200, r.nativeState())
			return
		}
		jsonResponse(w, 200, r.snapshot(member))
		return
	}
	if h.Method == http.MethodPost && p[4] == "resume" {
		after, err := parseRev(h.URL.Query().Get("after"))
		r.mu.Lock()
		valid := err == nil && after <= len(r.v)
		r.mu.Unlock()
		if !valid {
			reject(w, 409, "revision no longer available")
			return
		}
		if !r.touch(member, true) {
			reject(w, 409, "room full")
			return
		}
		if r.native != nil {
			jsonResponse(w, 200, r.nativeState())
			return
		}
		w.WriteHeader(204)
		return
	}
	if !r.touch(member, false) {
		reject(w, 403, "join the room first")
		return
	}
	switch {
	case p[4] == "presence" && r.native != nil:
		r.servePresence(w, h, member)
	case p[4] == "checkpoint" && r.native != nil:
		s.checkpoint(w, h, r, member)
	case h.Method == http.MethodGet && p[4] == "map" && r.native != nil:
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("Content-Type", "application/octet-stream")
		roomTransferTimeout(w)
		_, _ = w.Write(r.native.Map)
	case h.Method == http.MethodGet && p[4] == "events":
		s.events(w, h, r, member)
	case h.Method == http.MethodPost && p[4] == "ops":
		var input struct {
			Seq int       `json:"seq"`
			Op  Operation `json:"op"`
		}
		if readJSON(w, h, &input) != nil || input.Seq < 1 || input.Seq > maxRevisions {
			reject(w, 400, "bad operation")
			return
		}
		rec, err := r.submit(member, input.Seq, input.Op)
		switch {
		case err == nil:
			jsonResponse(w, 200, rec)
		case errors.Is(err, errConflict):
			reject(w, 409, "object or operation sequence changed")
		case errors.Is(err, errQuota):
			reject(w, 507, "room limit reached")
		case errors.Is(err, errStorage):
			reject(w, 503, "journal unavailable")
		default:
			reject(w, 400, "bad operation")
		}
	case h.Method == http.MethodPost && p[4] == "leave":
		r.mu.Lock()
		delete(r.leases, member)
		if _, ok := r.presence.peers[member]; ok {
			delete(r.presence.peers, member)
			delete(r.presence.probes, member)
			r.presence.signal()
		}
		r.mu.Unlock()
		w.WriteHeader(204)
	default:
		reject(w, 404, "unknown operation")
	}
}

func (s *server) events(w http.ResponseWriter, h *http.Request, r *Room, member string) {
	after, err := parseRev(h.URL.Query().Get("after"))
	if err != nil {
		reject(w, 400, "bad revision")
		return
	}
	r.mu.Lock()
	if r.polls[member] {
		r.mu.Unlock()
		reject(w, 409, "poll already open")
		return
	}
	r.polls[member] = true
	r.mu.Unlock()
	defer func() { r.mu.Lock(); delete(r.polls, member); r.mu.Unlock() }()
	deadline := time.NewTimer(2 * time.Second)
	defer deadline.Stop()
	for {
		r.mu.Lock()
		switch {
		case after > len(r.v):
			r.mu.Unlock()
			reject(w, 409, "revision ahead of room")
			return
		case after < len(r.v):
			batch := pollBatch
			if r.native != nil {
				batch = 16
			}
			end := min(len(r.v), after+batch)
			if r.native != nil {
				cells := 0
				for i := after; i < end; i++ {
					cells += len(r.v[i].Op.Patch) + len(r.v[i].Op.Cells)
					if cells > 1024 {
						end = i
						break
					}
					if r.v[i].Op.Kind == "native_checkpoint" {
						end = i + 1
						break
					}
				}
			}
			rows := append([]Record(nil), r.v[after:end]...)
			r.mu.Unlock()
			jsonResponse(w, 200, rows)
			return
		}
		changed := r.changed
		r.mu.Unlock()
		select {
		case <-changed:
		case <-h.Context().Done():
			return
		case <-deadline.C:
			jsonResponse(w, 200, []Record{})
			return
		}
	}
}

func main() {
	addr := flag.String("listen", "127.0.0.1:17834", "loopback address for the development HTTP service")
	dir := flag.String("data", "multimapping-data", "private directory for room journals")
	keyFile := flag.String("access-key-file", "", "optional file containing the private deployment access key")
	flag.Parse()
	host, _, err := net.SplitHostPort(*addr)
	ip := net.ParseIP(host)
	if err != nil || ip == nil || !ip.IsLoopback() {
		log.Fatal("prototype must bind to loopback")
	}
	s, err := newServer(*dir)
	if err != nil {
		log.Fatal(err)
	}
	defer s.close()
	if *keyFile != "" {
		f, err := os.Open(*keyFile)
		if err != nil {
			log.Fatal(err)
		}
		b, err := io.ReadAll(io.LimitReader(f, 130))
		f.Close()
		if err != nil || len(b) >= 130 {
			log.Fatal("could not read deployment key")
		}
		s.accessKey = strings.TrimSpace(string(b))
		if !hexToken(s.accessKey, 64) {
			log.Fatal("deployment key must be 64 lowercase hex digits")
		}
	}
	server := http.Server{Addr: *addr, Handler: s, ReadHeaderTimeout: 3 * time.Second,
		ReadTimeout: 5 * time.Second, WriteTimeout: 8 * time.Second, IdleTimeout: 25 * time.Second, MaxHeaderBytes: 4096}
	log.Printf("Multimapping prototype on %s", *addr)
	log.Fatal(server.ListenAndServe())
}
