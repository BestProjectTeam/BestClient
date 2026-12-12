package main

import (
	"encoding/json"
	"testing"
)

func TestPresenceEchoRosterAndLeave(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	a, b, c := tc(), tc(), tc()
	seed := testSeed(`{"layers":[{"id":1,"width":80,"height":80}]}`)
	st := testCreateNative(t, s, a, seed, 201)
	path := "/v2/native-rooms/" + st.Room
	for _, client := range []*testClient{&b, &c} {
		if w := client.call(s, "POST", path+"/join", struct{}{}); w.Code != 200 {
			t.Fatal(w.Code)
		}
	}
	post := func(client *testClient, in presenceInput) {
		t.Helper()
		if w := client.call(s, "POST", path+"/presence", in); w.Code != 204 {
			t.Fatalf("post presence: %d %s", w.Code, w.Body.String())
		}
	}
	type state struct {
		Peers  []presencePeer
		Probes []presenceEcho
		Pong   int
	}
	get := func(client *testClient) state {
		t.Helper()
		var result state
		w := client.call(s, "GET", path+"/presence?after=-1", nil)
		if w.Code != 200 || json.Unmarshal(w.Body.Bytes(), &result) != nil {
			t.Fatalf("presence: %d %s", w.Code, w.Body.String())
		}
		return result
	}
	aid, bid := memberID(a.secret), memberID(b.secret)
	post(&b, presenceInput{Name: "Builder", Activity: 1})
	post(&a, presenceInput{Name: "Host", Target: bid, Nonce: 37})
	v := get(&b)
	if len(v.Peers) != 2 || len(v.Probes) != 1 || v.Probes[0] != (presenceEcho{aid, 37}) {
		t.Fatalf("bad roster or probe: %+v", v)
	}
	post(&c, presenceInput{Name: "Third", Echoes: []presenceEcho{{aid, 37}}})
	if v = get(&a); v.Pong != 0 {
		t.Fatal("unrelated peer answered a directed ping")
	}
	post(&b, presenceInput{Name: "Builder", Activity: 4, Echoes: []presenceEcho{{aid, 37}}})
	if v = get(&a); v.Pong != 37 || len(v.Peers) != 3 {
		t.Fatal(v)
	}
	if w := b.call(s, "POST", path+"/leave", struct{}{}); w.Code != 204 {
		t.Fatal(w.Code)
	}
	if v = get(&a); len(v.Peers) != 2 {
		t.Fatal(v)
	}
	if w := b.call(s, "GET", path+"/presence?after=-1", nil); w.Code != 403 {
		t.Fatal("departed member can see roster", w.Code)
	}
}
