# desk-pet — plan

Show an [agentpet](https://github.com/ntd4996/agentpet) pet on the Waveshare ESP32-S3-Knob-Touch-LCD-1.8
instead of the desktop. Three pages: **Settings / All pets** ← **Pet** (default) → **Stats**.

## Decisions

- **Transport:** WebSocket. The server runs on the Mac inside agentpet (`NWListener` + `NWProtocolWebSocket`,
  advertised over Bonjour as `_agentpet._tcp`). The device connects as a client (`esp_websocket_client`).
  The messages do not depend on the transport, so an MQTT output (e.g. for Home Assistant) can be added later.
- **Upstream:** the bridge in agentpet stays device-neutral ("Device Bridge" protocol). This firmware stays in this repo
  and is listed in agentpet's README under "Community ports".
- **Sprites:** the Mac converts them (slice → choose a clip per mood with PetBindings → ~200×200 → composite alpha onto the
  background colour → RGB565 byte-swapped → compress). The device caches them in LittleFS.
- **Device actions are cosmetic only.** No manual "feed": XP syncs to agentpet's public leaderboard.

## Protocol v1 (draft)

JSON text frames for state, binary frames for assets.

| Direction | Type | Payload |
|---|---|---|
| dev→host | `hello` | `proto:1, deviceId, caps{w,h,fmt:"rgb565be",shape:"round"}, token?` |
| host→dev | `state` | `petId, mood, chatLine, activeCount, agents[{kind,state,project}]` |
| host→dev | `care` | `level, xp, xpNext, stage, hunger, streak, tokensToday, days[14], achievements[]` |
| host→dev | `pets` | `items[{id,name,assetHash,thumbHash}], selectedId` |
| host→dev | `settings` | `animationsEnabled, animationFPS, showChat, soundMuted` |
| host→dev | binary `AP` chunks | pack / thumbnail blobs, see "P2 asset spec (v1)" below |
| dev→host | `select_pet` / `set_setting` / `pet_tap` / `request_asset` | — |
| dev→host | `approval` (P4) | `sessionId, requestId, decision` |

`mood` ∈ `idle, working, waiting, done, celebrate, sleepy, levelup` (agentpet `PetMood`).

## P0 — firmware spike (current)

Goal: run all the hardware and rendering on the device with a fake server. No agentpet changes yet.

1. **Scaffold:** reuse desk-arcade's `components/knob_hw`, the Makefile, `scripts/` (idf.sh, flash.sh, port.sh,
   monitor.py, backup) and `sdkconfig.defaults`. Copy them, or use them as a git submodule. Add an app `pet/`.
2. **Partitions:** custom `partitions.csv` — nvs, otadata, ota_0/ota_1 (2 MB each), `storage` LittleFS (~10 MB).
3. **Colour framebuffer:** 360×360 RGB565 in PSRAM, fed into the `knob_push_frame` strip generator.
   Primitives: fill, blit (with RLE/key alpha), arc/ring, circular text, a bitmap font larger than 3×5.
   *Done in `components/pet_gfx`:* key-colour blit with integer scale (RLE comes with the sprite format in P2);
   no circular text yet — the chat line is word-wrapped to the visible chord instead. Font: Spleen 8×16.
4. **Input — knob changes pages, touch works inside a page:**
   - **Knob:** 1 step = 1 page (right → next, left → previous), stops at the ends (no wrap-around), haptic
     tick on each change and a stronger buzz at an end. Page changes slide (~150 ms).
   - **Touch:** read the CST816 over I2C (expose the I2C bus handle from `knob_hw`): register 0x01 gesture,
     0x03–0x06 X/Y coordinates. *Done as `knob_touch_read()` inside `knob_hw` (the bus stays private there);
     auto-sleep is disabled (0xFE), reads are gated by the INT line while no finger is down.*
   - The knob/swipe mapping is reversible in one place: `pet/main/input_map.h` (`NAV_MODE`).
     - drag = scroll with momentum, using the coordinates so scrolling is smooth, not just "swipe = one item";
     - tap = select / toggle;
     - long press = secondary action (e.g. pet details).
   - Touch hit areas are inset from the round edge; corners of the square don't exist.
