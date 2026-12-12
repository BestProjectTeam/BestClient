# Multimapping v2: private beta candidate

Base: BestClient main `b7158575b3fb355e4f5cfff08e518a928330756f`.

## Local setup

Build BestClient normally. Run one Go service per private data directory. Use
a new data directory for this version of the native client. The original
64×64 prototype is not compatible with the current native client.

```sh
cd tools/multimapping-v2/server
go test -race ./...
go run . -data ./local-native-rooms
```

1. Open a regular `.map` in the native editor. Embed its external images before
   hosting. Use the purple **MultiMapping** button next to **History**, then **Create room** and **Copy**.
2. On the same host, run another BestClient with a separate profile. Open
   Multimapping there, paste the code and click **Join room**. The popup shows the room roster and activity. The color-coded ping in the editor measures a round trip via the relay to the first other participant, not to the HTTP server alone.
3. Select an eligible tile layer and hold **Space** for the native tile picker.
   Copy a tile or small area and paint with the normal brush. Pick blank tiles
   to erase. Game, Front, Tele, Speedup, Switch, Tune and decorative tiles
   support live edits. Tele/tune numbers, switch number/delay and speedup
   parameters at the bottom of the layer list apply to the next tile pick.
4. **Undo my edit** / Ctrl+Z requests the last confirmed batch authored by you.
   The room refuses it if someone changed any of that batch's cells, rather
   than partially reverting it. Multi-layer Game/Front changes are atomic.
   Undo is per network batch, not a promise to reverse a whole long gesture.
5. **Edit map draft** opens a local copy in the full native editor. Use the
   normal quads, groups, resizing, sounds, envelopes and other tools there.
   Reopen Multimapping, reconnect and choose **Apply draft**. The new map
   replaces the room's map only if the original revision is still current.
   Concurrent room edits are not silently merged or replaced; if the base
   moved, the old draft remains open so you can copy its changes into a new
   draft. This is not live co-editing of objects. Applying a structural
   revision resets collaborative tile Undo history.
6. **Save copy** creates an ordinary `maps/multimapping/room-r*.map` at the
   confirmed revision. Reopen it offline. Use **Escape → MultiMapping →
   Reconnect** to test catch-up, and restart Go with the same directory to
   verify that acknowledged revisions survive.

## Trusted closed beta setup (not public hosting)

The Go server remains loopback-only. To test on separate machines, place a
private HTTPS reverse proxy in front of it and only share access with trusted
editors. Give Go `-access-key-file /path/to/private-key-file`, containing
64 random lowercase hex digits, with permissions restricted to the service.
On each client set `BC_MULTIMAPPING_URL` to the trusted HTTPS hostname (no
port/path/trailing slash) and `BC_MULTIMAPPING_KEY` to the deployment key in
the process environment before starting BestClient. Keep the key out of
screenshots, Git history, shell history and map files. The proxy must preserve
the authorization and deployment-key request headers, must use the loopback
upstream, allow a 9 MiB request body and allow long polls. Set ingress rate
and connection limits plus disk monitoring. Do not put these rooms behind an
internet-facing proxy without enforcing access restrictions. The optional key
is deployment-wide; a room code is separate and is required for room entry.

## Limits and open production work

- The live editor sends bounded tile deltas, never a new map on a brush stroke.
  A draft commit sends one bounded native map checkpoint. Existing opaque
  content, images and sounds travel in the regular map format. Empty preview
  physics layers are omitted from native export when they did not exist
  originally.
- 8 MiB compressed base/checkpoint, 64 MiB in decoded map data blocks, 2,048
  cells per dimension, 4,194,304 total tile cells including room physics layers,
  128 editable layers, 256 cells per batch (a coupled Game/Front tile uses
  2 cells), 8 editors, 32 rooms, up to 4 structural checkpoints per room,
  and a 24,000-operation/32 MiB edit journal. Unconfirmed edits are in memory.
- Stale paint and stale drafts fail instead of guessing what should win.
  Native automapper and live game-tile rules are not run on room strokes.
  Use drafts for those tools. No in-room redo, live object merge, hot journal
  compaction, automatic room cleanup, per-editor accounts or untrusted
  public uploads. Native map loading and texture upload are still synchronous.
- Go tests exercise journal recovery, atomic Game/Front plus conflicted and
  successful Undo, typed layers, checkpoint conflicts, recovery, and admission
  limits. The server physics mask is tied to the pinned DDNet
  `IsValid*Tile` tables; keep it aligned when updating DDNet.
- Optional real HTTP latency load: `MULTIMAPPING_LOAD_TEST=1 go test -run
  TestNativeLoadOverHTTP -v` with artificial 25 ms delay each way. Reports
  remote delivery, not graphics frame times.

For the Linux C++ wire parser smoke test from the checkout root:

```sh
cc -O2 -Isrc -c src/engine/external/json-parser/json.c -o /tmp/mm-json.o
c++ -std=c++20 -O2 -Isrc tools/multimapping-v2/verify_records.cpp \
  src/game/editor/bestclient/multimapping_room.cpp /tmp/mm-json.o -o /tmp/mm-records
/tmp/mm-records
```
