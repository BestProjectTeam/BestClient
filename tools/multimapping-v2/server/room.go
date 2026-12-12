package main

import (
	"bufio"
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	roomLimit    = 32
	editorsLimit = 8
	mapWidth     = 64
	mapHeight    = 64
	maxGroups    = 8
	maxLayers    = 16
	maxBatch     = 256
	maxRevisions = 24000
	maxLogBytes  = 32 << 20
	maxBodyBytes = 48 << 10
	pollBatch    = 64
	idleLease    = 30 * time.Second
)

var errConflict = errors.New("object changed")
var errQuota = errors.New("room limit reached")
var errStorage = errors.New("journal unavailable")

type Cell struct {
	X     int `json:"x"`
	Y     int `json:"y"`
	Tile  int `json:"tile"`
	Flags int `json:"flags,omitempty"`
}

type Group struct {
	ID      int    `json:"id"`
	Name    string `json:"name"`
	Version int    `json:"version"`
}

type Layer struct {
	ID      int                         `json:"id"`
	Group   int                         `json:"group"`
	Name    string                      `json:"name"`
	Version int                         `json:"version"`
	Tiles   [mapWidth * mapHeight]uint8 `json:"tiles"`
}

type Document struct {
	Groups []Group `json:"groups"`
	Layers []Layer `json:"layers"`
}

type Operation struct {
	Kind    string      `json:"kind"`
	ID      int         `json:"id,omitempty"`
	Group   int         `json:"group,omitempty"`
	Version int         `json:"version,omitempty"`
	Name    string      `json:"name,omitempty"`
	Cells   []Cell      `json:"cells,omitempty"`
	Patch   []PatchCell `json:"patch,omitempty"`
}

type Record struct {
	Rev    int       `json:"rev"`
	Member string    `json:"member"`
	Seq    int       `json:"seq"`
	Op     Operation `json:"op"`
}

type Room struct {
	presence                       presenceState
	mu                             sync.Mutex
	code                           string
	doc                            Document
	v                              []Record
	last                           map[string]Record
	leases                         map[string]time.Time
	polls                          map[string]bool
	changed                        chan struct{}
	file                           *os.File
	bytes                          int64
	fault                          bool
	native                         *NativeMap
	nativeWrites                   map[PatchKey]PatchValue
	activeNative                   *NativeMap
	checkpointRev, checkpointCount int
	nextCheckpoint                 *NativeMap
	undone                         map[int]bool
}

func token() (string, error) {
	var b [16]byte
	if _, err := rand.Read(b[:]); err != nil {
		return "", err
	}
	return hex.EncodeToString(b[:]), nil
}

func hexToken(s string, n int) bool {
	if len(s) != n {
		return false
	}
	for _, b := range []byte(s) {
		if b < '0' || b > '9' {
			if b < 'a' || b > 'f' {
				return false
			}
		}
	}
	return true
}

func memberID(secret string) string {
	h := sha256.Sum256([]byte(secret))
	return hex.EncodeToString(h[:])
}

func openRoom(path, code string, create bool) (*Room, error) {
	return openNativeRoom(path, code, create, nil)
}

func openNativeRoom(path, code string, create bool, native *NativeMap) (*Room, error) {
	flags := os.O_RDWR | os.O_APPEND
	if create {
		flags |= os.O_CREATE | os.O_EXCL
	}
	f, err := os.OpenFile(path, flags, 0600)
	if err != nil {
		return nil, err
	}
	r := &Room{code: code, native: native, activeNative: native, nativeWrites: make(map[PatchKey]PatchValue), undone: make(map[int]bool), file: f, doc: Document{Groups: []Group{{ID: 1, Name: "Main", Version: 1}},
		Layers: []Layer{{ID: 2, Group: 1, Name: "Tiles", Version: 1}}}, last: make(map[string]Record),
		leases: make(map[string]time.Time), polls: make(map[string]bool), changed: make(chan struct{})}
	if err := r.replay(path); err != nil {
		f.Close()
		if create {
			_ = os.Remove(path)
		}
		return nil, err
	}
	if create {
		d, err := os.Open(filepath.Dir(path))
		if err == nil {
			err = d.Sync()
			d.Close()
		}
		if err != nil {
			f.Close()
			_ = os.Remove(path)
			return nil, err
		}
	}
	return r, nil
}

