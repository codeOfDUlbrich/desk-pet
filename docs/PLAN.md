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
| host→dev | `pets` | `items[{id,name,assetHash}], selectedId` |
| host→dev | `settings` | `animationsEnabled, animationFPS, showChat, soundMuted` |
| host→dev | `asset.begin/chunk/end` | `petId, hash, clip, frame, w, h, enc` + binary chunks |
| dev→host | `select_pet` / `set_setting` / `pet_tap` / `request_assets` | — |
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
   Path `/device`, backoff 1 s → 30 s. A saved fixed host is tried before mDNS (mDNS when it is unset or fails). `assetHash` and `achievements` are received but not stored yet (P2).
7. **Fake server** (`tools/fake_server.py`, `websockets`): sends `state`/`care`/`pets`, cycles moods, sends
   test sprites converted from a local PNG sheet, and logs the commands it receives.
   *Done without sprites* (binary `asset.*` frames are P2; the device ignores binary frames). Also advertises
   over zeroconf and has `tools/fake_client.py` as a scripted check.
8. **Done when:** the pet animates in the mood it is told; the knob moves between the three pages and touch-drag scrolls inside them; choosing a pet
   sends `select_pet`; on reconnect the device shows the current state again within ~2 s.

To check on the hardware: is there a knob press switch, can the backlight dim (PWM), is there a battery?

## Later phases

- **P1** agentpet fork: protocol DTOs + tests in `AgentPetCore`; `DeviceBridgeController` in `App`, which
  subscribes to `performWindowSync` output, `PetCareController.$states` and `ImagePetStore.$packs`. Off by default.
- **P2** sprite export on the Mac + cache on the device + thumbnails.
- **P3** device actions → `@MainActor` setters (`selectedPetID`, settings, `petTap`), pairing code.
  **Host authentication (required before real use; flagged by security review of d52590c):** today any LAN peer can
  advertise `_agentpet._tcp` and become the device's host over plain `ws://`. It can't read secrets from the device,
  but it can send it fake state and receive its commands. Fix: during pairing, store a shared token in NVS on both
  sides. On connect the device sends a nonce and the host must answer with `HMAC(token, nonce)` before the device
  applies any message. Once a host is paired, only it is accepted (mDNS is only used to find its current IP).
  Optionally wss:// with a pinned cert.
- **P4** approve/deny with the knob, split-mode project pets, OTA, upstream issue + PR.
