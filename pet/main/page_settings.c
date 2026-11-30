// Settings / All pets page: a list of pets (tap = select), then the settings (tap toggles; the
// animation FPS has on-screen - / + buttons), then the network status. The whole list scrolls by drag.
// Choices apply locally at once and go to the host when connected; the host's next state wins.
#include <stdio.h>
#include <string.h>
#include "assets.h"
#include "knob_hw.h"
#include "page.h"
#include "pet_model.h"
#include "scroll.h"

#define ROW_X 70
#define ROW_W (GFX_W - 2 * ROW_X)
#define ROW_H 52
#define PET_ROW_H 72  // a 64x64 thumbnail plus margin
#define HEAD_H 30
#define SECTION_GAP 14
#define FPS_H 84
#define NET_H 104
#define FPS_MIN 1
#define FPS_MAX 30
#define TOP (UI_CONTENT_TOP + 16)  // screen y of content y 0 when not scrolled

enum { SET_ANIM, SET_CHAT, SET_SOUND, NTOGGLES };
static const char *const TOGGLE_LABEL[NTOGGLES] = {"Animations", "Show chat", "Sound"};

static scroll_t s_scroll;
static int s_flash = -1;  // pet row just selected, highlighted briefly
static float s_flash_t;

// Content-space layout, derived from the number of pets.
static int settings_y(int npets)
{
    return HEAD_H + npets * PET_ROW_H + SECTION_GAP;
}
static int toggle_y(int npets, int i)
{
    return settings_y(npets) + HEAD_H + i * ROW_H;
}
static int fps_y(int npets)
{
    return toggle_y(npets, NTOGGLES);
}
static int net_y(int npets)
{
    return fps_y(npets) + FPS_H + SECTION_GAP;
}
static int content_height(int npets)
{
    return net_y(npets) + HEAD_H + NET_H;
}

static bool toggle_value(const pet_model_t *m, int i)
{
    switch (i) {
    case SET_ANIM: return m->settings.animations_enabled;
    case SET_CHAT: return m->settings.show_chat;
    default: return !m->settings.sound_muted;
    }
}

static void enter(void)
{
    s_scroll = (scroll_t){0};
    s_flash = -1;
}

static void select_pet(int i)
{
    char id[PET_ID_LEN];
    pet_model_t *w = pet_model_lock();
    if (i >= w->pet_count) {  // the host replaced the list since this frame's snapshot
        pet_model_unlock();
        return;
    }
    strlcpy(id, w->pets[i].id, sizeof(id));
    strlcpy(w->selected_id, id, sizeof(w->selected_id));
    strlcpy(w->pet_id, id, sizeof(w->pet_id));  // local echo until the host confirms
    pet_model_unlock();
    printf("select_pet %s\n", id);
    net_send_select_pet(id);
    s_flash = i;
    s_flash_t = 0.3f;
    knob_haptic(HAPTIC_CLICK);
}

static void flip_toggle(int i)
{
    pet_model_t *w = pet_model_lock();
    bool v;
    switch (i) {
    case SET_ANIM: v = w->settings.animations_enabled = !w->settings.animations_enabled; break;
    case SET_CHAT: v = w->settings.show_chat = !w->settings.show_chat; break;
    default: w->settings.sound_muted = !w->settings.sound_muted; v = w->settings.sound_muted; break;
    }
    pet_model_unlock();
    static const char *const KEYS[NTOGGLES] = {"animationsEnabled", "showChat", "soundMuted"};
    printf("set_setting %s %s\n", KEYS[i], v ? "true" : "false");
    net_send_setting_bool(KEYS[i], v);
    knob_haptic(HAPTIC_CLICK);
}

