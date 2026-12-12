package main

import (
	"bytes"
	"encoding/json"
	"net/http/httptest"
	"os"
	"strconv"
	"testing"
)

func checkPublish(t *testing.T, s *server, c *testClient, p string, base int, seed []byte, status int) Record {
	t.Helper()
	r := httptest.NewRequest("POST", p+"/checkpoint?after="+strconv.Itoa(base)+"&seq="+strconv.Itoa(c.seq), bytes.NewReader(seed))
	r.Header.Set("Authorization", "Bearer "+c.secret)
	w := httptest.NewRecorder()
	s.ServeHTTP(w, r)
	var record Record
	if w.Code != status || status == 200 && json.Unmarshal(w.Body.Bytes(), &record) != nil {
		t.Fatalf("checkpoint %d: %s", w.Code, w.Body.String())
	}
	if status == 200 {
		c.seq++
	}
	return record
}

func TestCheckpointRevisionBarrierAndRestart(t *testing.T) {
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
	a, b := tc(), tc()
	base := testSeed(`{"layers":[{"id":1,"width":128,"height":128}]}`)
	next := testSeed(`{"layers":[{"id":1,"width":512,"height":512}]}`)
	next[len(next)-1] = 1
	init := testCreateNative(t, s, a, base, 201)
	p := "/v2/native-rooms/" + init.Room
	if got := b.call(s, "POST", p+"/join", struct{}{}); got.Code != 200 {
		t.Fatal(got.Code)
	}
	op := Operation{Kind: "native_patch", ID: 1, Patch: []PatchCell{{Layer: 1, X: 1, Y: 1, Tile: 6}}}
	a.submit(s, p, op, 200, t)
	checkPublish(t, s, &b, p, 0, next, 409)
	// A process interrupted before appending a checkpoint can leave an orphaned file.
	if err := os.WriteFile(s.rooms[init.Room].checkpointPath(2), []byte("orphan"), 0600); err != nil {
		t.Fatal(err)
	}
	v := checkPublish(t, s, &b, p, 1, next, 200)
	b.seq--
	if retry := checkPublish(t, s, &b, p, 1, next, 200); retry.Rev != v.Rev {
		t.Fatal(retry)
	}
	a.submit(s, p, Operation{Kind: "native_undo", ID: 1, Version: 1}, 409, t)
	a.submit(s, p, op, 409, t)
	a.submit(s, p, Operation{Kind: "native_patch", ID: 1, Version: 2, Patch: []PatchCell{{Layer: 1, X: 500, Y: 500, Tile: 8}}}, 200, t)
	s.close()
	s, err = newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	if got := a.call(s, "POST", p+"/resume?after=0", struct{}{}); got.Code != 200 {
		t.Fatal(got.Body.String())
	}
	if got := a.call(s, "GET", p+"/checkpoint?rev=2", nil); got.Code != 200 || !bytes.Equal(got.Body.Bytes(), next) {
		t.Fatal(got.Code)
	}
	for i, after := range []string{"0", "2"} {
		var got []Record
		res := a.call(s, "GET", p+"/events?after="+after, nil)
		if res.Code != 200 || json.Unmarshal(res.Body.Bytes(), &got) != nil || len(got) != 2-i {
			t.Fatal(res.Body.String())
		}
	}
}

func TestPrivateDeploymentKey(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	s.accessKey = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"
	a := tc()
	payload := testSeed(`{"layers":[{"id":1,"width":128,"height":128}]}`)
	for _, test := range []struct {
		key  string
		code int
	}{{"", 401}, {"wrong", 401}, {s.accessKey, 201}} {
		r := httptest.NewRequest("POST", "/v2/native-rooms", bytes.NewReader(payload))
		r.Header.Set("Authorization", "Bearer "+a.secret)
		r.Header.Set("X-Multimapping-Key", test.key)
		w := httptest.NewRecorder()
		s.ServeHTTP(w, r)
		if w.Code != test.code {
			t.Fatal(w.Code, w.Body.String())
		}
	}
}
