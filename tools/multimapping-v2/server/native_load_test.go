package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"slices"
	"sync"
	"testing"
	"time"
)

func TestNativeLoadOverHTTP(t *testing.T) {
	if os.Getenv("MULTIMAPPING_LOAD_TEST") != "1" {
		t.Skip("set MULTIMAPPING_LOAD_TEST=1")
	}
	for _, participants := range []int{2, 4, 8} {
		t.Run(fmt.Sprint(participants), func(t *testing.T) {
			const iterations = 20
			const cells = 32
			service, err := newServer(t.TempDir())
			if err != nil {
				t.Fatal(err)
			}
			defer service.close()
			seed := testSeed(`{"layers":[{"id":1,"width":1024,"height":1024}]}`)
			clients := make([]testClient, participants)
			for i := range clients {
				clients[i] = tc()
			}
			init := testCreateNative(t, service, clients[0], seed, 201)
			path := "/v2/native-rooms/" + init.Room
			for i := 1; i < participants; i++ {
				if got := clients[i].call(service, "POST", path+"/join", struct{}{}); got.Code != 200 {
					t.Fatal(got.Code)
				}
			}
			const delay = 25 * time.Millisecond
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				clock := time.NewTimer(delay)
				defer clock.Stop()
				select {
				case <-clock.C:
				case <-r.Context().Done():
					return
				}
				buf := httptest.NewRecorder()
				service.ServeHTTP(buf, r)
				clock.Reset(delay)
				select {
				case <-clock.C:
				case <-r.Context().Done():
					return
				}
				for k, v := range buf.Header() {
					w.Header()[k] = v
				}
				w.WriteHeader(buf.Code)
				_, _ = io.Copy(w, buf.Body)
			}))
			defer server.Close()
			ctx, cancel := context.WithTimeout(context.Background(), 22*time.Second)
			defer cancel()
			do := func(member int, method, url string, body []byte) ([]byte, error) {
				req, err := http.NewRequestWithContext(ctx, method, server.URL+path+url, bytes.NewReader(body))
				if err != nil {
					return nil, err
				}
				req.Header.Set("Authorization", "Bearer "+clients[member].secret)
				resp, err := server.Client().Do(req)
				if err != nil {
					return nil, err
				}
				defer resp.Body.Close()
				b, err := io.ReadAll(resp.Body)
				if resp.StatusCode != 200 {
					return nil, fmt.Errorf("%s: %d %s", url, resp.StatusCode, b)
				}
				return b, err
			}
			var wg sync.WaitGroup
			var mu sync.Mutex
			started := make(map[[2]int]time.Time)
			timings := make([]time.Duration, 0, participants*participants*iterations)
			errors := make(chan error, participants*2)
			for i := range participants {
				wg.Add(2)
				go func() {
					defer wg.Done()
					state := make(map[PatchKey]int)
					for rev := 0; rev < iterations*participants; {
						raw, err := do(i, "GET", fmt.Sprintf("/events?after=%d", rev), nil)
						if err != nil {
							errors <- err
							return
						}
						var records []Record
						if err = json.Unmarshal(raw, &records); err != nil {
							errors <- err
							return
						}
						now := time.Now()
						for _, v := range records {
							if v.Rev != rev+1 || len(v.Op.Patch) != cells {
								errors <- fmt.Errorf("observer %d revision %d got %d", i, rev, v.Rev)
								return
							}
							rev++
							for _, c := range v.Op.Patch {
								state[c.key()] = c.Tile
							}
							key := [2]int{v.Op.Patch[0].Y, v.Seq}
							mu.Lock()
							start := started[key]
							if v.Op.Patch[0].Y != i {
								timings = append(timings, now.Sub(start))
							}
							mu.Unlock()
						}
					}
					if len(state) != iterations*participants*cells {
						errors <- fmt.Errorf("observer %d incomplete state", i)
					}
				}()
				go func() {
					defer wg.Done()
					for seq := 1; seq <= iterations; seq++ {
						p := make([]PatchCell, cells)
						for n := range p {
							p[n] = PatchCell{Layer: 1, X: (seq-1)*cells + n, Y: i, Tile: i + 1}
						}
						body, err := json.Marshal(map[string]any{"seq": seq, "op": Operation{Kind: "native_patch", ID: 1, Patch: p}})
						if err != nil {
							errors <- err
							return
						}
						mu.Lock()
						started[[2]int{i, seq}] = time.Now()
						mu.Unlock()
						if _, err := do(i, "POST", "/ops", body); err != nil {
							errors <- err
							return
						}
					}
				}()
			}
			wg.Wait()
			close(errors)
			for err := range errors {
				t.Error(err)
			}
			if t.Failed() {
				return
			}
			slices.Sort(timings)
			if len(timings) != participants*(participants-1)*iterations {
				t.Fatal(len(timings))
			}
			t.Logf("participants=%d operations=%d cells=%d remote p50=%v p95=%v max=%v, simulated 50ms RTT",
				participants, participants*iterations, participants*iterations*cells,
				timings[len(timings)/2], timings[(len(timings)*95-1)/100], timings[len(timings)-1])
		})
	}
}
