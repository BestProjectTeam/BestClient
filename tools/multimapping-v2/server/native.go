package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"net/http"
	"os"
	"time"
)

const maxMapBytes = 8 << 20
const maxManifestBytes = 16 << 10
const maxNativeLayers = 128
const maxSide = 2048
const maxNativeSeed = 4 + maxManifestBytes + maxMapBytes

type NativeLayer struct {
	ID     int `json:"id"`
	Width  int `json:"width"`
	Height int `json:"height"`
	Kind   int `json:"kind,omitempty"`
}
type NativeMap struct {
	Layers []NativeLayer `json:"layers"`
	Map    []byte        `json:"-"`
	Hash   string        `json:"-"`
}

func decodeNative(seed []byte) (*NativeMap, error) {
	bad := errors.New("invalid map seed")
	if len(seed) < 4 || len(seed) > maxNativeSeed {
		return nil, bad
	}
	n := int(binary.BigEndian.Uint32(seed))
	if n < 1 || n > maxManifestBytes || n > len(seed)-4 {
		return nil, bad
	}
	m := &NativeMap{Map: seed[4+n:]}
	if len(m.Map) < 36 || len(m.Map) > maxMapBytes || string(m.Map[:4]) != "DATA" {
		return nil, bad
	}
	d := json.NewDecoder(bytes.NewReader(seed[4 : 4+n]))
	d.DisallowUnknownFields()
	if err := d.Decode(m); err != nil || d.Decode(new(any)) != io.EOF || len(m.Layers) < 1 || len(m.Layers) > maxNativeLayers {
		return nil, bad
	}
	var kinds [7]bool
	var w, h int
	for i, l := range m.Layers {
		if l.ID != i+1 || l.Width < 1 || l.Height < 1 || l.Width > maxSide || l.Height > maxSide || l.Kind < 0 || l.Kind >= len(kinds) || l.Kind != 0 && kinds[l.Kind] {
			return nil, bad
		}
		kinds[l.Kind] = true
		if l.Kind != 0 {
			if w != 0 && (w != l.Width || h != l.Height) {
				return nil, bad
			}
			w, h = l.Width, l.Height
		}
	}
	if kinds[1] != kinds[2] {
		return nil, bad
	}
	digest := sha256.Sum256(m.Map)
	m.Hash = hex.EncodeToString(digest[:])
	return m, nil
}

func readNative(path string) (*NativeMap, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	data, err := io.ReadAll(io.LimitReader(f, maxNativeSeed+1))
	if err != nil {
		return nil, err
	}
	return decodeNative(data)
}

func writeNative(path string, seed []byte) (ret error) {
	f, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, 0600)
	if err != nil {
		return err
	}
	defer func() {
		if ret != nil {
			_ = os.Remove(path)
		}
	}()
	_, err = f.Write(seed)
	if err == nil {
		err = f.Sync()
	}
	closeErr := f.Close()
	return errors.Join(err, closeErr)
}

func roomTransferTimeout(w http.ResponseWriter) {
	c := http.NewResponseController(w)
	until := time.Now().Add(35 * time.Second)
	_ = c.SetReadDeadline(until)
	_ = c.SetWriteDeadline(until)
}

func (s *server) createNative(w http.ResponseWriter, h *http.Request, member string) {
	select {
	case s.seeds <- struct{}{}:
		defer func() { <-s.seeds }()
	default:
		reject(w, 503, "map upload busy")
		return
	}
	roomTransferTimeout(w)
	seed, err := io.ReadAll(http.MaxBytesReader(w, h.Body, maxNativeSeed))
	if err != nil {
		reject(w, 413, "map seed too large or incomplete")
		return
	}
	native, err := decodeNative(seed)
	if err != nil {
		reject(w, 400, "invalid map seed")
		return
	}
	r, err := s.createRoom(native, seed)
	if err != nil {
		reject(w, 503, "could not create room")
		return
	}
	r.touch(member, true)
	jsonResponse(w, 201, r.nativeState())
}

type NativeState struct {
	Room     string        `json:"room"`
	Revision int           `json:"rev"`
	Hash     string        `json:"hash"`
	Layers   []NativeLayer `json:"layers"`
}

func (r *Room) nativeState() NativeState {
	r.mu.Lock()
	defer r.mu.Unlock()
	return NativeState{r.code, len(r.v), r.native.Hash, r.native.Layers}
}

func (m *NativeMap) validate(o Operation) error {
	bad := errors.New("invalid native paint")
	if o.Kind != "native_paint" || o.ID < 1 || o.ID > len(m.Layers) || o.Group != 0 ||
		o.Version != 0 || o.Name != "" || len(o.Patch) != 0 || len(o.Cells) < 1 || len(o.Cells) > maxBatch {
		return bad
	}
	l := m.Layers[o.ID-1]
	if l.Kind != 0 {
		return bad
	}
	seen := make(map[int]bool, len(o.Cells))
	for _, c := range o.Cells {
		i := c.Y*l.Width + c.X
		if c.X < 0 || c.X >= l.Width || c.Y < 0 || c.Y >= l.Height ||
			c.Tile < 0 || c.Tile > 255 || c.Flags < 0 || c.Flags & ^11 != 0 || seen[i] {
			return bad
		}
		seen[i] = true
	}
	return nil
}
