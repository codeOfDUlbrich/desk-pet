// Per-frame input events from the knob and the touch panel. What the knob and swipes *mean*
// (pages or scrolling) is decided in input_map.h.
#pragma once
#include <stdbool.h>

typedef struct {
    int page_delta;    // pages to move: +1 next, -1 previous
    int scroll_steps;  // items to scroll (+1 down); only NAV_TOUCH_PAGES produces these

    bool down;      // finger touched down this frame
    bool held;      // a finger is on the panel
    bool up;        // finger lifted this frame
    int x, y;       // current touch point (last one after lift)
    bool dragging;  // the finger moved past the tap slop during this touch
    int dx, dy;     // drag movement this frame (0 unless dragging); for scrolling
    float vx, vy;   // drag velocity in px/s, valid on the frame of the lift (momentum)

    bool tap;         // short touch without dragging, at x, y
    bool long_press;  // finger held still ~600 ms (fires once per touch, at x, y)
} input_t;

void input_init(void);
void input_poll(input_t *in, float dt);  // call once per frame
