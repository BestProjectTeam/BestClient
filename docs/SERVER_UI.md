# BestClient Server UI v1 (experimental)

Server UI is **data, not remote code**. It is an optional tab of the native in-game menu. The server may offer two pages of a small number of typed controls, but it cannot open the menu, move the player's cursor, capture arbitrary input, disguise local menus, execute commands, display passwords, request free text, load files, open URLs or supply graphics. No arbitrary world/HUD drawing. The permanent local header shows the server network address and physical MAIN/DUMMY connection; the local Enable/Disable controls do not come from the server. Escape and ordinary menu navigation remain local. The server-provided labels are untrusted plain text.

## Demo server

Run a BestClient server with `sv_bestclient_server_ui_demo 1` (default `0`). Connect with BestClient, open Escape → **Server UI**, and explicitly enable. The counter, checkbox and two pages are fictional, per physical player connection. +10 and Reset update only the demo state; the checkbox toggles an explanatory label. No gameplay, account, permission, economy or database operations. Changing the server demo flag to 0 withdraws the offer/document; local Disable clears immediately, independent of server response. Changing maps/rejoining resets the UI and requires consent again. Ordinary DDNet never receives this extension.

`game/server/bestclient/server_ui_demo.{h,cpp}` is the isolated adapter and `game/server_ui.{h,cpp}` is the common bounded codec. New integrations should populate `SDocument` with `AddText`, unique nonzero item IDs, pages and approved kinds; call `Valid()` before encoding; authorize every received action against the connection's authoritative current document, nonce and revision. Never interpret a button ID as a generic command or execute text. Future non-demo adapters need their own authorization/business rules.

## Transport and negotiation

Two **game** `NetMessageEx` UUIDs, both `MSGFLAG_VITAL`, non-system, and never demo-recorded:

| Direction | UUID name |
|---|---|
| Server → client | `server-ui-sv-v1@netmsg.bestclient.fun` |
| Client → server | `server-ui-cl-v1@netmsg.bestclient.fun` |

An opted-in demo server sends an OFFER only after the existing `NETMSG_IAMBESTCLIENT` capability marker and the connection has entered. This marker is a feature hint, **not authentication**. Older BestClient builds may ignore the unknown offer UUID; ordinary clients do not receive it and a new BestClient sends no new UI extension to an old server. The offer has no text, requests no automatic action, and only makes a local menu tab available. Capability bit 0 means the bounded menu protocol; a v1 client ignores unknown offer bits and requests only bit 0 in ENABLE. Unknown bits cannot enable future modules. The user must click Enable before the server may send a document. The server chooses a random 128-bit offer nonce; the client chooses a separate random 128-bit session nonce. A fresh physical connection/map epoch needs a new offer and nonce; stale incoming messages cannot activate an old session. Each main and dummy connection owns its own document, staging, quotas, actions and consent. The client never invokes game-message translation for this extension, and network receipt is routed before recording/dummy suppression. Demo playback cannot invoke the live receive route.

## Compact binary schema

All `u` fields are **canonical unsigned base-128 LEB128**, 1–5 bytes, max `uint32_t`; overlong, truncated and overflowing encodings are invalid. `nonce` is exactly 16 nonzero-not-all-zero bytes (no text or endian conversion). No trailing bytes. The **entire encoded game message** is ≤800 bytes, including the game-UUID envelope (one extended ID byte + 16 UUID bytes). Custom payload including opcode/fields is therefore ≤783 bytes; transport chunk headers/packet framing are separate, and 800 < `NET_MAX_CHUNK_SIZE` (1023). A PART body uses at most 750 bytes, conservatively fitting all header fields even at maximum widths. No second compression layer: the ordinary Teeworlds transport already performs Huffman compression where appropriate. Strings are byte counts, never NUL-terminated on the wire, strict UTF-8, excluding C0/C1/DEL, bidi overrides and paragraph/control delimiters. All limits below are checked before copying or decoding.

### Server-to-client opcodes

