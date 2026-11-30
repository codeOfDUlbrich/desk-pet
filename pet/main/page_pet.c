// Pet page (default): the selected pet's sprite clip for the current mood (P2 pack from the host), or
// a procedurally drawn placeholder pet until the pack is loaded, the chat line near the bottom edge,
// and one dot per active agent on the ring. Long press shows a details card.
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "assets.h"
#include "knob_hw.h"
#include "page.h"
#include "pet_model.h"

#define PET_Y 168     // body centre
#define PET_R 64      // body radius at rest
#define DETAILS_S 4.0f
#define SPRITE_X (UI_CX - APK_W / 2)
#define SPRITE_Y 66  // the 192x192 frame ends where the chat band starts (y 258)

static float s_t;        // animation clock, seconds
static float s_details;  // seconds left on the details card

static const uint16_t MOOD_BG[MOOD_COUNT] = {
    [MOOD_IDLE] = GFX_RGB(16, 24, 40),      [MOOD_WORKING] = GFX_RGB(16, 32, 48),
    [MOOD_WAITING] = GFX_RGB(40, 32, 16),   [MOOD_DONE] = GFX_RGB(16, 40, 24),
    [MOOD_CELEBRATE] = GFX_RGB(48, 16, 48), [MOOD_SLEEPY] = GFX_RGB(8, 8, 24),
    [MOOD_LEVELUP] = GFX_RGB(48, 40, 8),
};
#define C_BODY GFX_RGB(120, 216, 200)
#define C_BODY_SHADE GFX_RGB(80, 168, 160)
#define C_EYE GFX_RGB(24, 28, 40)
#define C_CHEEK GFX_RGB(248, 144, 160)

static void enter(void)
{
    s_details = 0;
}

static void update(float dt, const input_t *in)
{
    const pet_model_t *m = pet_model_frame();
    if (m->settings.animations_enabled) s_t = fmodf(s_t + dt, 960.0f);  // wrapped: a float clock stops advancing after days
    if (s_details > 0) s_details -= dt;
    if (in->tap) {
        if (net_connected()) {
            printf("pet_tap\n");
            net_send_pet_tap();  // the host decides the reaction
        } else {
            // DEMO while offline: tap cycles the mood.
            pet_model_t *w = pet_model_lock();
            pet_mood_t mood = w->mood = (w->mood + 1) % MOOD_COUNT;
            pet_model_unlock();
            printf("DEMO mood=%s\n", pet_mood_name(mood));
        }
        knob_haptic(HAPTIC_CLICK);
    }
    if (in->long_press) {
        s_details = s_details > 0 ? 0 : DETAILS_S;
        knob_haptic(HAPTIC_DOUBLE_CLICK);
    }
}

// Eyes: open (pupils offset by look_x/look_y), closed (lines) or happy (upper arcs).
typedef enum { EYES_OPEN, EYES_CLOSED, EYES_HAPPY } eyes_t;

static void draw_eyes(gfx_t *g, int cx, int cy, eyes_t eyes, float look_x, float look_y, float blink)
{
    for (int s = -1; s <= 1; s += 2) {
        int ex = cx + s * 22, ey = cy;
        switch (eyes) {
        case EYES_CLOSED:
            gfx_round_rect(g, ex - 9, ey, 18, 4, 2, C_EYE);
            break;
        case EYES_HAPPY:
            gfx_ring(g, ex, ey + 6, 11, 4, -70, 70, C_EYE);
            break;
        case EYES_OPEN: {
            int ry = (int)(12 * (1 - blink));
            if (ry < 2) {
                gfx_round_rect(g, ex - 9, ey, 18, 4, 2, C_EYE);
                break;
            }
            gfx_ellipse(g, ex, ey, 10, ry, GFX_RGB(255, 255, 255));
            int px = ex + (int)(look_x * 4), py = ey + (int)(look_y * 4 * (1 - blink));
            gfx_ellipse(g, px, py, 6, ry * 6 / 12 > 1 ? ry * 6 / 12 : 1, C_EYE);
            gfx_circle(g, px + 2, py - 2, 2, GFX_RGB(255, 255, 255));
            break;
        }
        }
    }
}

