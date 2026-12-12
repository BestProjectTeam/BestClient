package main

import (
	"net/http"
	"sort"
	"strconv"
	"time"
	"unicode"
	"unicode/utf8"
)

type presencePeer struct {
	ID       string `json:"id"`
	Name     string `json:"name"`
	Activity int    `json:"activity"`
	Slot     int    `json:"slot"`
	expires  time.Time
}
type presenceEcho struct {
	ID    string `json:"id"`
	Nonce int    `json:"nonce"`
}
type presenceInput struct {
	Name     string         `json:"name"`
	Activity int            `json:"activity"`
	Target   string         `json:"target"`
	Nonce    int            `json:"nonce"`
	Echoes   []presenceEcho `json:"echoes"`
}
type presenceProbe struct {
	target   string
	nonce    int
	expires  time.Time
	answered bool
}
type presenceState struct {
	version int
	changed chan struct{}
	peers   map[string]presencePeer
	probes  map[string]presenceProbe
	waiters map[string]bool
}

func (p *presenceState) init() {
	if p.changed != nil {
		return
	}
	p.changed = make(chan struct{})
	p.peers = make(map[string]presencePeer)
	p.probes = make(map[string]presenceProbe)
	p.waiters = make(map[string]bool)
}
func (p *presenceState) signal() {
	p.version++
	close(p.changed)
	p.changed = make(chan struct{})
}
func (p *presenceState) purge(now time.Time) {
	changed := false
	for id, v := range p.peers {
		if !now.Before(v.expires) {
			delete(p.peers, id)
			delete(p.probes, id)
			changed = true
		}
	}
	for id, v := range p.probes {
		if !now.Before(v.expires) {
			delete(p.probes, id)
			changed = true
		}
	}
	if changed {
		p.signal()
	}
}
func (r *Room) servePresence(w http.ResponseWriter, h *http.Request, member string) {
	p := &r.presence
	if h.Method == http.MethodPost {
		var in presenceInput
		if readJSON(w, h, &in) != nil || in.Activity < 0 || in.Activity > 4 || len(in.Name) > 32 ||
			!utf8.ValidString(in.Name) || in.Nonce < 0 || in.Nonce > 1000000000 || len(in.Echoes) > editorsLimit ||
			in.Nonce != 0 && (!hexToken(in.Target, 64) || in.Target == member) {
			reject(w, 400, "bad presence")
			return
		}
		for _, c := range in.Name {
			if unicode.IsControl(c) {
				reject(w, 400, "bad nickname")
				return
			}
		}
		r.mu.Lock()
		p.init()
		now := time.Now()
		p.purge(now)
		current := p.peers[member]
		if _, ok := r.leases[member]; !ok || current.ID == "" && len(p.peers) >= editorsLimit {
			r.mu.Unlock()
			reject(w, 409, "presence no longer available")
			return
		}
		changed := current.ID == "" || current.Name != in.Name || current.Activity != in.Activity
		slot := current.Slot
		if current.ID == "" {
			var used [editorsLimit]bool
			for _, existing := range p.peers {
				used[existing.Slot] = true
			}
			for i, active := range used {
				if !active {
					slot = i
					break
				}
			}
		}
		p.peers[member] = presencePeer{member, in.Name, in.Activity, slot, now.Add(7 * time.Second)}
		if in.Nonce != 0 && p.peers[in.Target].ID != "" {
			p.probes[member] = presenceProbe{target: in.Target, nonce: in.Nonce, expires: now.Add(6 * time.Second)}
			changed = true
		}
		for _, echo := range in.Echoes {
			if v, ok := p.probes[echo.ID]; ok && !v.answered && v.target == member && v.nonce == echo.Nonce {
				v.answered = true
				p.probes[echo.ID] = v
				changed = true
			}
		}
		if changed {
			p.signal()
		}
		r.mu.Unlock()
		w.WriteHeader(204)
		return
	}
	if h.Method != http.MethodGet {
		reject(w, 405, "method not allowed")
		return
	}
	after, e := strconv.Atoi(h.URL.Query().Get("after"))
	if e != nil || after < -1 {
		reject(w, 400, "invalid presence version")
		return
	}
	timer := time.NewTimer(1800 * time.Millisecond)
	defer timer.Stop()
	r.mu.Lock()
	p.init()
	if p.waiters[member] {
		r.mu.Unlock()
		reject(w, 409, "presence poll already open")
		return
	}
	p.waiters[member] = true
	r.mu.Unlock()
	defer func() { r.mu.Lock(); delete(p.waiters, member); r.mu.Unlock() }()
	timedOut := false
	for {
		r.mu.Lock()
		p.purge(time.Now())
		if after != p.version || timedOut {
			out := struct {
				Version int            `json:"version"`
				Peers   []presencePeer `json:"peers"`
				Probes  []presenceEcho `json:"probes"`
				Pong    int            `json:"pong"`
			}{Version: p.version, Peers: make([]presencePeer, 0, editorsLimit), Probes: make([]presenceEcho, 0, editorsLimit)}
			for _, peer := range p.peers {
				out.Peers = append(out.Peers, peer)
			}
			for id, v := range p.probes {
				if v.target == member && !v.answered {
					out.Probes = append(out.Probes, presenceEcho{id, v.nonce})
				}
				if id == member && v.answered {
					out.Pong = v.nonce
				}
			}
			r.mu.Unlock()
			sort.Slice(out.Peers, func(i, j int) bool { return out.Peers[i].Slot < out.Peers[j].Slot })
			jsonResponse(w, 200, out)
			return
		}
		changed := p.changed
		r.mu.Unlock()
		select {
		case <-changed:
		case <-timer.C:
			timedOut = true
		case <-h.Context().Done():
			return
		}
	}
}
