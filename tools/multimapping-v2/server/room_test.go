package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"sync"
	"testing"
)

type testClient struct {
	secret string
	seq    int
}

func tc() testClient {
	key, err := token()
	if err != nil {
		panic(err)
	}
	return testClient{key, 1}
}

func (c *testClient) call(handler http.Handler, method, path string, body any) *httptest.ResponseRecorder {
	b, _ := json.Marshal(body)
	r := httptest.NewRequest(method, path, bytes.NewReader(b))
	r.Header.Set("Authorization", "Bearer "+c.secret)
	w := httptest.NewRecorder()
	handler.ServeHTTP(w, r)
	return w
}

func (c *testClient) submit(h http.Handler, p string, op Operation, status int, t *testing.T) Record {
	t.Helper()
	w := c.call(h, "POST", p+"/ops", map[string]any{"seq": c.seq, "op": op})
	if w.Code != status {
		t.Fatalf("write: got %d expected %d: %s", w.Code, status, w.Body.String())
	}
	var v Record
	if status == 200 {
		if err := json.Unmarshal(w.Body.Bytes(), &v); err != nil {
			t.Fatal(err)
		}
		c.seq++
	}
	return v
}

func createTestRoom(t *testing.T, s *server, c *testClient) string {
	t.Helper()
	w := c.call(s, "POST", "/v2/rooms", struct{}{})
	var a struct {
		Room     string   `json:"room"`
		Snapshot Snapshot `json:"snapshot"`
	}
	if w.Code != 201 || json.Unmarshal(w.Body.Bytes(), &a) != nil || a.Snapshot.Rev != 0 {
		t.Fatalf("create: %d %s", w.Code, w.Body.String())
	}
	return "/v2/rooms/" + a.Room
}

func (tester *testClient) join(t *testing.T, s *server, p string, status int) Snapshot {
	t.Helper()
	w := tester.call(s, "POST", p+"/join", struct{}{})
	var a Snapshot
	if w.Code != status || status == 200 && json.Unmarshal(w.Body.Bytes(), &a) != nil {
		t.Fatalf("join: %d %s", w.Code, w.Body.String())
	}
	return a
}

func TestConflictReplayAndRestart(t *testing.T) {
	dir := t.TempDir()
	s, err := newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer func() { s.close() }()
	a, b := tc(), tc()
	p := createTestRoom(t, s, &a)
	original := b.join(t, s, p, 200)
	if original.Hash == "" || len(original.Doc.Layers) != 1 {
		t.Fatal(original)
	}
	o := Operation{Kind: "paint", ID: 2, Cells: []Cell{{2, 5, 4, 0}}}
	first := a.submit(s, p, o, 200, t)
	a.seq--
	if retry := a.submit(s, p, o, 200, t); retry.Rev != first.Rev {
		t.Fatal("duplicate changed revision")
	}
	b.submit(s, p, Operation{Kind: "paint", ID: 2, Cells: []Cell{{2, 5, 7, 0}}}, 200, t)
	a.submit(s, p, Operation{Kind: "rename_layer", ID: 2, Version: 1, Name: "Alpha"}, 200, t)
	b.submit(s, p, Operation{Kind: "remove_layer", ID: 2, Version: 1}, 409, t)
	v := b.submit(s, p, Operation{Kind: "add_group", Name: "Background"}, 200, t)
	b.submit(s, p, Operation{Kind: "add_layer", Group: v.Op.ID, Version: 1, Name: "Layer"}, 200, t)
	a.submit(s, p, Operation{Kind: "add_layer", Group: v.Op.ID, Version: 1, Name: "Stale"}, 409, t)
	want := b.join(t, s, p, 200)
	if want.Rev != 5 || want.Doc.Layers[0].Tiles[5*mapWidth+2] != 7 {
		t.Fatal("wrong final state")
	}
	s.close()
	s, err = newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	w := a.call(s, "POST", p+"/resume?after=1", struct{}{})
	if w.Code != 204 {
		t.Fatal(w.Code, w.Body.String())
	}
	ev := a.call(s, "GET", p+"/events?after=1", nil)
	var rows []Record
	if ev.Code != 200 || json.Unmarshal(ev.Body.Bytes(), &rows) != nil || len(rows) != 4 || rows[0].Rev != 2 || rows[3].Rev != 5 {
		t.Fatal(ev.Code, ev.Body.String())
	}
	got := a.join(t, s, p, 200)
	if got.Hash != want.Hash || got.Rev != want.Rev || got.NextSeq != 3 {
		t.Fatal("restart lost state")
	}
}