static void draw_pet(gfx_t *g, pet_mood_t mood, float t)
{
    int cx = UI_CX, cy = PET_Y;
    float rx = PET_R, ry = PET_R;
    float look_x = 0, look_y = 0, blink = 0;
    eyes_t eyes = EYES_OPEN;
    float ph = fmodf(t, 3.2f);  // blink every 3.2 s
    if (ph < 0.15f) blink = sinf(ph / 0.15f * (float)M_PI);

    switch (mood) {
    case MOOD_IDLE:  // slow breathing
        ry += 3 * sinf(t * 2.0f);
        rx -= 2 * sinf(t * 2.0f);
        break;
    case MOOD_WORKING:  // quick bob, eyes scanning side to side
        cy += (int)(4 * sinf(t * 9.0f));
        look_x = sinf(t * 2.5f) > 0 ? 1 : -1;
        look_y = 0.5f;
        break;
    case MOOD_WAITING:  // sway, looking up
        cx += (int)(8 * sinf(t * 1.5f));
        look_y = -1;
        look_x = 0.4f * sinf(t * 1.5f);
        break;
    case MOOD_DONE:  // content little hop every second
        eyes = EYES_HAPPY;
        cy -= (int)(10 * fmaxf(0, sinf(t * 2 * (float)M_PI)));
        break;
    case MOOD_CELEBRATE: {  // bouncing with squash on landing
        float b = fabsf(sinf(t * 5.0f));
        cy -= (int)(34 * b);
        rx += (1 - b) * 10;
        ry -= (1 - b) * 8;
        eyes = EYES_HAPPY;
        break;
    }
    case MOOD_SLEEPY:  // slow deep breathing, eyes shut, sinking a little
        eyes = EYES_CLOSED;
        ry += 4 * sinf(t * 1.2f) - 6;
        rx += 6;
        cy += 8;
        break;
    case MOOD_LEVELUP:  // pulsing, glowing rings
        rx += 6 * sinf(t * 6.0f);
        ry += 6 * sinf(t * 6.0f);
        look_y = -0.5f;
        break;
    default:
        break;
    }

    if (mood == MOOD_LEVELUP) {
        for (int i = 0; i < 3; i++) {
            float k = fmodf(t * 0.8f + i / 3.0f, 1.0f);
            uint16_t c = k < 0.5f ? C_ACCENT : C_WARN;
            gfx_ring(g, cx, cy, (int)(PET_R + 10 + k * 60), 3, 0, 360, c);
        }
    }
    if (mood == MOOD_CELEBRATE) {  // confetti orbiting the pet
        static const uint16_t confetti[] = {GFX_RGB(255, 96, 96), GFX_RGB(96, 200, 255), GFX_RGB(255, 224, 96),
                                            GFX_RGB(160, 255, 128)};
        for (int i = 0; i < 12; i++) {
            float a = t * 1.7f + i * (2 * (float)M_PI / 12);
            int r = 100 + (int)(10 * sinf(t * 3 + i));
            gfx_rect(g, UI_CX + (int)(r * cosf(a)) - 3, PET_Y + (int)(r * sinf(a)) - 3, 6, 6, confetti[i % 4]);
        }
    }

    // shadow, body, belly highlight
    int floor_y = PET_Y + PET_R + 6;
    int shadow = (int)(PET_R * 0.8f - (PET_Y - cy) * 0.4f);
    gfx_ellipse(g, UI_CX + (cx - UI_CX), floor_y, shadow > 10 ? shadow : 10, 7, GFX_RGB(8, 10, 16));
    gfx_ellipse(g, cx, cy, (int)rx, (int)ry, C_BODY_SHADE);
    gfx_ellipse(g, cx - 3, cy - 4, (int)rx - 5, (int)ry - 6, C_BODY);
    gfx_ellipse(g, cx - (int)(rx * 0.35f), cy - (int)(ry * 0.45f), 10, 6, GFX_RGB(200, 248, 240));

    int eye_y = cy - (int)(ry * 0.15f);
    draw_eyes(g, cx, eye_y, eyes, look_x, look_y, blink);
    if (eyes == EYES_HAPPY || mood == MOOD_IDLE) {
        gfx_ellipse(g, cx - 38, eye_y + 18, 8, 5, C_CHEEK);
        gfx_ellipse(g, cx + 38, eye_y + 18, 8, 5, C_CHEEK);
    }
    // mouth
    int my = eye_y + 26;
    if (mood == MOOD_SLEEPY || mood == MOOD_WAITING) gfx_circle(g, cx, my, 4, C_EYE);
    else if (mood == MOOD_WORKING) gfx_rect(g, cx - 7, my, 14, 3, C_EYE);
    else gfx_ring(g, cx, my - 6, 10, 3, 110, 250, C_EYE);

    // mood extras above the head
    int top = cy - (int)ry - 28;
    if (mood == MOOD_SLEEPY) {
        float k = fmodf(t * 0.5f, 1.0f);
        gfx_text(g, "z", cx + 40, top - (int)(k * 20) + 10, 1, C_DIM);
        gfx_text(g, "Z", cx + 56, top - (int)(k * 20) - 10, 2, C_DIM);
    } else if (mood == MOOD_WAITING) {
        int n = (int)(t * 2.5f) % 4;
        for (int i = 0; i < n; i++) gfx_circle(g, cx - 16 + i * 16, top, 4, C_WARN);
    } else if (mood == MOOD_LEVELUP) {
        gfx_text_center(g, "LEVEL UP!", UI_CX, UI_CONTENT_TOP + 10, 2, C_ACCENT);
    }
}