func (r *Room) replay(path string) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	stat, err := f.Stat()
	if err != nil {
		return err
	}
	if stat.Size() > maxLogBytes {
		return errQuota
	}
	bw := bufio.NewReaderSize(f, maxBodyBytes+1024)
	for {
		b, err := bw.ReadSlice('\n')
		if err == io.EOF {
			if len(b) > 0 {
				if e := r.file.Truncate(r.bytes); e != nil {
					return e
				}
				if e := r.file.Sync(); e != nil {
					return e
				}
			}
			return nil
		}
		if err != nil {
			return err
		}
		var v Record
		if json.Unmarshal(b, &v) != nil || !hexToken(v.Member, 64) || v.Rev != len(r.v)+1 ||
			v.Seq != r.last[v.Member].Seq+1 || len(r.v) >= maxRevisions {
			return fmt.Errorf("invalid journal at byte %d", r.bytes)
		}
		op, e := r.validate(v.Op, v.Rev, v.Member, true)
		if e != nil {
			return fmt.Errorf("invalid journal operation: %w", e)
		}
		v.Op = op
		r.apply(v)
		r.bytes += int64(len(b))
	}
}

func (r *Room) group(id int) int {
	for i, g := range r.doc.Groups {
		if g.ID == id {
			return i
		}
	}
	return -1
}

func (r *Room) layer(id int) int {
	for i, l := range r.doc.Layers {
		if l.ID == id {
			return i
		}
	}
	return -1
}

func validName(s string) bool {
	if s == "" || len(s) > 32 || !utf8.ValidString(s) {
		return false
	}
	for _, c := range s {
		if unicode.IsControl(c) {
			return false
		}
	}
	return true
}

func (r *Room) validate(op Operation, rev int, member string, replay bool) (Operation, error) {
	if r.native != nil {
		return r.validateNative(op, rev, member, replay)
	}
	if len(op.Patch) != 0 {
		return op, errConflict
	}
	g, l := r.group(op.ID), r.layer(op.ID)
	nextID := rev + 2
	bad := errors.New("invalid operation")
	if op.Kind != "paint" && len(op.Cells) != 0 {
		return op, bad
	}
	switch op.Kind {
	case "add_group":
		if !validName(op.Name) {
			return op, bad
		}
		if len(r.doc.Groups) >= maxGroups {
			return op, errQuota
		}
		if (replay && op.ID != nextID) || (!replay && op.ID != 0) {
			return op, bad
		}
		op.ID = nextID
	case "add_layer":
		parent := r.group(op.Group)
		if parent < 0 || r.doc.Groups[parent].Version != op.Version {
			return op, errConflict
		}
		if !validName(op.Name) {
			return op, bad
		}
		if len(r.doc.Layers) >= maxLayers {
			return op, errQuota
		}
		if (replay && op.ID != nextID) || (!replay && op.ID != 0) {
			return op, bad
		}
		op.ID = nextID
	case "rename_group", "remove_group":
		if g < 0 || r.doc.Groups[g].Version != op.Version {
			return op, errConflict
		}
		if op.Kind == "rename_group" && !validName(op.Name) {
			return op, bad
		}
		if op.Kind == "remove_group" {
			if len(r.doc.Groups) < 2 {
				return op, errConflict
			}
			for _, l := range r.doc.Layers {
				if l.Group == op.ID {
					return op, errConflict
				}
			}
		}
	case "rename_layer", "remove_layer":
		if l < 0 || r.doc.Layers[l].Version != op.Version {
			return op, errConflict
		}
		if op.Kind == "rename_layer" && !validName(op.Name) {
			return op, bad
		}
		if op.Kind == "remove_layer" && len(r.doc.Layers) < 2 {
			return op, errConflict
		}
	case "paint":
		if l < 0 {
			return op, errConflict
		}
		if len(op.Cells) == 0 || len(op.Cells) > maxBatch {
			return op, bad
		}
		var seen [mapWidth * mapHeight]bool
		for _, c := range op.Cells {
			if c.X < 0 || c.X >= mapWidth || c.Y < 0 || c.Y >= mapHeight || c.Tile < 0 || c.Tile > 255 || c.Flags != 0 {
				return op, bad
			}
			i := c.Y*mapWidth + c.X
			if seen[i] {
				return op, bad
			}
			seen[i] = true
		}
	default:
		return op, bad
	}
	return op, nil
}

