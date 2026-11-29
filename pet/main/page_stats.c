// Stats page: XP ring around the edge; level and stage, then cards for hunger, streak, tokens
// today and a 14-day chart, scrolled vertically by drag (or by knob in NAV_TOUCH_PAGES).
#include <stdint.h>
#include <stdio.h>
#include "page.h"
#include "pet_model.h"
#include "scroll.h"

#define CARD_X 66
#define CARD_W (GFX_W - 2 * CARD_X)
#define CARD_GAP 12
#define HEADER_H 92
#define CARD_H 64
#define CHART_H 112

static scroll_t s_scroll;

static int content_height(void)
{
    return HEADER_H + 3 * (CARD_H + CARD_GAP) + CHART_H + CARD_GAP;
}

static void enter(void)
{
    s_scroll = (scroll_t){0};
}

static void update(float dt, const input_t *in)
{
    // Content starts in the middle of the viewport and may scroll until the last card sits there.
    s_scroll.max = content_height() - (UI_CONTENT_BOTTOM - UI_CONTENT_TOP) / 2 - CHART_H / 2;
    scroll_update(&s_scroll, in, dt, CARD_H + CARD_GAP);
}

static void fmt_tokens(char *b, size_t n, int v)
{
    if (v >= 1000000) snprintf(b, n, "%d.%dM", v / 1000000, v / 100000 % 10);
    else if (v >= 1000) snprintf(b, n, "%d.%dk", v / 1000, v / 100 % 10);
    else snprintf(b, n, "%d", v);
}

static void card(gfx_t *g, int y, int h, const char *label)
{
    gfx_round_rect(g, CARD_X, y, CARD_W, h, 14, C_CARD);
    gfx_text(g, label, CARD_X + 14, y + 10, 1, C_DIM);
}

static void draw_chart(gfx_t *g, int y, const pet_model_t *m)
{
    card(g, y, CHART_H, "14 days");
    int max = 1;
    for (int i = 0; i < PET_DAYS; i++)
        if (m->care.days[i] > max) max = m->care.days[i];
    const int bx = CARD_X + 16, bw = (CARD_W - 32) / PET_DAYS, base = y + CHART_H - 14, hmax = CHART_H - 46;
    for (int i = 0; i < PET_DAYS; i++) {
        int h = (int)((int64_t)m->care.days[i] * hmax / max);  // days can be millions of tokens
        if (h < 2) h = 2;
        gfx_rect(g, bx + i * bw + 1, base - h, bw - 3, h, i == PET_DAYS - 1 ? C_ACCENT : C_CARD_HI);
    }
}

static void draw(gfx_t *g)
{
    const pet_model_t *m = pet_model_frame();
    char b[32];
    gfx_clear(g, C_BG);

    // Scrolling content, clipped above the page dots and below the top edge.
    int ox = g->ox;
    gfx_set_clip(g, ox, UI_CONTENT_TOP, ox + GFX_W, UI_CONTENT_BOTTOM);
    int y = UI_CONTENT_TOP + 24 - (int)s_scroll.pos;

    snprintf(b, sizeof(b), "Lv %d", m->care.level);
    gfx_text_center(g, b, UI_CX, y, 3, C_TEXT);
    gfx_text_center(g, m->care.stage, UI_CX, y + 50, 1, C_ACCENT);
    snprintf(b, sizeof(b), "%d / %d XP", m->care.xp, m->care.xp_next);
    gfx_text_center(g, b, UI_CX, y + 70, 1, C_DIM);
    y += HEADER_H;

    card(g, y, CARD_H, "Hunger");
    int bar = CARD_W - 28, fill = bar * m->care.hunger / 100;
    gfx_round_rect(g, CARD_X + 14, y + 36, bar, 12, 6, C_TRACK);
    if (fill > 0) gfx_round_rect(g, CARD_X + 14, y + 36, fill, 12, 6, m->care.hunger > 70 ? C_WARN : C_GOOD);
    snprintf(b, sizeof(b), "%d%%", m->care.hunger);
    gfx_text(g, b, CARD_X + CARD_W - 14 - gfx_text_width(b, 1), y + 10, 1, C_TEXT);
    y += CARD_H + CARD_GAP;

    card(g, y, CARD_H, "Streak");
    snprintf(b, sizeof(b), "%d day%s", m->care.streak, m->care.streak == 1 ? "" : "s");
    gfx_text(g, b, CARD_X + 14, y + 28, 2, C_TEXT);
    y += CARD_H + CARD_GAP;

    card(g, y, CARD_H, "Tokens today");
    fmt_tokens(b, sizeof(b), m->care.tokens_today);
    gfx_text(g, b, CARD_X + 14, y + 28, 2, C_TEXT);
    y += CARD_H + CARD_GAP;

    draw_chart(g, y, m);

    // XP ring on top, full screen.
    gfx_set_clip(g, ox, 0, ox + GFX_W, GFX_H);
    float frac = m->care.xp_next > 0 ? (float)m->care.xp / m->care.xp_next : 0;
    if (frac > 1) frac = 1;
    gfx_ring(g, UI_CX, UI_CY, 176, 10, 0, 360, C_TRACK);
    if (frac > 0) gfx_ring(g, UI_CX, UI_CY, 176, 10, 0, 360 * frac, C_ACCENT);
}

const page_t page_stats = {.name = "stats", .enter = enter, .update = update, .draw = draw};