// The current mood's clip at the animation FPS setting, capped at 2 for idle and sleepy (the clip
// table's fps is only a default); the first frame while animations are off. t only advances while
// they are on.
static void draw_sprite(gfx_t *g, const apk_t *pack, pet_mood_t mood, const pet_model_t *m, float t)
{
    int fps = m->settings.animation_fps < 1 ? 1 : m->settings.animation_fps > 30 ? 30 : m->settings.animation_fps;
    if ((mood == MOOD_IDLE || mood == MOOD_SLEEPY) && fps > 2) fps = 2;
    const uint8_t *d;
    size_t len;
    apk_frame(pack, mood, m->settings.animations_enabled ? (int)(t * fps) : 0, &d, &len);
    gfx_blit_rle565(g, d, len, APK_W, APK_H, SPRITE_X, SPRITE_Y);
}

// Small ring at 7:30 (mirroring the connection dot) while the selected pet's pack is on its way.
static void draw_progress(gfx_t *g, float f)
{
    int x = UI_CX - 117, y = UI_CY + 117;
    gfx_ring(g, x, y, 9, 3, 0, 360, C_TRACK);
    if (f > 0) gfx_ring(g, x, y, 9, 3, 0, 360 * f, C_ACCENT);
}

// Up to two lines of chat text, word-wrapped to the visible chord, ending above the page dots.
// The band behind it is cleared to bg so mood effects never run through the text.
static void draw_chat(gfx_t *g, const char *msg, uint16_t bg)
{
    const int y1 = 262, y2 = 282;
    int band = gfx_chord_half(y1 - 4, 0);
    gfx_rect(g, UI_CX - band, y1 - 4, 2 * band, y2 + GFX_FONT_H + 4 - (y1 - 4), bg);
    int w1 = 2 * gfx_chord_half(y1 + GFX_FONT_H, UI_INSET) / GFX_FONT_W;  // chars per line
    int w2 = 2 * gfx_chord_half(y2 + GFX_FONT_H, UI_INSET) / GFX_FONT_W;
    char line[48];
    int len = (int)strlen(msg);
    int cut = len;
    if (cut > w1) {
        cut = w1;
        while (cut > 0 && msg[cut] != ' ') cut--;
        if (cut == 0) cut = w1;
    }
    if (cut > (int)sizeof(line) - 1) cut = sizeof(line) - 1;
    memcpy(line, msg, cut);
    line[cut] = 0;
    gfx_text_center(g, line, UI_CX, y1, 1, C_TEXT);
    const char *rest = msg + cut;
    while (*rest == ' ') rest++;
    if (!*rest) return;
    int n = (int)strlen(rest);
    if (n > w2) {  // still too long: ellipsis
        n = w2 - 3 > 0 ? w2 - 3 : 0;
        if (n > (int)sizeof(line) - 4) n = sizeof(line) - 4;
        memcpy(line, rest, n);
        strcpy(line + n, "...");
    } else {
        if (n > (int)sizeof(line) - 1) n = sizeof(line) - 1;
        memcpy(line, rest, n);
        line[n] = 0;
    }
    gfx_text_center(g, line, UI_CX, y2, 1, C_DIM);
}

