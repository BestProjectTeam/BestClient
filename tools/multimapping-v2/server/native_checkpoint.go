package main

import (
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strconv"
)

const checkpointLimit = 4

func (r *Room) checkpointPath(revision int) string {
	return r.file.Name() + ".checkpoint." + strconv.Itoa(revision)
}

func (r *Room) validateCheckpoint(op Operation, rev int, replay bool) error {
	if op.ID != 1 || op.Version != rev-1 || op.Group != 0 || len(op.Cells) != 0 || len(op.Patch) != 0 || !hexToken(op.Name, 64) {
		return errConflict
	}
	if r.checkpointCount >= checkpointLimit {
		return errQuota
	}
	if replay {
		next, err := readNative(r.checkpointPath(rev))
		if err != nil || next.Hash != op.Name {
			return errStorage
		}
		r.nextCheckpoint = &NativeMap{Layers: next.Layers, Hash: next.Hash}
	}
	if r.nextCheckpoint == nil || r.nextCheckpoint.Hash != op.Name {
		return errStorage
	}
	return nil
}

func (r *Room) saveCheckpoint(member string, seq, base int, next *NativeMap, seed []byte) (Record, error) {
	r.mu.Lock()
	defer r.mu.Unlock()
	op := Operation{Kind: "native_checkpoint", ID: 1, Version: base, Name: next.Hash}
	last := r.last[member]
	if last.Seq == seq && seq > 0 && equivalentRetry(op, last.Op) {
		return last, nil
	}
	if seq != last.Seq+1 || base != len(r.v) {
		return Record{}, errConflict
	}
	if r.checkpointCount >= checkpointLimit || len(r.v) >= maxRevisions {
		return Record{}, errQuota
	}
	if r.fault {
		return Record{}, errStorage
	}
	path := r.checkpointPath(base + 1)
	if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
		return Record{}, errStorage
	}
	if err := writeNative(path, seed); err != nil {
		return Record{}, errStorage
	}
	dir, err := os.Open(filepath.Dir(path))
	if err == nil {
		err = dir.Sync()
		dir.Close()
	}
	if err != nil {
		_ = os.Remove(path)
		return Record{}, errStorage
	}
	r.nextCheckpoint = &NativeMap{Layers: next.Layers, Hash: next.Hash}
	rec, err := r.commit(member, seq, op)
	r.nextCheckpoint = nil
	if err != nil {
		_ = os.Remove(path)
	}
	return rec, err
}

func (s *server) checkpoint(w http.ResponseWriter, h *http.Request, r *Room, member string) {
	switch h.Method {
	case http.MethodPost:
		select {
		case s.seeds <- struct{}{}:
			defer func() { <-s.seeds }()
		default:
			reject(w, 503, "map upload busy")
			return
		}
		base, e := parseRev(h.URL.Query().Get("after"))
		seq, e2 := parseRev(h.URL.Query().Get("seq"))
		if e != nil || e2 != nil || seq < 1 {
			reject(w, 400, "bad version")
			return
		}
		roomTransferTimeout(w)
		seed, err := io.ReadAll(http.MaxBytesReader(w, h.Body, maxNativeSeed))
		if err != nil {
			reject(w, 413, "map seed too large or incomplete")
			return
		}
		next, err := decodeNative(seed)
		if err != nil {
			reject(w, 400, "invalid map seed")
			return
		}
		v, err := r.saveCheckpoint(member, seq, base, next, seed)
		switch err {
		case nil:
			jsonResponse(w, 200, v)
		case errConflict:
			reject(w, 409, "room changed")
		case errQuota:
			reject(w, 507, "checkpoint limit reached")
		default:
			reject(w, 503, "checkpoint unavailable")
		}
	case http.MethodGet:
		rev, err := parseRev(h.URL.Query().Get("rev"))
		r.mu.Lock()
		valid := err == nil && rev >= 1 && rev <= len(r.v) && r.v[rev-1].Op.Kind == "native_checkpoint"
		r.mu.Unlock()
		if !valid {
			reject(w, 404, "checkpoint not found")
			return
		}
		f, err := os.Open(r.checkpointPath(rev))
		if err != nil {
			reject(w, 503, "checkpoint unavailable")
			return
		}
		defer f.Close()
		info, err := f.Stat()
		if err != nil || info.Size() > maxNativeSeed {
			reject(w, 503, "invalid checkpoint")
			return
		}
		w.Header().Set("Content-Type", "application/octet-stream")
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("Content-Length", strconv.FormatInt(info.Size(), 10))
		roomTransferTimeout(w)
		_, _ = io.CopyN(w, f, info.Size())
	default:
		reject(w, 405, "method not allowed")
	}
}
