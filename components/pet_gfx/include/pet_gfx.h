// Full-colour 360x360 framebuffer in PSRAM for the round knob panel, plus drawing primitives.
// Pixels are RGB565 byte-swapped (knob_rgb / GFX_RGB). Every primitive is translated by the origin
// and clipped to the clip rectangle, so a page can be drawn shifted (the pager's slide transition).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "knob_hw.h"

#define GFX_W KNOB_W
#define GFX_H KNOB_H
#define GFX_FONT_W 8
#define GFX_FONT_H 16

// Compile-time colour for static tables; same value as knob_rgb().
#define GFX_RGB(r, g, b)                                                                                        \
    ((uint16_t)(((((r) & 0xF8) << 8 | ((g) & 0xFC) << 3 | ((b) >> 3)) >> 8) |                                  \
                (((((r) & 0xF8) << 8 | ((g) & 0xFC) << 3 | ((b) >> 3)) << 8) & 0xFF00)))

typedef struct {
    uint16_t *px;            // GFX_W * GFX_H pixels, row-major
    int ox, oy;              // origin: added to every coordinate
    int cx0, cy0, cx1, cy1;  // clip rectangle in screen pixels, [cx0, cx1) x [cy0, cy1)
} gfx_t;

void gfx_init(gfx_t *g);  // allocates the framebuffer in PSRAM, resets origin and clip

// knob_gen_fn for knob_push_frame(gfx_gen, g): copies strips of the framebuffer.
void gfx_gen(uint16_t *dst, int y0, int rows, int x0, int w, void *ctx);

void gfx_set_origin(gfx_t *g, int ox, int oy);
void gfx_set_clip(gfx_t *g, int x0, int y0, int x1, int y1);  // screen pixels, intersected with the screen
void gfx_reset(gfx_t *g);                                       // origin 0,0 and full-screen clip

void gfx_clear(gfx_t *g, uint16_t c);  // fill the clip rectangle
void gfx_rect(gfx_t *g, int x, int y, int w, int h, uint16_t c);
void gfx_round_rect(gfx_t *g, int x, int y, int w, int h, int r, uint16_t c);
void gfx_circle(gfx_t *g, int cx, int cy, int r, uint16_t c);  // filled
void gfx_ellipse(gfx_t *g, int cx, int cy, int rx, int ry, uint16_t c);  // filled
// Ring between radii r_out - thick and r_out, from angle a0 to a1 in degrees: 0 = 12 o'clock,
// clockwise. a1 - a0 >= 360 draws the full ring.
void gfx_ring(gfx_t *g, int cx, int cy, int r_out, int thick, float a0, float a1, uint16_t c);

// Copy a w x h RGB565 (byte-swapped) image to x, y, each pixel scaled to scale x scale.
// Pixels equal to key are skipped; pass key < 0 for an opaque copy.
void gfx_blit(gfx_t *g, const uint16_t *src, int w, int h, int x, int y, int scale, int key);

// Draw a w x h RLE565 frame (docs/PLAN.md, P2 asset spec) with its top-left at x, y: transparent runs
// are skipped, literal runs (already in panel byte order) are copied in. Stops and returns false at
// the first malformed run (length 0, past w*h, or data past len); true if the runs cover exactly w*h
// and use exactly len bytes.
bool gfx_blit_rle565(gfx_t *g, const uint8_t *d, size_t len, int w, int h, int x, int y);

// 8x16 bitmap text (ASCII 32-126, others drawn as '?'), scale 1-3. y is the top of the text.
int gfx_text_width(const char *s, int scale);
int gfx_text(gfx_t *g, const char *s, int x, int y, int scale, uint16_t c);  // returns the width
void gfx_text_center(gfx_t *g, const char *s, int cx, int y, int scale, uint16_t c);

// Half-width of the visible circle (radius GFX_W/2) at row y, minus inset; 0 outside.
int gfx_chord_half(int y, int inset);

extern const uint8_t gfx_font8x16[95][16];