5. **Pages** (`page_t {name, enter, update(dt, const input_t *), draw(gfx_t *)}`; `input_t` carries page_delta,
   scroll_steps, touch down/move/up, drag delta + release velocity, tap, long press):
   - Pet (default): animated clip for the current mood, chat line along the edge, agent dots on the ring;
   - Stats: XP ring, level/stage, cards for hunger/streak/tokens/14-day chart, scrolled vertically by drag;
   - Settings/All pets: thumbnail list scrolled by drag, tap = select; short settings list below it
     (tap toggles; number settings such as FPS get on-screen − / + buttons, since the knob is taken).
6. **Network:** WiFi STA (credentials in NVS; for the spike, set them in `menuconfig`/Kconfig), mDNS lookup of
   `_agentpet._tcp` (with a fixed-IP fallback), WebSocket client with reconnect and backoff.
   *Done differently:* credentials are never in Kconfig/sdkconfig; they are set over the USB console
   (`wifi <ssid> <pass>`, `host <ip>[:port]`, `net`; `make wifi` / `make host` / `make net`) and kept in NVS.
   Path `/device`, backoff 1 s → 30 s. A saved fixed host is tried before mDNS (mDNS when it is unset or fails). `achievements` is received but not stored yet (`assetHash`/`thumbHash` are, since P2).
7. **Fake server** (`tools/fake_server.py`, `websockets`): sends `state`/`care`/`pets`, cycles moods, sends
   test sprites converted from a local PNG sheet, and logs the commands it receives.
   *Done with procedural sprites instead of a PNG sheet* (P2: `tools/fake_assets.py` draws a different pixel-art
   creature per pet and mood). Also advertises over zeroconf and has `tools/fake_client.py` as a scripted check.
8. **Done when:** the pet animates in the mood it is told; the knob moves between the three pages and touch-drag scrolls inside them; choosing a pet
   sends `select_pet`; on reconnect the device shows the current state again within ~2 s.

To check on the hardware: is there a knob press switch, can the backlight dim (PWM), is there a battery?

## Later phases

- **P1** agentpet fork: protocol DTOs + tests in `AgentPetCore`; `DeviceBridgeController` in `App`, which
  subscribes to `performWindowSync` output, `PetCareController.$states` and `ImagePetStore.$packs`. Off by default.
- **P1 done** (agentpet `feat/device-bridge` f1dd01b + 83846e4). Pet ids on the wire are device ids `"p"+16 hex`
  (FNV-1a 64 of the real id).
- **P2** sprite export on the Mac + cache on the device + thumbnails. Spec below (single source for both sides).

## P2 asset spec (v1)

**Sizes.** Pet frames are a fixed **192×192** canvas; thumbnails **64×64**. The host scales each source frame to fit
the box with the aspect ratio kept (nearest-neighbour when enlarging — pet art is pixel art — area/high-quality when
shrinking), centres it horizontally and aligns it to the bottom of the canvas. Pixels with alpha < 128 are
transparent; the rest are opaque, with their colour un-premultiplied.

**Pixel encoding: RLE565.** Each frame is `w*h` pixels, row-major, encoded as a sequence of runs. Each run starts with a
`u16` little-endian header:
- bit 15 = 1 → transparent run of `(hdr & 0x7FFF)` pixels, no data;
- bit 15 = 0 → literal run of `hdr` pixels, followed by `hdr` × `u16` pixels **already in panel byte order** (RGB565
  big-endian, i.e. what `knob_rgb()` returns).

Runs may cross rows; run length ≥ 1; the run lengths of a frame sum to exactly `w*h`.

**Pack blob** (one per pet, all moods), all integers little-endian:
```
0   char[4]  "APK1"
4   u16      w (192)          6  u16  h (192)
8   u8       nclips (7)       9  u8   reserved 0
10  u16      nframes_total
12  clip table, nclips × 4 bytes: { u8 fps (1–30), u8 first_frame, u8 frame_count, u8 reserved }
    clip k = mood k in this order: idle, working, waiting, done, celebrate, sleepy, levelup
..  frame table, nframes_total × 8 bytes: { u32 offset (from blob start), u32 length }
..  frame data (RLE565)
```
Two moods may share frames (the same `first_frame`/`frame_count`). At most 64 frames per pack; **the blob is at most
2 MiB** (amended after review; the host thins frames evenly until it fits). The mood→clip choice uses the user's
`PetBindingsStore` mapping.