func (r *Room) apply(v Record) {
	o := v.Op
	switch o.Kind {
	case "native_checkpoint":
		r.checkpointRev = v.Rev
		r.checkpointCount++
		r.activeNative = r.nextCheckpoint
		r.nextCheckpoint = nil
		clear(r.nativeWrites)
		clear(r.undone)
	case "native_patch", "native_undo":
		for _, c := range o.Patch {
			r.nativeWrites[c.key()] = PatchValue{v.Rev, c.Tile, c.Flags, c.Aux}
		}
		if o.Kind == "native_undo" {
			r.undone[o.Version] = true
		}
	case "native_paint":
		for _, c := range o.Cells {
			r.nativeWrites[PatchKey{o.ID, c.X, c.Y}] = PatchValue{v.Rev, c.Tile, c.Flags, 0}
		}
	case "add_group":
		r.doc.Groups = append(r.doc.Groups, Group{ID: o.ID, Name: o.Name, Version: 1})
	case "add_layer":
		r.doc.Groups[r.group(o.Group)].Version++
		r.doc.Layers = append(r.doc.Layers, Layer{ID: o.ID, Group: o.Group, Name: o.Name, Version: 1})
	case "rename_group":
		g := &r.doc.Groups[r.group(o.ID)]
		g.Name = o.Name
		g.Version++
	case "remove_group":
		i := r.group(o.ID)
		r.doc.Groups = append(r.doc.Groups[:i], r.doc.Groups[i+1:]...)
	case "rename_layer":
		l := &r.doc.Layers[r.layer(o.ID)]
		l.Name = o.Name
		l.Version++
	case "remove_layer":
		i := r.layer(o.ID)
		r.doc.Groups[r.group(r.doc.Layers[i].Group)].Version++
		r.doc.Layers = append(r.doc.Layers[:i], r.doc.Layers[i+1:]...)
	case "paint":
		l := &r.doc.Layers[r.layer(o.ID)]
		for _, c := range o.Cells {
			l.Tiles[c.Y*mapWidth+c.X] = uint8(c.Tile)
		}
	}
	r.v = append(r.v, v)
	r.last[v.Member] = v
}

func equivalentRetry(o, canonical Operation) bool {
	if o.Kind == "add_group" || o.Kind == "add_layer" {
		canonical.ID = 0
	}
	if o.Kind == "native_undo" && len(o.Patch) == 0 {
		canonical.Patch = nil
	}
	left, _ := json.Marshal(o)
	right, _ := json.Marshal(canonical)
	return bytes.Equal(left, right)
}

func (r *Room) submit(member string, seq int, op Operation) (Record, error) {
	r.mu.Lock()
	defer r.mu.Unlock()
	var empty Record
	if n := r.last[member]; seq == n.Seq && seq > 0 {
		if !equivalentRetry(op, n.Op) {
			return empty, errConflict
		}
		return n, nil
	} else if seq != n.Seq+1 {
		return empty, errConflict
	}
	return r.commit(member, seq, op)
}

func (r *Room) commit(member string, seq int, op Operation) (Record, error) {
	var empty Record
	if r.fault {
		return empty, errStorage
	}
	if len(r.v) >= maxRevisions {
		return empty, errQuota
	}
	rev := len(r.v) + 1
	o, err := r.validate(op, rev, member, false)
	if err != nil {
		return empty, err
	}
	rec := Record{Rev: rev, Member: member, Seq: seq, Op: o}
	b, err := json.Marshal(rec)
	if err != nil {
		return empty, err
	}
	b = append(b, '\n')
	if r.bytes+int64(len(b)) > maxLogBytes {
		return empty, errQuota
	}
	if n, e := r.file.Write(b); e != nil || n != len(b) {
		r.fault = true
		if r.file.Truncate(r.bytes) == nil {
			_ = r.file.Sync()
		}
		return empty, errStorage
	}
	if r.file.Sync() != nil {
		r.fault = true
		if r.file.Truncate(r.bytes) == nil {
			_ = r.file.Sync()
		}
		return empty, errStorage
	}
	r.bytes += int64(len(b))
	r.apply(rec)
	close(r.changed)
	r.changed = make(chan struct{})
	return rec, nil
}

func (r *Room) touch(member string, join bool) bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	now := time.Now()
	for id, last := range r.leases {
		if now.Sub(last) > idleLease {
			delete(r.leases, id)
		}
	}
	if _, ok := r.leases[member]; !ok {
		if !join || len(r.leases) >= editorsLimit {
			return false
		}
	}
	r.leases[member] = now
	return true
}

func parseRev(s string) (int, error) {
	i, err := strconv.Atoi(s)
	if err != nil || i < 0 || i > maxRevisions {
		return 0, errors.New("invalid revision")
	}
	return i, nil
}
