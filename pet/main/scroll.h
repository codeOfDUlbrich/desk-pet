// Vertical scrolling with drag, momentum after release, clamping at both ends, and animated
// item steps (knob scrolling in NAV_TOUCH_PAGES).
#pragma once
#include <stdbool.h>
#include "input.h"

typedef struct {
    float pos;     // content offset in px, 0 = top
    float max;     // largest pos (content height - viewport height, >= 0)
    float vel;     // px/s, momentum after release
    float target;  // animated step destination, used while stepping
    bool stepping;
} scroll_t;

// Feed one frame of input. item_h: distance of one scroll step.
void scroll_update(scroll_t *s, const input_t *in, float dt, float item_h);