func TestEightConcurrentEditorsAndNinth(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	a := make([]testClient, 8)
	for i := range a {
		a[i] = tc()
	}
	p := createTestRoom(t, s, &a[0])
	for i := 1; i < len(a); i++ {
		a[i].join(t, s, p, 200)
	}
	ninth := tc()
	ninth.join(t, s, p, 409)
	var wg sync.WaitGroup
	for i := range a {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			for x := 0; x < 12; x++ {
				a[i].submit(s, p, Operation{Kind: "paint", ID: 2, Cells: []Cell{{x, i, i + 1, 0}}}, 200, t)
			}
		}(i)
	}
	wg.Wait()
	base := a[0].join(t, s, p, 200)
	if base.Rev != 96 {
		t.Fatal(base.Rev)
	}
	for i := range a {
		snap := a[i].join(t, s, p, 200)
		if snap.Hash != base.Hash || snap.NextSeq != 13 {
			t.Fatal("divergence", i)
		}
		for x := 0; x < 12; x++ {
			if snap.Doc.Layers[0].Tiles[i*mapWidth+x] != uint8(i+1) {
				t.Fatal("lost cell", x, i)
			}
		}
	}
	for start, want := range map[int]int{0: 64, 64: 32} {
		w := a[0].call(s, "GET", fmt.Sprintf("%s/events?after=%d", p, start), nil)
		var records []Record
		if w.Code != 200 || json.Unmarshal(w.Body.Bytes(), &records) != nil || len(records) != want {
			t.Fatal("bad catch-up")
		}
		for i, v := range records {
			if v.Rev != start+i+1 {
				t.Fatal("wrong sequence")
			}
		}
	}
	if a[4].call(s, "POST", p+"/leave", struct{}{}).Code != 204 {
		t.Fatal("leave failed")
	}
	ninth.join(t, s, p, 200)
}

func TestInterruptedJournalAndWriteFailure(t *testing.T) {
	dir := t.TempDir()
	s, err := newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	a := tc()
	p := createTestRoom(t, s, &a)
	o := Operation{Kind: "paint", ID: 2, Cells: []Cell{{1, 1, 42, 0}}}
	a.submit(s, p, o, 200, t)
	s.close()
	name := filepath.Join(dir, filepath.Base(p)+".log")
	f, err := os.OpenFile(name, os.O_WRONLY|os.O_APPEND, 0600)
	if err != nil {
		t.Fatal(err)
	}
	if _, err = io.WriteString(f, "partial"); err != nil {
		t.Fatal(err)
	}
	f.Close()
	s, err = newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	if r := a.join(t, s, p, 200); r.Rev != 1 || r.Doc.Layers[0].Tiles[mapWidth+1] != 42 {
		t.Fatal("truncated valid prefix")
	}
	r := s.rooms[filepath.Base(p)]
	r.file.Close()
	a.submit(s, p, o, 503, t)
	if sn := a.join(t, s, p, 200); sn.Rev != 1 {
		t.Fatal("acknowledged failed write")
	}
}

func TestRejectedInvalidEditLeavesRevisionUnchanged(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	a := tc()
	p := createTestRoom(t, s, &a)
	a.submit(s, p, Operation{Kind: "paint", ID: 999, Cells: []Cell{{0, 0, 1, 0}}}, 409, t)
	a.submit(s, p, Operation{Kind: "paint", ID: 2, Cells: []Cell{{0, 0, 1, 0}, {0, 0, 2, 0}}}, 400, t)
	if a.join(t, s, p, 200).Rev != 0 {
		t.Fatal("invalid edit was recorded")
	}
}
