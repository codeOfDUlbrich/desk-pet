#include "scroll.h"

#include <math.h>

#define FRICTION 4.0f    // momentum decay per second (exponential)
#define MIN_VEL 8.0f     // px/s below which momentum stops
#define STEP_RATE 14.0f  // how fast a step animation closes in (1/s)

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

void scroll_update(scroll_t *s, const input_t *in, float dt, float item_h)
{
    if (s->max < 0) s->max = 0;
    if (in->scroll_steps) {
        float from = s->stepping ? s->target : s->pos;
        s->target = clampf(roundf(from / item_h + in->scroll_steps) * item_h, 0, s->max);
        s->stepping = true;
        s->vel = 0;
    }
    if (in->held) {
        s->stepping = false;
        s->vel = 0;
        s->pos -= in->dy;  // content follows the finger
    } else if (in->up) {
        s->vel = -in->vy;
    } else if (s->stepping) {
        s->pos += (s->target - s->pos) * (1.0f - expf(-STEP_RATE * dt));
        if (fabsf(s->target - s->pos) < 0.5f) {
            s->pos = s->target;
            s->stepping = false;
        }
    } else if (s->vel != 0) {
        s->pos += s->vel * dt;
        s->vel *= expf(-FRICTION * dt);
        if (fabsf(s->vel) < MIN_VEL) s->vel = 0;
    }
    float c = clampf(s->pos, 0, s->max);
    if (c != s->pos) {
        s->pos = c;
        s->vel = 0;
    }
}
