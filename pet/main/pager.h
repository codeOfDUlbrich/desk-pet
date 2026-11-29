// Page order, page changes with haptics (no wrap-around) and the slide transition.
#pragma once
#include "input.h"
#include "pet_gfx.h"

void pager_init(void);                        // starts on the Pet page
void pager_update(float dt, const input_t *in);
void pager_draw(gfx_t *g);
const char *pager_current_name(void);
