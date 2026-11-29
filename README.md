# desk-pet

The [agentpet](https://github.com/ntd4996/agentpet) pet on the **Waveshare ESP32-S3-Knob-Touch-LCD-1.8**,
a round 360×360 touchscreen on a rotary knob. Three pages: **Settings / All pets** ← **Pet** (default) →
**Stats**. See [docs/PLAN.md](docs/PLAN.md) for the plan and the protocol.

Status: P0 steps 1–5 (hardware, rendering, input and pages with demo data). No network yet; the
pet is a procedurally drawn placeholder.

## Controls

| Input | Action |
|-------|--------|
| Knob | one step = one page; stops at the ends (strong buzz), tick on each change, ~150 ms slide |
| Drag | scrolls the list on Stats and Settings, with momentum |
| Tap  | Pet: cycle the demo mood (P0 only). Settings: select a pet (logs `select_pet <id>`), toggle a setting, FPS − / + |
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
pet/                  the app: input, pager, pages, model, LittleFS mount, partitions.csv
scripts/              Docker build, flashing, backup, console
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

## Licences

The 8×16 font is [Spleen](https://github.com/fcambus/spleen) by Frederic Cambus (BSD-2-Clause);
its licence text is in `components/pet_gfx/font8x16.c`.
