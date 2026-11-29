#include "input.h"

#include <stdio.h>
#include <string.h>
#include "input_map.h"
#include "knob_hw.h"

#define TAP_SLOP_PX 12      // movement that turns a touch into a drag
#define LONG_PRESS_S 0.6f   // held still this long = long press
#define VEL_SMOOTH 0.35f    // weight of the newest sample in the drag velocity average

static int s_last_enc, s_last_taps;
static bool s_touch_ok;   // the CST816 answers on I2C; otherwise taps come from its INT line
static bool s_was_down;
static float s_held_s;
static int s_x0, s_y0, s_px, s_py;  // touch start, previous point
static bool s_dragging, s_long_fired;
static float s_vx, s_vy;

void input_init(void)
{
    s_last_enc = knob_enc_count();
    s_last_taps = knob_taps();
    knob_touch_t t;
    s_touch_ok = knob_touch_read(&t);
    printf("INPUT touch=%s nav=%s\n", s_touch_ok ? "i2c" : "int-taps-only",
           NAV_MODE == NAV_KNOB_PAGES ? "knob-pages" : "touch-pages");
}

void input_poll(input_t *in, float dt)
{
    memset(in, 0, sizeof(*in));
    int enc = knob_enc_count(), taps = knob_taps();
    int knob_steps = enc - s_last_enc;
    bool int_tap = taps != s_last_taps;
    s_last_enc = enc;
    s_last_taps = taps;

    knob_touch_t t = {0};
    if (s_touch_ok) knob_touch_read(&t);

    if (t.down) {
        if (!s_was_down) {
            in->down = true;
            s_x0 = s_px = t.x;
            s_y0 = s_py = t.y;
            s_held_s = 0;
            s_dragging = s_long_fired = false;
            s_vx = s_vy = 0;
        }
        s_held_s += dt;
        in->held = true;
        in->x = t.x;
        in->y = t.y;
        int ax = t.x - s_x0, ay = t.y - s_y0;
        if (!s_dragging && ax * ax + ay * ay > TAP_SLOP_PX * TAP_SLOP_PX) {
            s_dragging = true;
            s_px = s_x0;  // the first drag frame includes the slop, so content stays under the finger
            s_py = s_y0;
        }
        if (s_dragging) {
            in->dx = t.x - s_px;
            in->dy = t.y - s_py;
            if (dt > 0) {
                s_vx += VEL_SMOOTH * (in->dx / dt - s_vx);
                s_vy += VEL_SMOOTH * (in->dy / dt - s_vy);
            }
        } else if (!s_long_fired && s_held_s >= LONG_PRESS_S) {
            in->long_press = true;
            s_long_fired = true;
        }
        s_px = t.x;
        s_py = t.y;
    } else if (s_was_down) {
        in->up = true;
        in->x = s_px;
        in->y = s_py;
        if (s_dragging) {
            in->vx = s_vx;
            in->vy = s_vy;
        } else if (!s_long_fired) {
            in->tap = true;
        }
    } else if (!s_touch_ok && int_tap) {
        in->tap = true;  // no coordinates: treat as a tap in the centre
        in->x = KNOB_W / 2;
        in->y = KNOB_H / 2;
    }
    in->dragging = (in->held || in->up) && s_dragging;
    int travel_x = in->held || in->up ? in->x - s_x0 : 0;
    int travel_y = in->held || in->up ? in->y - s_y0 : 0;
    s_was_down = t.down;
    input_map(in, knob_steps, travel_x, travel_y);
}