static void step_fps(int d)
{
    pet_model_t *w = pet_model_lock();
    int v = w->settings.animation_fps + d;
    bool at_end = v < FPS_MIN || v > FPS_MAX;
    if (!at_end) w->settings.animation_fps = v;
    pet_model_unlock();
    if (!at_end) {
        printf("set_setting animationFPS %d\n", v);
        net_send_setting_int("animationFPS", v);
    }
    knob_haptic(at_end ? HAPTIC_STRONG_BUZZ : HAPTIC_TICK);
}

static void tap(const pet_model_t *m, int x, int y)
{
    if (!ui_in_circle(x, y, UI_INSET) || y < UI_CONTENT_TOP || y >= UI_CONTENT_BOTTOM) return;
    int cy = y - TOP + (int)s_scroll.pos;  // content y
    int n = m->pet_count;
    if (cy >= HEAD_H && cy < HEAD_H + n * PET_ROW_H) {
        select_pet((cy - HEAD_H) / PET_ROW_H);
    } else if (cy >= toggle_y(n, 0) && cy < fps_y(n)) {
        flip_toggle((cy - toggle_y(n, 0)) / ROW_H);
    } else if (cy >= fps_y(n) + 30 && cy < fps_y(n) + FPS_H) {  // the button row
        if (x < UI_CX - 30) step_fps(-1);
        else if (x > UI_CX + 30) step_fps(+1);
    }
}

static void update(float dt, const input_t *in)
{
    const pet_model_t *m = pet_model_frame();
    s_scroll.max = content_height(m->pet_count) - (UI_CONTENT_BOTTOM - TOP) + 8;
    scroll_update(&s_scroll, in, dt, ROW_H);
    if (s_flash_t > 0) s_flash_t -= dt;
    if (in->tap) tap(m, in->x, in->y);
}

// The host's 64x64 thumbnail once it is cached; until then a coloured circle with the pet's initial.
static void thumb(gfx_t *g, int cx, int cy, const pet_entry_t *p)
{
    const uint8_t *rle;
    size_t len;
    if (assets_ui_thumb(p->thumb_hash, &rle, &len)) {
        gfx_blit_rle565(g, rle, len, APT_W, APT_H, cx - APT_W / 2, cy - APT_H / 2);
        return;
    }
    static const uint16_t COLORS[] = {GFX_RGB(120, 216, 200), GFX_RGB(248, 160, 96), GFX_RGB(176, 144, 248),
                                      GFX_RGB(248, 120, 160), GFX_RGB(144, 216, 96), GFX_RGB(96, 176, 248)};
    unsigned h = 0;
    for (const char *s = p->id; *s; s++) h = h * 31 + (unsigned char)*s;
    gfx_circle(g, cx, cy, 24, COLORS[h % (sizeof(COLORS) / sizeof(COLORS[0]))]);
    char initial[2] = {p->name[0] ? p->name[0] : '?', 0};
    gfx_text_center(g, initial, cx, cy - GFX_FONT_H / 2, 1, C_BG);
}