// One dot per active agent on the ring near the edge, spread over the top arc.
static void draw_agents(gfx_t *g, const pet_model_t *m, float t)
{
    int n = m->agent_count;
    for (int i = 0; i < n; i++) {
        float a = ((i - (n - 1) / 2.0f) * 14.0f) * (float)M_PI / 180.0f;  // 14 degrees apart around 12 o'clock
        int x = UI_CX + (int)(166 * sinf(a)), y = UI_CY - (int)(166 * cosf(a));
        uint16_t c = m->agents[i].state == AGENT_WORKING ? C_GOOD : m->agents[i].state == AGENT_WAITING ? C_WARN : C_DIM;
        int r = 5;
        if (m->agents[i].state == AGENT_WORKING && sinf(t * 6 + i) > 0) r = 6;
        gfx_circle(g, x, y, r, c);
    }
}

static void draw_details(gfx_t *g, const pet_model_t *m)
{
    char b[40];
    gfx_round_rect(g, 70, 96, 220, 150, 16, C_CARD);
    const char *name = m->pet_id;
    for (int i = 0; i < m->pet_count; i++)
        if (!strcmp(m->pets[i].id, m->pet_id)) name = m->pets[i].name;
    gfx_text_center(g, name, UI_CX, 108, 2, C_TEXT);
    snprintf(b, sizeof(b), "Lv %d  %s", m->care.level, m->care.stage);
    gfx_text_center(g, b, UI_CX, 148, 1, C_TEXT);
    snprintf(b, sizeof(b), "mood: %s", pet_mood_name(m->mood));
    gfx_text_center(g, b, UI_CX, 170, 1, C_DIM);
    snprintf(b, sizeof(b), "%d agent%s active", m->agent_count, m->agent_count == 1 ? "" : "s");
    gfx_text_center(g, b, UI_CX, 192, 1, C_DIM);
    gfx_text_center(g, "hold to close", UI_CX, 218, 1, C_DIM);
}

static void draw(gfx_t *g)
{
    const pet_model_t *m = pet_model_frame();
    uint16_t bg = MOOD_BG[m->mood < MOOD_COUNT ? m->mood : MOOD_IDLE];
    gfx_clear(g, bg);
    // Animation FPS setting: the placeholder moves in steps of 1/fps (sprite clips use their own fps).
    float fps = m->settings.animation_fps > 0 ? (float)m->settings.animation_fps : 12;
    float t = floorf(s_t * fps) / fps;
    draw_agents(g, m, t);
    const pet_entry_t *sel = pet_model_selected(m);
    const apk_t *pack = sel ? assets_ui_pack(sel->asset_hash) : NULL;
    if (s_details > 0) {
        draw_details(g, m);
    } else {
        if (pack) draw_sprite(g, pack, m->mood, m, s_t);
        else draw_pet(g, m->mood, t);
        if (m->settings.show_chat && m->chat_line[0]) draw_chat(g, m->chat_line, bg);
    }
    float prog = sel && !pack ? assets_ui_pack_progress(sel->asset_hash) : -1;
    if (prog >= 0) draw_progress(g, prog);
    net_status_t net;
    net_get_status(&net);
    gfx_circle(g, UI_CX + 117, UI_CY + 117, 5, ui_net_color(net.state));  // connection dot on the ring, 4:30
}

const page_t page_pet = {.name = "pet", .enter = enter, .update = update, .draw = draw};
