#include "pager.h"

#include <stdio.h>
#include "knob_hw.h"
#include "page.h"

#define SLIDE_S 0.15f

static const page_t *const PAGES[] = {&page_settings, &page_pet, &page_stats};
#define NPAGES (int)(sizeof(PAGES) / sizeof(PAGES[0]))
#define DEFAULT_PAGE 1

static int s_cur = DEFAULT_PAGE;
static int s_from = -1;  // page sliding out, -1 when no transition runs
static float s_t;        // transition time

void pager_init(void)
{
    s_cur = DEFAULT_PAGE;
    s_from = -1;
    PAGES[s_cur]->enter();
}

const char *pager_current_name(void)
{
    return PAGES[s_cur]->name;
}

static void go(int delta)
{
    int to = s_cur + delta;
    if (to < 0) to = 0;
    if (to > NPAGES - 1) to = NPAGES - 1;
    if (to == s_cur) {
        knob_haptic(HAPTIC_STRONG_BUZZ);  // already at the first / last page
        return;
    }
    knob_haptic(HAPTIC_TICK);
    s_from = s_cur;  // a step during a slide restarts it from the page being shown
    s_cur = to;
    s_t = 0;
    PAGES[s_cur]->enter();
    printf("PAGE %s\n", PAGES[s_cur]->name);
}

void pager_update(float dt, const input_t *in)
{
    if (in->page_delta) go(in->page_delta);
    if (s_from >= 0) {
        s_t += dt;
        if (s_t >= SLIDE_S) s_from = -1;
    }
    static const input_t none;
    PAGES[s_cur]->update(dt, s_from >= 0 ? &none : in);  // no touch while sliding
}

static void draw_dots(gfx_t *g)
{
    const int gap = 16, x0 = UI_CX - (NPAGES - 1) * gap / 2;
    for (int i = 0; i < NPAGES; i++) {
        if (i == s_cur) gfx_circle(g, x0 + i * gap, UI_DOTS_Y, 5, C_TEXT);
        else gfx_circle(g, x0 + i * gap, UI_DOTS_Y, 3, C_DIM);
    }
}

static void draw_at(gfx_t *g, const page_t *p, int ox)
{
    gfx_set_origin(g, ox, 0);
    gfx_set_clip(g, ox, 0, ox + GFX_W, GFX_H);
    p->draw(g);
}

void pager_draw(gfx_t *g)
{
    if (s_from < 0) {
        draw_at(g, PAGES[s_cur], 0);
    } else {
        float p = s_t / SLIDE_S;
        if (p > 1) p = 1;
        p = 1 - (1 - p) * (1 - p) * (1 - p);  // ease out
        int dir = s_cur > s_from ? 1 : -1;     // next page comes in from the right
        int shift = (int)(p * GFX_W);
        draw_at(g, PAGES[s_from], -dir * shift);
        draw_at(g, PAGES[s_cur], dir * (GFX_W - shift));
    }
    gfx_reset(g);
    draw_dots(g);
}