| Opcode | Fields after opcode |
|---|---|
| 1 OFFER | `version=1:u, capabilities:u, offer_nonce:nonce` |
| 2 BEGIN | `session_nonce:nonce, revision:u, base_revision:u, total_body_bytes:u` |
| 3 PART | `session_nonce:nonce, revision:u, offset:u, length:u, raw[length]` |
| 4 COMMIT | `session_nonce:nonce, revision:u` |
| 5 CLEAR | `session_nonce:nonce, revision:u` (withdraw enabled UI), or `offer_nonce:nonce, revision=0` (withdraw unaccepted offer) |

Revision range 1..`0x7fffffff`, strictly increasing within a session; `base_revision=0` denotes a complete document, otherwise it must equal the currently active revision. PART chunks are strictly contiguous by byte offset and match exactly the one staged revision. BEGIN does not replace an existing staging transaction or extend its deadline. COMMIT requires all bytes, a matching nonce/revision, exact decoder end and complete semantic validation; a malformed/incomplete transaction leaves the previous active document untouched. Staging expires after two seconds; mismatched delta base, invalid commit or expired visible staging may trigger a rate-limited RESYNC. Server sends a full replacement for resync. Full replacement/delta assembly consumes the same bounded revision budget. CLEAR is withdrawal, not remote navigation.

### Client-to-server opcodes

| Opcode | Fields after opcode |
|---|---|
| 1 ENABLE | `version=1:u, capabilities=1:u, offer_nonce:nonce, session_nonce:nonce` |
| 2 DISABLE | `session_nonce:nonce` |
| 3 ACTION | `session_nonce:nonce, revision:u, page_id:u, item_id:u, sequence:u, value:u` |
| 4 RESYNC | `session_nonce:nonce, last_active_revision:u` |

ACTION contains only numeric data. For Button, value is zero. For Checkbox, value is the selected boolean 0/1 and must differ from the current authoritative value. Labels/sections/separators/progress and disabled controls cannot send actions. A sequence is nonzero, monotonic and consumed at most once in its session. Server checks nonce, exact current revision, sequence, active client, enabled demo flag, page/item/kind, permissions and quotas before computing the next state; an invalid/stale or duplicate action cannot change state. Clicks are bound to physical connection, local render epoch and revision: swap/revision/resize/menu close invalidates focus; local state never optimistically changes a server value. The server owns the subsequent revision, not the client.

### Full document body

```
string_count:u
repeat string_count: length:u, strict_utf8_bytes[length]
page_count:u
repeat page_count: page_id:u, title_string_ref:u
item_count:u
repeat item_count:
  item_id:u, page_id:u, tag:u
  text_string_ref:u      # present except Separator
  value:u                # present only if tag bit 6 set
```

References are one-based indexes into the shared deduplicated string pool; zero means no text and is allowed only for Separator. Pages and item IDs are nonzero `uint16_t`, unique (items globally within a document). Item order is the layout order on each page. `tag = kind | (flags << 3) | (value != 0 ? 64 : 0)`. Kinds are 0 Label, 1 Button, 2 Checkbox, 3 Progress, 4 Separator, 5 Section; unknown kinds/bits are rejected. Flags are one bit each: disabled=1 (Button/Checkbox only), emphasis preset=2 (Label/Button only), indented=4 (one level, requires preceding Section on the same page; Section itself cannot be indented). Checkbox value is 0–1, Progress 0–100; all other kinds value 0. Default zero values are elided and explicit zero is rejected. No raw coordinates, arbitrary style/size/weights, image IDs or nested layouts.

### Delta body (initial bounded subset)

```
update_count:u
repeat update_count:
  existing_item_id:u, mask:u
  value:u       # mask bit 0 (Checkbox/Progress only)
  disabled:u    # mask bit 1 (Button/Checkbox only, bool 0/1)
```

Masks 1..3, IDs unique and already present in the exact base document. Deltas may change values and disabled status; changes to text, layout, page order, kind, preset, etc. must use a full replacement. This makes deltas small, atomic and straightforward to validate, without an unbounded generic patch language.

## Resource and input limits

