package main

import (
	"encoding/json"
	"testing"
)

func TestGameFrontAtomicUndo(t *testing.T) {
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
	a, b, c := tc(), tc(), tc()
	initial := testCreateNative(t, s, a, testSeed(`{"layers":[{"id":1,"width":128,"height":128,"kind":1},{"id":2,"width":128,"height":128,"kind":2}]}`), 201)
	p := "/v2/native-rooms/" + initial.Room
	if got := b.call(s, "POST", p+"/join", struct{}{}); got.Code != 200 {
		t.Fatal(got.Code)
	}
	cut := func(x int) Operation {
		return Operation{Kind: "native_patch", ID: 1, Patch: []PatchCell{{Layer: 1, X: x, Y: 3, Tile: 3}, {Layer: 2, X: x, Y: 3, Tile: 5}}}
	}
	half := cut(1)
	half.Patch = half.Patch[:1]
	a.submit(s, p, half, 400, t)
	a.submit(s, p, cut(1), 200, t)
	b.submit(s, p, Operation{Kind: "native_undo", ID: 1, Version: 1}, 409, t)
	b.submit(s, p, Operation{Kind: "native_patch", ID: 1, Version: 1, Patch: []PatchCell{{Layer: 1, X: 1, Y: 3, Tile: 1, Before: 3}, {Layer: 2, X: 1, Y: 3, Before: 5}}}, 200, t)
	a.submit(s, p, Operation{Kind: "native_undo", ID: 1, Version: 1}, 409, t)
	a.submit(s, p, cut(2), 200, t)
	undo := Operation{Kind: "native_undo", ID: 1, Version: 3}
	got := a.submit(s, p, undo, 200, t)
	if got.Rev != 4 || len(got.Op.Patch) != 2 || got.Op.Patch[0].Tile != 0 || got.Op.Patch[1].Tile != 0 {
		t.Fatal(got)
	}
	a.seq--
	if retry := a.submit(s, p, undo, 200, t); retry.Rev != 4 {
		t.Fatal(retry)
	}
	s.close()
	s, err = newServer(dir)
	if err != nil {
		t.Fatal(err)
	}
	if got := c.call(s, "POST", p+"/join", struct{}{}); got.Code != 200 {
		t.Fatal(got.Code)
	}
	res := c.call(s, "GET", p+"/events?after=0", nil)
	var events []Record
	if json.Unmarshal(res.Body.Bytes(), &events) != nil || len(events) != 4 {
		t.Fatal(res.Body.String())
	}
	r := s.rooms[initial.Room]
	if r.nativeWrites[PatchKey{1, 1, 3}].Tile != 1 || r.nativeWrites[PatchKey{2, 1, 3}].Tile != 0 ||
		r.nativeWrites[PatchKey{1, 2, 3}].Tile != 0 || r.nativeWrites[PatchKey{2, 2, 3}].Tile != 0 {
		t.Fatal("invalid replay state")
	}
}

func TestTypedLayersAndDuplicateUndo(t *testing.T) {
	s, err := newServer(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	a := tc()
	state := testCreateNative(t, s, a, testSeed(`{"layers":[{"id":1,"width":128,"height":128,"kind":3},{"id":2,"width":128,"height":128,"kind":4},{"id":3,"width":128,"height":128,"kind":5},{"id":4,"width":128,"height":128,"kind":6}]}`), 201)
	p := "/v2/native-rooms/" + state.Room
	var cells []PatchCell
	for layer := range 4 {
		for tile := 1; tile < 256; tile++ {
			if allowedNativeTile(layer+3, tile, 12) {
				cells = append(cells, PatchCell{Layer: layer + 1, X: 10, Y: 7, Tile: tile, Aux: 12})
				break
			}
		}
	}
	if len(cells) != 4 {
		t.Fatal(cells)
	}
	a.submit(s, p, Operation{Kind: "native_patch", ID: 1, Patch: cells}, 200, t)
	a.submit(s, p, Operation{Kind: "native_undo", ID: 1, Version: 1}, 200, t)
	a.submit(s, p, Operation{Kind: "native_undo", ID: 1, Version: 1}, 409, t)
}
