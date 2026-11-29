// Hardware layer for the Waveshare ESP32-S3-Knob-Touch-LCD-1.8: round 360x360 ST77916 panel over
// QSPI, the bidirectional-switch knob, touch (CST816 over I2C, plus taps from its INT line) and haptics.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KNOB_W 360
#define KNOB_H 360

// RGB565, byte-swapped for the panel (it takes big-endian pixels, esp_lcd sends memory order).
static inline uint16_t knob_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    uint16_t c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
    return (uint16_t)((c >> 8) | (c << 8));
}

// Neutral grey; v is rounded down to a multiple of 8 so all channels land on exact levels.
static inline uint16_t knob_grey(int v)
{
    v = v < 0 ? 0 : v > 248 ? 248 : v & ~7;
    return knob_rgb(v, v, v);
}

// Fills rows [y0, y0+rows) of the visible circle; each row holds w pixels starting at x0.
typedef void (*knob_gen_fn)(uint16_t *dst, int y0, int rows, int x0, int w, void *ctx);

void knob_hw_init(int lcd_mhz);         // backlight, panel, strip buffers, knob, I2C, touch, haptics
void knob_push_frame(knob_gen_fn gen, void *ctx);  // render + send one frame, strip by strip
void knob_wait_idle(void);              // block until the last strip is on the panel
int knob_enc_count(void);               // knob steps since boot: +1 per click right, -1 left
int knob_taps(void);                    // touch taps since boot (INT bursts 300 ms apart)

// Touch panel orientation relative to the display: flip these if coordinates come out rotated.
#ifndef KNOB_TOUCH_SWAP_XY
#define KNOB_TOUCH_SWAP_XY 0
#endif
#ifndef KNOB_TOUCH_MIRROR_X
#define KNOB_TOUCH_MIRROR_X 0
#endif
#ifndef KNOB_TOUCH_MIRROR_Y
#define KNOB_TOUCH_MIRROR_Y 0
#endif

typedef struct {
    bool down;        // a finger is on the panel
    int x, y;         // display pixels, valid while down
    uint8_t gesture;  // CST816 register 0x01 (0 none, 1 up, 2 down, 3 left, 4 right, 5 tap, 0x0B double, 0x0C long)
} knob_touch_t;

// Read the CST816 (registers 0x01-0x06). Returns false when the controller never answered at
// boot; then only knob_taps() works. Call once per frame from one task.
bool knob_touch_read(knob_touch_t *t);

// Vibration: play one DRV2605 library effect (1 strong click, 10 double click, 14 strong buzz,
// 24 sharp tick, 47 buzz 100 %, 52 pulsing strong). Non-blocking; a no-op if the chip is absent.
enum {
    HAPTIC_CLICK = 1,
    HAPTIC_DOUBLE_CLICK = 10,
    HAPTIC_STRONG_BUZZ = 14,
    HAPTIC_TICK = 24,
    HAPTIC_BUZZ = 47,
    HAPTIC_PULSE = 52,
};
void knob_haptic(uint8_t effect);
