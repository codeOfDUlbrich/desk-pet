// Navigation policy: the only place that decides what the knob and horizontal swipes do.
// Switch NAV_MODE to change it; pages handle both page_delta and scroll_steps either way.
#pragma once
#include <stdlib.h>
#include "input.h"

#define NAV_KNOB_PAGES 0   // knob step = one page; touch drags scroll inside a page
#define NAV_TOUCH_PAGES 1  // horizontal swipe = one page; knob step = scroll one item

#ifndef NAV_MODE
#define NAV_MODE NAV_KNOB_PAGES
#endif

#define NAV_SWIPE_MIN_PX 50  // NAV_TOUCH_PAGES: horizontal travel that counts as a page swipe

// Called by input_poll once per frame. knob_steps: knob clicks since the last frame (+ = right).
// travel_x/travel_y: total movement of the current touch (or of the one lifted this frame).
static inline void input_map(input_t *in, int knob_steps, int travel_x, int travel_y)
{
#if NAV_MODE == NAV_KNOB_PAGES
    (void)travel_x;
    (void)travel_y;
    in->page_delta = knob_steps;
    in->scroll_steps = 0;
#elif NAV_MODE == NAV_TOUCH_PAGES
    // Swipe left = next page (content follows the finger). A mostly horizontal drag is a page
    // gesture, so it does not scroll the page vertically while it happens.
    in->page_delta = 0;
    bool horizontal = in->dragging && abs(travel_x) > abs(travel_y);
    if (horizontal) {
        in->dy = 0;
        in->vy = 0;
        if (in->up && abs(travel_x) >= NAV_SWIPE_MIN_PX) in->page_delta = travel_x < 0 ? 1 : -1;
    }
    in->scroll_steps = knob_steps;
#else
#error "NAV_MODE must be NAV_KNOB_PAGES or NAV_TOUCH_PAGES"
#endif
}
