// A screen of the UI. The pager owns which page is shown and slides between them.
#pragma once
#include "input.h"
#include "net.h"
#include "pet_gfx.h"

// Shared layout for the round panel: content stays this far inside the edge.
#define UI_CX (GFX_W / 2)
#define UI_CY (GFX_H / 2)
#define UI_INSET 30
#define UI_DOTS_Y (GFX_H - 22)  // page dots; content ends above UI_CONTENT_BOTTOM
#define UI_CONTENT_TOP 36
#define UI_CONTENT_BOTTOM (GFX_H - 38)

// Palette (RGB565, byte-swapped).
#define C_BG GFX_RGB(16, 18, 28)
#define C_CARD GFX_RGB(36, 40, 58)
#define C_CARD_HI GFX_RGB(56, 64, 100)
#define C_TEXT GFX_RGB(236, 236, 244)
#define C_DIM GFX_RGB(140, 144, 168)
#define C_ACCENT GFX_RGB(255, 176, 64)
#define C_GOOD GFX_RGB(96, 216, 128)
#define C_WARN GFX_RGB(248, 192, 64)
#define C_TRACK GFX_RGB(48, 52, 72)

typedef struct {
    const char *name;
    void (*enter)(void);                            // the page is about to be shown
    void (*update)(float dt, const input_t *in);    // once per frame while shown
    void (*draw)(gfx_t *g);                         // fill the clip rectangle (origin may be shifted)
} page_t;

extern const page_t page_settings, page_pet, page_stats;

// True when (x, y) is inside the visible circle minus inset: use for every tap target.
static inline bool ui_in_circle(int x, int y, int inset)
{
    int dx = x - UI_CX, dy = y - UI_CY, r = GFX_W / 2 - inset;
    return dx * dx + dy * dy <= r * r;
}

// Connection colour: grey = no WiFi, amber = WiFi but no host, green = connected.
static inline uint16_t ui_net_color(net_state_t st)
{
    return st == NET_CONNECTED ? C_GOOD : st == NET_NO_HOST ? C_WARN : C_DIM;
}
