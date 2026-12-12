package main

import (
	"bytes"
	"encoding/binary"
	"encoding/json"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"testing"
)

func testSeed(manifest string) []byte {
	seed := binary.BigEndian.AppendUint32(nil, uint32(len(manifest)))
	seed = append(seed, manifest...)
	return append(seed, append([]byte("DATA"), make([]byte, 64)...)...)
}

func testCreateNative(t *testing.T, s *server, c testClient, seed []byte, status int) NativeState {
	t.Helper()
	r := httptest.NewRequest("POST", "/v2/native-rooms", bytes.NewReader(seed))
	r.Header.Set("Authorization", "Bearer "+c.secret)
	w := httptest.NewRecorder()
	s.ServeHTTP(w, r)
	var state NativeState
	if w.Code != status || status == 201 && json.Unmarshal(w.Body.Bytes(), &state) != nil {
		t.Fatalf("native create: %d %s", w.Code, w.Body.String())
	}
	return state
}

func TestNativeSeedPaintLateJoinAndRestart(t *testing.T) {
	dir := t.TempDir()
	s, err := newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer func() {
		if s != nil {
			s.close()
		}
	}()
	seed := testSeed(`{"layers":[{"id":1,"width":1024,"height":512},{"id":2,"width":128,"height":192}]}`)
	bad := testSeed(`{"layers":[{"id":2,"width":1024,"height":512}]}`)
	a, b := tc(), tc()
	testCreateNative(t, s, a, bad, 400)
	initial := testCreateNative(t, s, a, seed, 201)
	path := "/v2/native-rooms/" + initial.Room
	if initial.Revision != 0 || !hexToken(initial.Hash, 64) {
		t.Fatal(initial)
	}
	if r := b.call(s, "GET", path+"/map", nil); r.Code != 403 {
		t.Fatal("seed accessible before join")
	}
	if r := a.call(s, "POST", "/v2/rooms/"+initial.Room+"/join", nil); r.Code != 404 {
		t.Fatal("legacy client entered native room")
	}
	paint := Operation{Kind: "native_paint", ID: 1, Cells: []Cell{{1023, 511, 3, 9}}}
	a.submit(s, path, paint, 200, t)
	a.seq--
	if retry := a.submit(s, path, paint, 200, t); retry.Rev != 1 {
		t.Fatal("duplicate revision")
	}
	for _, invalid := range []Operation{
		{Kind: "paint", ID: 1, Cells: []Cell{{1, 1, 1, 0}}},
		{Kind: "native_paint", ID: 1, Cells: []Cell{{1024, 511, 1, 0}}},
		{Kind: "native_paint", ID: 1, Cells: []Cell{{1, 1, 1, 4}}},
		{Kind: "native_paint", ID: 2, Cells: []Cell{{200, 20, 1, 0}}},
		{Kind: "native_paint", ID: 1, Cells: []Cell{{1, 1, 1, 0}, {1, 1, 2, 0}}},
		{Kind: "remove_layer", ID: 1},
	} {
		a.submit(s, path, invalid, 400, t)
	}
	a.submit(s, path, Operation{Kind: "native_paint", ID: 2, Cells: []Cell{{127, 191, 7, 0}}}, 200, t)
	s.close()
	s, err = newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	j := b.call(s, "POST", path+"/join", struct{}{})
	var late NativeState
	if j.Code != 200 || json.Unmarshal(j.Body.Bytes(), &late) != nil || late.Hash != initial.Hash || late.Revision != 2 {
		t.Fatal(j.Code, j.Body.String())
	}
	m := b.call(s, "GET", path+"/map", nil)
	if m.Code != 200 || !bytes.Equal(m.Body.Bytes(), seed[4+int(binary.BigEndian.Uint32(seed)):]) {
		t.Fatal("seed changed")
	}
	var rows []Record
	ev := b.call(s, "GET", path+"/events?after=0", nil)
	if ev.Code != 200 || json.Unmarshal(ev.Body.Bytes(), &rows) != nil || len(rows) != 2 || rows[0].Op.Cells[0].Flags != 9 {
		t.Fatal(ev.Code, ev.Body.String())
	}
	r := a.call(s, "POST", path+"/resume?after=1", struct{}{})
	if r.Code != 200 || json.Unmarshal(r.Body.Bytes(), &late) != nil || late.Revision != 2 {
		t.Fatal(r.Code, r.Body.String())
	}
	s.close()
	s = nil
	if err := os.Remove(filepath.Join(dir, initial.Room+".native.log.mapseed")); err != nil {
		t.Fatal(err)
	}
	opened, err := newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer opened.close()
	if opened.rooms[initial.Room] != nil {
		t.Fatal("native journal accepted without its base map")
	}
}

func TestNativeEightParticipants(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	clients := make([]testClient, 9)
	for i := range clients {
		clients[i] = tc()
	}
	state := testCreateNative(t, s, clients[0], testSeed(`{"layers":[{"id":1,"width":1000,"height":1000}]}`), 201)
	path := "/v2/native-rooms/" + state.Room
	for i := 1; i < 8; i++ {
		if got := clients[i].call(s, "POST", path+"/join", struct{}{}); got.Code != 200 {
			t.Fatal(got.Code)
		}
	}
	if got := clients[8].call(s, "POST", path+"/join", struct{}{}); got.Code != 409 {
		t.Fatal(got.Code)
	}
	var wg sync.WaitGroup
	for i := range clients[:8] {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for x := 0; x < 8; x++ {
				clients[i].submit(s, path, Operation{Kind: "native_paint", ID: 1, Cells: []Cell{{x + 990, i + 990, i + 1, 0}}}, 200, t)
			}
		}()
	}
	wg.Wait()
	for after := 0; after < 64; after += 16 {
		rec := clients[0].call(s, "GET", path+"/events?after="+strconv.Itoa(after), nil)
		var rows []Record
		if rec.Code != 200 || json.Unmarshal(rec.Body.Bytes(), &rows) != nil || len(rows) != 16 {
			t.Fatal(rec.Code, rec.Body.String())
		}
		for j, row := range rows {
			if row.Rev != after+j+1 {
				t.Fatal(row.Rev)
			}
		}
	}
}