**fps (amended after review):** the clip table's fps is a fixed default (8, or 2 for idle and sleepy). It does not
depend on the user's slider, so moving the slider never changes the hash. Devices play clips at
`settings.animationFPS`, capped at 2 for idle and sleepy (same rule as agentpet's `spriteFPS(forMood:)`).

**Thumbnail blob:** `"APT1"`, u16 w (64), u16 h (64), then one RLE565 frame (first frame of the idle clip).

**Hashes.** `pets.items[]` get two more fields: `assetHash` and `thumbHash` = 16 lowercase hex of FNV-1a 64 over the
blob bytes. They change whenever the conversion output changes.

**Transfer.**
- The device asks: `{"type":"request_asset","kind":"pack"|"thumb","id":"<device id>","hash":"<hash>"}`.
  - It sends this for the selected pet's pack when it isn't cached, and for missing thumbnails, at most 4 thumbnail
    requests in flight.
  - The host ignores requests for unknown ids or a stale hash; the device asks again after the next `pets` message.
  - Requests are reads, so they are allowed before pairing; they still go through the per-device rate limit.
- The host answers with binary WebSocket frames, each ≤ 8 KiB including a header:
  ```
  0  char[2] "AP"   2 u8 version (1)   3 u8 kind (1 = pack, 2 = thumb)
  4  u32 total_len   8 u32 offset   12 char[16] hash (ascii hex)   28 u8 id_len   29 id bytes
  .. payload (this chunk of the blob)
  ```
  Chunks are sent in order (offset ascending). They go through the bridge's backpressure: one asset transfer per
  device at a time, queued behind JSON state messages so the pet's state is never delayed by more than one chunk.
- The device writes the chunks to `/storage/a/<hash>.tmp`. When `offset+len == total_len`, it checks the magic and
  the hash, then renames the file to `<hash>.apk` / `<hash>.apt`. A mismatch deletes it. If a transfer stalls for 15 s, it is dropped
  and asked for again.
- **Device cache:** all thumbnails plus up to **3 packs** (amended: 3 × 2 MiB + a 2 MiB `.tmp` fits the 10 MiB
  partition with room for LittleFS overhead). Least-recently-used packs are evicted; the selected pet's pack is never
  evicted.
  - Before an offset-0 pack chunk, the device makes room by free bytes (`esp_littlefs_info`), not only by count.
  - It accepts an offset-0 chunk only for a (kind, hash) it requested.
  - Ids on the wire are at most 23 bytes (host and device).
- **Hashes going missing:** a `pets` item without a hash means "not converted yet", not "gone". The host keeps
  publishing the last good hashes while it reconverts. The device prunes a thumbnail only when its pet is gone from
  the list or now lists a different non-empty hash.
- **Failures are not sticky:** a failed hash, write or load is retried with a backoff (e.g. 5 s → 60 s), not only after
  the next `pets` message.

**Playback on the device.**
- The selected pet's pack is loaded into PSRAM.
- The current mood's clip plays at `settings.animationFPS` (capped at 2 for idle and sleepy, see the fps amendment);
  `animationsEnabled=false` shows the first frame.
- Drawn at 1× in the centre of the Pet page with the transparent runs skipped.
- Until the pack is cached, the procedural blob shows, with a small progress ring.
- The Settings pet list shows the thumbnails (placeholder circle until they arrive).

*Device side done* (`pet/main/asset_fmt.c`, `asset_req.c`, `asset_store.c`, `assets.c`, `gfx_blit_rle565`),
including the amendments above. How it works and what the spec left open:
- Clips play at `settings.animationFPS` (capped at 2 for idle and sleepy), not at the clip's fps (amended rule).
- **Receive into PSRAM first.** The WebSocket task only checks the header (an offset-0 chunk is taken only for a
  requested (kind, hash)) and copies the frame into a PSRAM slot. A storage task assembles the blob in PSRAM,
  checks magic + hash, validates it fully and hands a pack to the UI at once. Writing it to LittleFS happens
  afterwards, in 8 KiB pieces, only while nothing is being received. LittleFS erases every 4 KB block it writes, so
  flash manages only ~150 KB/s.
- An offset-0 chunk drops any other running transfer. Every other chunk must continue the running one exactly
  (same kind, hash and total), else the transfer is dropped and asked for again.
- Thumbnails are limited to 64 KiB. The pack LRU order is kept in `/storage/a/lru`. The pack being loaded from flash
  is pinned against eviction.
- Backoff applies to failed hashes, validation, PSRAM and writes. The stall timer (15 s) covers a running transfer,
  and requests that get no asset data at all.
- The 192×192 frame is drawn at y 66–258 (centred horizontally, ending above the chat line). The progress ring is
  a small ring at 7:30, mirroring the connection dot. Settings pet rows are 72 px high for the 64×64 thumbnails.
- Sprites need the host's `pets` hashes, which are not persisted: until the host is reached after a reboot, the
  procedural pet shows.
- **Network settings this needs** (`pet/sdkconfig.defaults`):
  - WiFi modem sleep is off (`WIFI_PS_NONE`). With it, the AP held packets until the next DTIM beacon, which
    throttled transfers to ~0.35 KB/s.
  - lwIP: a 32 KB TCP window (was 4 segments), SACK, and a 50 ms TCP timer (shorter delayed ACK).
  - The WebSocket client gets a separate TX lock, so sends do not wait while the rest of a frame arrives.
  - Code runs from PSRAM (`SPIRAM_XIP_FROM_PSRAM`), so flash writes no longer stall the UI core.
- **P2.5 open device protocol** (decided 2026-11-30: after P2 works on the knob). The bridge becomes a device-neutral
  interface; the knob becomes one reference implementation.
  - **Spec** `docs/device-protocol.md` in agentpet, versioned: transport + Bonjour discovery, handshake, messages,
    asset formats, pairing, errors.
  - **Capability negotiation in `hello.caps`:**
    - `sprite` / `thumb` sizes (default 192/64);
    - `formats` (`rle565` now; later e.g. `png`, `mono1`);
    - `features` (`state`, `care`, `pets`, `assets`, `commands`);
    - shape (round/rect).
    The host converts to fit what the device says it supports.
  - **Protocol version check** plus an `error` message.
  - **Conformance kit** in agentpet `tools/device-kit/`: fake host (for device makers), fake device (for host
    development), JSON schemas, golden blobs.
  - **desk-pet as the reference device:** a hardware layer (display/input/storage) split from the logic, so other
    ESP32 boards can port it.
  - **Upstream:** open an issue with the spec first and get the maintainer's agreement, then the PR.
  - **The spec now lives in its own repo:** https://github.com/codeOfDUlbrich/agentpet-device-protocol (`SPEC.md`).
    It supersedes the protocol notes in this file.
  - **Maintainer decisions (ntd4996/agentpet#111, 2026-12-01):**
    - no unauthenticated data path (no viewer mode in v1);
    - pairing in a Settings sheet, no focus stealing;
    - PRs 1–2 debug-only;
    - wait for #93 (shared listener helper, "Connections" section).
    
    For the knob, this makes pairing + TLS-PSK the critical path.
  - **Code backlog from the spec review and PR #93/#96 (2026-11-30):**
    - **host:**
      - device chat line from the line-pool allowlist only (drop the filter backstop);
      - listener restart only after `cancelled`;
      - remote host labels (#93) private unless shared;
      - `welcome`/`error`, caps negotiation, `get_care`, `get_pets`, `request_asset` with `hash:""`, `reaction`,
        `level`/`stage`/`credit` in `pets`;
      - `animationSpeed`, also sent as `animationFPS`;
    - **device:**
      - "Speed" label;
      - Clear cache + factory reset;
      - browsing other pets' stats and sprites;
      - local petting reaction for viewers;
      - NVS encryption for the pairing key (P3).
- **P3** device actions → `@MainActor` setters (`selectedPetID`, settings, `petTap`), pairing code.
  **Host authentication (required before real use; flagged by security review of d52590c):** today any LAN peer can
  advertise `_agentpet._tcp` and become the device's host over plain `ws://`. It can't read secrets from the device,
  but it can send it fake state and receive its commands. Fix: during pairing, store a shared token in NVS on both
  sides. On connect the device sends a nonce and the host must answer with `HMAC(token, nonce)` before the device
  applies any message. Once a host is paired, only it is accepted (mDNS is only used to find its current IP).
  Optionally wss:// with a pinned cert.
- **P4** approve/deny with the knob, split-mode project pets, OTA, upstream issue + PR.