static void draw(gfx_t *g)
{
    const pet_model_t *m = pet_model_frame();
    int n = m->pet_count;
    gfx_clear(g, C_BG);
    int ox = g->ox;
    gfx_set_clip(g, ox, UI_CONTENT_TOP, ox + GFX_W, UI_CONTENT_BOTTOM);
    int y0 = TOP - (int)s_scroll.pos;

    gfx_text_center(g, "PETS", UI_CX, y0 + 6, 1, C_DIM);
    for (int i = 0; i < n; i++) {
        int y = y0 + HEAD_H + i * PET_ROW_H;
        if (y > UI_CONTENT_BOTTOM || y + PET_ROW_H < UI_CONTENT_TOP) continue;
        bool sel = !strcmp(m->pets[i].id, m->selected_id);
        uint16_t bg = (i == s_flash && s_flash_t > 0) ? C_ACCENT : sel ? C_CARD_HI : C_CARD;
        gfx_round_rect(g, ROW_X, y + 3, ROW_W, PET_ROW_H - 6, 14, bg);
        thumb(g, ROW_X + 38, y + PET_ROW_H / 2, &m->pets[i]);
        gfx_text(g, m->pets[i].name, ROW_X + 76, y + PET_ROW_H / 2 - GFX_FONT_H / 2, 1, C_TEXT);
        if (sel) gfx_circle(g, ROW_X + ROW_W - 20, y + PET_ROW_H / 2, 5, C_ACCENT);
    }

    gfx_text_center(g, "SETTINGS", UI_CX, y0 + settings_y(n) + 6, 1, C_DIM);
    for (int i = 0; i < NTOGGLES; i++) {
        int y = y0 + toggle_y(n, i);
        bool on = toggle_value(m, i);
        gfx_round_rect(g, ROW_X, y + 3, ROW_W, ROW_H - 6, 14, C_CARD);
        gfx_text(g, TOGGLE_LABEL[i], ROW_X + 16, y + ROW_H / 2 - GFX_FONT_H / 2, 1, C_TEXT);
        int sx = ROW_X + ROW_W - 56, sy = y + ROW_H / 2 - 11;  // switch
        gfx_round_rect(g, sx, sy, 42, 22, 11, on ? C_GOOD : C_TRACK);
        gfx_circle(g, on ? sx + 31 : sx + 11, sy + 11, 8, C_TEXT);
    }

    int y = y0 + fps_y(n);
    char b[8];
    gfx_round_rect(g, ROW_X, y + 3, ROW_W, FPS_H - 6, 14, C_CARD);
    gfx_text_center(g, "Animation FPS", UI_CX, y + 10, 1, C_TEXT);
    int by = y + 30 + (FPS_H - 30) / 2 - 3;
    gfx_circle(g, UI_CX - 62, by, 18, C_CARD_HI);
    gfx_rect(g, UI_CX - 70, by - 2, 16, 4, C_TEXT);  // -
    gfx_circle(g, UI_CX + 62, by, 18, C_CARD_HI);
    gfx_rect(g, UI_CX + 54, by - 2, 16, 4, C_TEXT);  // +
    gfx_rect(g, UI_CX + 60, by - 8, 4, 16, C_TEXT);
    snprintf(b, sizeof(b), "%d", m->settings.animation_fps);
    gfx_text_center(g, b, UI_CX, by - GFX_FONT_H, 2, C_TEXT);

    // Network status (read-only; WiFi and host are set over USB: make wifi / make host).
    net_status_t net;
    net_get_status(&net);
    y = y0 + net_y(n);
    gfx_text_center(g, "NETWORK", UI_CX, y + 6, 1, C_DIM);
    y += HEAD_H;
    gfx_round_rect(g, ROW_X, y + 3, ROW_W, NET_H - 6, 14, C_CARD);
    static const char *const STATE[] = {"No WiFi", "No host", "Connected"};
    gfx_circle(g, ROW_X + 22, y + 22, 6, ui_net_color(net.state));
    gfx_text(g, STATE[net.state], ROW_X + 36, y + 14, 1, C_TEXT);
    char line[40];
    if (!net.ssid[0]) {
        gfx_text(g, "Set over USB:", ROW_X + 16, y + 38, 1, C_DIM);
        gfx_text(g, "make wifi SSID=..", ROW_X + 16, y + 58, 1, C_DIM);
        return;
    }
    snprintf(line, sizeof(line), "%.20s", net.ssid);
    gfx_text(g, line, ROW_X + 16, y + 38, 1, C_DIM);
    snprintf(line, sizeof(line), "IP %.20s", net.ip[0] ? net.ip : "-");
    gfx_text(g, line, ROW_X + 16, y + 58, 1, C_DIM);
    snprintf(line, sizeof(line), "%.24s", net.host[0] ? net.host : "no host found");
    gfx_text(g, line, ROW_X + 16, y + 78, 1, C_DIM);
}

const page_t page_settings = {.name = "settings", .enter = enter, .update = update, .draw = draw};
