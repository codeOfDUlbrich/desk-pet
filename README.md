# desk-pet

The [agentpet](https://github.com/ntd4996/agentpet) pet on the **Waveshare ESP32-S3-Knob-Touch-LCD-1.8**,
a round 360×360 touchscreen on a rotary knob. Three pages: **Settings / All pets** ← **Pet** (default) →
**Stats**. See [docs/PLAN.md](docs/PLAN.md) for the plan and the protocol.

Status: P0 steps 1–7: hardware, rendering, input, pages, WiFi + mDNS + WebSocket link to the host, and a
fake host (`tools/fake_server.py`). P2 device side: sprite packs and thumbnails from the host, cached in
LittleFS (`/storage/a`); the procedurally drawn pet shows until the selected pet's pack is loaded.
WiFi power save is off (the knob runs on USB power): with modem sleep, sprite transfers crawled at ~0.35 KB/s.

## Controls

| Input | Action |
|-------|--------|
| Knob | one step = one page; stops at the ends (strong buzz), tick on each change, ~150 ms slide |
| Drag | scrolls the list on Stats and Settings, with momentum |
| Tap  | Pet: sends `pet_tap` when connected (offline: cycles the demo mood). Settings: select a pet, toggle a setting, FPS − / + (sent to the host when connected) |
| Long press (~600 ms) | Pet: details card |

### Reversing the navigation

All knob / swipe policy lives in [`pet/main/input_map.h`](pet/main/input_map.h):

```c
#define NAV_MODE NAV_KNOB_PAGES   // knob = pages, touch drags scroll
#define NAV_MODE NAV_TOUCH_PAGES  // horizontal swipe = pages, knob = scroll one item
```

Change that one line and rebuild; pages handle both `page_delta` and `scroll_steps` either way.

## Layout

```
components/knob_hw    display, strip renderer, knob, touch (CST816 over I2C + INT taps), haptics
components/pet_gfx    360x360 RGB565 framebuffer in PSRAM, shapes, rings, blit, 8x16 font (Spleen)
pet/                  the app: input, pager, pages, model, network (net/proto/console), LittleFS, partitions.csv
scripts/              Docker build, flashing, backup, console, console.py (one command to the device)
tools/fake_server.py  fake agentpet host: WebSocket on :47629/device + mDNS _agentpet._tcp
tools/fake_assets.py  procedural pixel-art packs + APK1/APT1/RLE565 encoders and checkers for the fake host
tools/fake_client.py  scripted device stand-in that checks the server
tools/bdf2c.py        regenerates components/pet_gfx/font8x16.c from a BDF font
```

`components/knob_hw`, `Makefile` and `scripts/` are copied from
[desk-arcade](https://github.com/codeOfDUlbrich/desk-arcade) at commit `859f182` (not a submodule).
Changes since: knob_hw reads touch coordinates over I2C (shared bus with the DRV2605) and
disables the CST816's auto-sleep; `esp_lcd_sh8601` is pinned to 3.0.0; the Makefile only knows
`APP=pet`.

Flash layout (16 MB, `pet/partitions.csv`): nvs, otadata, phy_init, two 2 MB OTA app slots, and a
10 MB LittleFS `storage` partition mounted at `/storage` (formatted on first boot; empty in P0).

## Build and flash

ESP-IDF runs in Docker (`espressif/idf:v5.5.4`), nothing is installed on the host. Flashing runs
on the host, because Docker on macOS has no USB passthrough; it needs `esptool` and `pyserial`.
`make` alone lists all targets.

The flash target refuses to run until a factory backup of the S3 exists in `backups/`. If
desk-arcade already holds one, reuse it (the link is gitignored):

```sh
ln -s ../desk-arcade/backups backups
```

```sh
make doctor           # Docker, IDF image, esptool, pyserial, knob, backups
make backup           # once, if there is no backup yet: the S3's factory firmware into backups/
make build            # compile only (first build ~10 min)
make dev              # build + flash + console
make monitor SECS=300 # console only: FPS, page changes, select_pet / set_setting
make erase-storage CONFIRM=yes   # wipe the LittleFS partition
make restore CONFIRM=yes         # Waveshare's factory firmware back on the S3
```

Flashing this app replaces desk-arcade's partition table; `make dev` in desk-arcade puts the
arcade back (its NVS scores survive, NVS stays at 0x9000).

## Network

The device joins WiFi and opens `ws://<host>:<port>/device` (default port 47629). The host is the
fixed one saved with `make host` if there is one; otherwise, or when the fixed host fails, the first
mDNS result for `_agentpet._tcp` (while failing, the two take turns). It reconnects with backoff
(1 s doubling to 30 s; reset by a new WiFi/host setting or rejoining WiFi). The UI runs on core 1,
networking on core 0.

**WiFi credentials are kept only in the device's NVS** — never in the repo or in sdkconfig. Set them
over USB (the S3 side of the plug). On macOS, opening the port can restart the S3; `scripts/console.py`
then waits for `PET ready` and sends the command again:

```sh
make wifi SSID="My Network" PASS='secret'   # saved to NVS, reconnects at once (PASS= for an open network)
make host HOST=192.168.1.20                 # optional fixed host (or HOST=192.168.1.20:47629), tried before mDNS
make host HOST=clear                        # mDNS only
make net                                    # status: WiFi, IP, host, connection
```

The same commands work typed into any serial console: `wifi <ssid> [pass]`, `host <ip>[:port]`,
`host clear`, `net` (quote words with spaces). SSIDs up to 32 bytes (UTF-8 is fine), passwords 8–64
characters. A `$` in the password must be written `$$` for make,
or call `python3 scripts/console.py <port> wifi <ssid> <pass>` directly. Mind your shell history.

On screen: a dot on the Pet page ring and the NETWORK card at the end of the Settings list
(grey = no WiFi, amber = WiFi but no host, green = connected), with SSID, IP and host. The console
FPS line ends in `net=no-wifi|no-host|connected`.

### Fake host

```sh
make venv             # once: tools/.venv with websockets + zeroconf (gitignored)
make server           # serve + advertise; keys: 0-6 force a mood, l = level-up, q = quit
make client           # in a second terminal: scripted check of the server (or ARGS=--browse via mDNS)
```

The server sends pets / settings / care / state on `hello`, cycles moods every 8 s
(`ARGS="--mood-secs 4"`), drifts the care numbers with an occasional level-up, answers `select_pet`,
`set_setting`, `pet_tap` and `request_asset` (binary chunks of a generated sprite pack or thumbnail;
`ARGS="--asset-delay 50"` slows them down to watch the progress ring), and logs everything it receives. macOS may ask once to allow incoming
connections for Python.

## Licences

The 8×16 font is [Spleen](https://github.com/fcambus/spleen) by Frederic Cambus (BSD-2-Clause);
its licence text is in `components/pet_gfx/font8x16.c`.
