package main

import "errors"

const (
	layerGame      = 1
	layerFront     = 2
	tileNoHook     = 3
	tileThroughCut = 5
)

type PatchKey struct{ Layer, X, Y int }
type PatchValue struct{ Rev, Tile, Flags, Aux int }
type PatchCell struct {
	Layer       int `json:"layer"`
	X           int `json:"x"`
	Y           int `json:"y"`
	Tile        int `json:"tile"`
	Flags       int `json:"flags,omitempty"`
	Aux         int `json:"aux,omitempty"`
	Before      int `json:"before"`
	BeforeFlags int `json:"before_flags,omitempty"`
	BeforeAux   int `json:"before_aux,omitempty"`
}

func (c PatchCell) key() PatchKey { return PatchKey{c.Layer, c.X, c.Y} }

func (r *Room) validateNative(o Operation, rev int, member string, replay bool) (Operation, error) {
	if o.Kind == "native_paint" {
		if r.checkpointRev != 0 {
			return o, errConflict
		}
		return o, r.native.validate(o)
	}
	bad := errors.New("invalid map transaction")
	if o.Kind == "native_checkpoint" {
		return o, r.validateCheckpoint(o, rev, replay)
	}
	if o.ID != 1 || o.Name != "" || o.Group != 0 || len(o.Cells) != 0 {
		return o, bad
	}
	switch o.Kind {
	case "native_undo":
		if o.Version < 1 || o.Version <= r.checkpointRev || o.Version >= rev || r.undone[o.Version] {
			return o, errConflict
		}
		target := r.v[o.Version-1]
		if target.Member != member || target.Op.Kind != "native_patch" {
			return o, errConflict
		}
		var inverse []PatchCell
		for _, c := range target.Op.Patch {
			if r.nativeWrites[c.key()].Rev != target.Rev {
				return o, errConflict
			}
			c.Tile, c.Before = c.Before, c.Tile
			c.Flags, c.BeforeFlags = c.BeforeFlags, c.Flags
			c.Aux, c.BeforeAux = c.BeforeAux, c.Aux
			inverse = append(inverse, c)
		}
		if replay {
			if len(inverse) != len(o.Patch) {
				return o, bad
			}
			for i, c := range inverse {
				if c != o.Patch[i] {
					return o, bad
				}
			}
		} else if len(o.Patch) != 0 {
			return o, bad
		}
		o.Patch = inverse
	case "native_patch":
		if o.Version < r.checkpointRev || o.Version >= rev {
			return o, errConflict
		}
	default:
		return o, bad
	}
	if len(o.Patch) < 1 || len(o.Patch) > maxBatch {
		return o, bad
	}
	seen := make(map[PatchKey]struct{}, len(o.Patch))
	type pair struct{ game, front *PatchCell }
	pairs := make(map[[2]int]pair)
	for i := range o.Patch {
		c := &o.Patch[i]
		if c.Layer < 1 || c.Layer > len(r.activeNative.Layers) {
			return o, bad
		}
		layer := r.activeNative.Layers[c.Layer-1]
		if c.X < 0 || c.X >= layer.Width || c.Y < 0 || c.Y >= layer.Height ||
			c.Tile < 0 || c.Tile > 255 || c.Before < 0 || c.Before > 255 ||
			c.Flags < 0 || c.Flags & ^11 != 0 || c.BeforeFlags < 0 || c.BeforeFlags & ^11 != 0 ||
			!nativeAux(layer.Kind, c.Aux) || !nativeAux(layer.Kind, c.BeforeAux) ||
			(o.Kind == "native_patch" && !allowedNativeTile(layer.Kind, c.Tile, c.Aux)) {
			return o, bad
		}
		key := c.key()
		if _, ok := seen[key]; ok {
			return o, bad
		}
		seen[key] = struct{}{}
		if v, ok := r.nativeWrites[key]; ok && (v.Tile != c.Before || v.Flags != c.BeforeFlags || v.Aux != c.BeforeAux ||
			o.Kind == "native_patch" && v.Rev > o.Version && r.v[v.Rev-1].Member != member) {
			return o, errConflict
		}
		if layer.Kind == layerGame || layer.Kind == layerFront {
			xy := [2]int{c.X, c.Y}
			p := pairs[xy]
			if layer.Kind == layerGame {
				p.game = c
			} else {
				p.front = c
			}
			pairs[xy] = p
		}
	}
	for _, p := range pairs {
		if p.game == nil || p.front == nil ||
			p.game.Tile == tileThroughCut ||
			p.front.Tile == tileThroughCut && p.game.Tile != tileNoHook {
			return o, bad
		}
	}
	return o, nil
}

func nativeAux(kind, value int) bool {
	switch kind {
	case 3, 6:
		return value >= 0 && value <= 255
	case 4:
		return value >= 0 && value <= (255|255<<8|360<<16)
	case 5:
		return value >= 0 && value <= 65535
	default:
		return value == 0
	}
}

var nativeTileMasks = [6][32]byte{
	{0x7f, 0x3a, 0x7f, 0x00, 0xff, 0xff, 0xff, 0x7f, 0x8f, 0x1f, 0x00, 0x0f, 0x03, 0x0f, 0x03, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0xc0, 0xff, 0xff, 0xff, 0xf7, 0x3f, 0x7e, 0x01, 0x00},
	{0x75, 0x3a, 0x7f, 0x00, 0xff, 0xff, 0xff, 0x7f, 0x8f, 0x1f, 0x00, 0x0f, 0x0f, 0x0f, 0x03, 0x00, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0xc0, 0xff, 0xff, 0xff, 0xf7, 0x3f, 0x7e, 0x01, 0x00},
	{0x01, 0xc4, 0x00, 0xec, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
	{0x01, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
	{0x81, 0x32, 0xd8, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe0, 0xff, 0xff, 0xf7, 0x3f, 0x7e, 0x01, 0x00},
	{0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
}

func allowedNativeTile(kind, tile, aux int) bool {
	if tile == 0 {
		return aux == 0
	}
	return kind == 0 || (kind != 4 || aux&255 != 0) && nativeTileMasks[kind-1][tile>>3]&(1<<uint(tile&7)) != 0
}