| Resource | Limit |
|---|---:|
| Pages per physical connection | 2 |
| Items across all pages | 32 |
| Section depth | 1 |
| Title / text | 64 / 128 bytes |
| Shared pool including local NUL terminators | 4096 bytes, 34 distinct strings |
| Serialized document/staging | 8192 bytes |
| Complete encoded game message / custom payload | 800 / 783 bytes |
| Staging revisions / timeout | 1 / 2 s |
| Revision attempts | 4/s, burst 2 |
| UI packets per physical connection | 64/s, burst 16 |
| Incoming encoded game-message bytes per physical connection | 51,200/s, burst 12,800 |
| Aggregate both physical connections | 128 packets/s, burst 32; 102,400 bytes/s, burst 25,600 |
| Actions per connection | 5/s, burst 2 |
| Resync requests per connection | 1/s, burst 1 |

Packets are rejected before copying/allocating; excess is dropped, not queued. The active document and staging are fixed-capacity arrays, no per-message heap allocation or virtual dispatch. The shared string pool and compact numeric item rows are traversed linearly. Native menu rendering uses bounded rows, clip/scroll and existing streamed text-container caching (recreated on semantic revisions, resize or theme changes; animated client themes retain their normal behavior). Stable local button handles are not wire IDs. UI focus is invalidated on revision, connection swap, menu close and local page navigation; a held pointer must release before a new control can capture it. Separate UI limits are not a general defense against network or GPU DDoS.

Implementation/testing details are in `src/test/server_ui_test.cpp`; run the normal `testrunner --gtest_filter=ServerUi.*`. Parser tests can also be linked independently with ASan/UBSan and GoogleTest, excluding the server-adapter-only tests. A full connection test must use the actual native menu and game message path on both 0.6/0.7, including unsupported ordinary client/server and independent dummy sessions. This is deliberately experimental; do not treat the demo adapter as an account/payment/action execution framework.


## Roadmap (not implemented by this PR)

The current v1 is only the bounded native **Custom Menus** transport/demo. Future versions may add specific server-owned views (shop, profile, quests, modes, server settings), but each real action requires a separately reviewed authoritative permission/data contract; no arbitrary commands. The following modules are **separate future pull requests**, independently negotiated, bounded and opt-in where appropriate:

1. **Custom Menus** — additional explicitly typed views and approved actions, never generic forms for secrets or payments.
2. **Custom HUD** — bounded quest, boss, score, timer, combo and rank indicators in a dedicated local panel.
3. **Custom Notifications** — bounded achievements and invitations, with local consent and dismiss controls.
4. **World UI** — bounded map labels and markers, with coordinate/visibility/geometry budgets.
5. **Context Actions** — typed TAB/spectator actions; exact target identity and permission checks.
6. **Interactive World** — NPC dialogue and terminal interaction; no arbitrary scripting or user-secret input.
7. **Server Tutorials** — guided contextual hints; always dismissible, no control hijacking.
8. **Server Visual Events** — bounded particles, light/effects and environmental animation; capped CPU/GPU work.
9. **Server Cosmetics** — server-specific emotes, trails and reward visuals using approved local assets.
10. **Server Cinematics** — opt-in, only outside active player control, with immediate exit and no input capture.

Each module needs its own capability/version, direction checks, lifecycle and resource budgets, abuse tests and compatibility review. Do not overload the current typed menu document with world primitives, scripts or arbitrary rendering.

## Verification and sizing

The reference demo was tested using the native Release client/server and real loopback connections in both protocols, with separate physical main and dummy sessions and a standard DDNet client as a compatibility check. The initial document encodes to 234 body bytes; the +10 value-only delta to 4 body bytes. The measured complete BEGIN/PART/COMMIT revisions occupy 345 and 113 game-message bytes respectively (excluding lower-level transport framing/retransmission); the largest individual demo message was 272 bytes. The maximum-pool synthetic document (2 pages, 32 items, maximal IDs) encodes to 4425 body bytes over 8 game messages, largest complete message 793 bytes.

Release tests: 11 targeted and 431 total passing (3 pre-existing disabled). The shared codec passed nine ASan/UBSan tests and a 100,000-iteration libFuzzer run. Native loopback checks included independent main/dummy counters, stale held clicks across a swap, explicit consent, withdrawal and standard-client compatibility; the sixup dummy reconnect required fresh consent and reset the counter. This does not constitute a cross-platform, GPU-performance, or real network flood benchmark. The demo remains disabled by default.
