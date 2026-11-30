#include "proto.h"

#include <limits.h>
#include <stdbool.h>
#include <string.h>
#include "asset_fmt.h"
#include "assets.h"
#include "cJSON.h"
#include "pet_model.h"

static void get_str(const cJSON *o, const char *key, char *dst, size_t n)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v)) strlcpy(dst, v->valuestring, n);
}

#define MAX_DEPTH 16  // cJSON parses recursively; deeper input could overflow the WebSocket task stack

// valueint is cJSON's saturated int conversion (no UB for huge or NaN values); then clamp.
static void get_int(const cJSON *o, const char *key, int *dst, int lo, int hi)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v)) return;
    int x = v->valueint;
    *dst = x < lo ? lo : x > hi ? hi : x;
}

// Nesting depth of [ and {, ignoring brackets inside strings.
static bool too_deep(const char *s, size_t len)
{
    int depth = 0;
    bool in_str = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_str) {
            if (c == '\\') i++;
            else if (c == '"') in_str = false;
        } else if (c == '"') {
            in_str = true;
        } else if (c == '[' || c == '{') {
            if (++depth > MAX_DEPTH) return true;
        } else if (c == ']' || c == '}') {
            depth--;
        }
    }
    return false;
}

// assetHash / thumbHash: 16 lowercase hex, else left empty.
static void get_hash(const cJSON *o, const char *key, char dst[PET_HASH_LEN])
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v) && asset_hash_valid(v->valuestring)) strlcpy(dst, v->valuestring, PET_HASH_LEN);
}

static void get_bool(const cJSON *o, const char *key, bool *dst)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsBool(v)) *dst = cJSON_IsTrue(v);
}

static void apply_state(pet_model_t *m, const cJSON *o)
{
    get_str(o, "petId", m->pet_id, sizeof(m->pet_id));
    const cJSON *mood = cJSON_GetObjectItemCaseSensitive(o, "mood");
    if (cJSON_IsString(mood)) {
        for (int i = 0; i < MOOD_COUNT; i++)
            if (!strcmp(mood->valuestring, pet_mood_name(i))) m->mood = i;  // unknown mood: keep the old one
    }
    get_str(o, "chatLine", m->chat_line, sizeof(m->chat_line));
    get_int(o, "activeCount", &m->active_count, 0, 999);
    const cJSON *agents = cJSON_GetObjectItemCaseSensitive(o, "agents");
    if (cJSON_IsArray(agents)) {
        int n = 0;
        const cJSON *a;
        cJSON_ArrayForEach(a, agents)
        {
            if (n == PET_MAX_AGENTS) break;
            pet_agent_t *dst = &m->agents[n++];
            memset(dst, 0, sizeof(*dst));
            get_str(a, "kind", dst->kind, sizeof(dst->kind));
            get_str(a, "project", dst->project, sizeof(dst->project));
            char st[16] = "";
            get_str(a, "state", st, sizeof(st));
            dst->state = !strcmp(st, "working") ? AGENT_WORKING : !strcmp(st, "waiting") ? AGENT_WAITING : AGENT_IDLE;
        }
        m->agent_count = n;
    }
}

static void apply_care(pet_model_t *m, const cJSON *o)
{
    get_int(o, "level", &m->care.level, 0, 9999);
    get_int(o, "xp", &m->care.xp, 0, INT_MAX);
    get_int(o, "xpNext", &m->care.xp_next, 0, INT_MAX);
    get_str(o, "stage", m->care.stage, sizeof(m->care.stage));
    get_int(o, "hunger", &m->care.hunger, 0, 100);
    get_int(o, "streak", &m->care.streak, 0, 99999);
    get_int(o, "tokensToday", &m->care.tokens_today, 0, INT_MAX);
    const cJSON *days = cJSON_GetObjectItemCaseSensitive(o, "days");
    if (cJSON_IsArray(days)) {
        // Oldest first, today last: a shorter array fills the newest slots.
        int n = cJSON_GetArraySize(days);
        int skip = n > PET_DAYS ? n - PET_DAYS : 0, start = n < PET_DAYS ? PET_DAYS - n : 0, i = 0;
        memset(m->care.days, 0, sizeof(m->care.days));
        const cJSON *d;
        cJSON_ArrayForEach(d, days)
        {
            if (i >= skip && cJSON_IsNumber(d)) m->care.days[start + i - skip] = d->valueint > 0 ? d->valueint : 0;
            i++;
        }
    }
}

static void apply_pets(pet_model_t *m, const cJSON *o)
{
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(o, "items");
    if (cJSON_IsArray(items)) {
        int n = 0;
        const cJSON *it;
        cJSON_ArrayForEach(it, items)
        {
            if (n == PET_MAX_PETS) break;
            pet_entry_t *p = &m->pets[n];
            memset(p, 0, sizeof(*p));
            const cJSON *id = cJSON_GetObjectItemCaseSensitive(it, "id");
            if (!cJSON_IsString(id) || strlen(id->valuestring) > PET_ID_LEN - 1) continue;  // ids are <= 23 bytes
            strlcpy(p->id, id->valuestring, sizeof(p->id));
            get_str(it, "name", p->name, sizeof(p->name));
            if (!p->name[0]) strlcpy(p->name, p->id, sizeof(p->name));
            get_hash(it, "assetHash", p->asset_hash);
            get_hash(it, "thumbHash", p->thumb_hash);
            if (p->id[0]) n++;
        }
        m->pet_count = n;
    }
    get_str(o, "selectedId", m->selected_id, sizeof(m->selected_id));
}

static void apply_settings(pet_model_t *m, const cJSON *o)
{
    get_bool(o, "animationsEnabled", &m->settings.animations_enabled);
    get_int(o, "animationFPS", &m->settings.animation_fps, 1, 30);
    get_bool(o, "showChat", &m->settings.show_chat);
    get_bool(o, "soundMuted", &m->settings.sound_muted);
}

static const struct {
    const char *type;
    void (*apply)(pet_model_t *m, const cJSON *o);
} HANDLERS[] = {
    {"state", apply_state},
    {"care", apply_care},
    {"pets", apply_pets},
    {"settings", apply_settings},
};

const char *proto_apply(const char *text, size_t len)
{
    if (too_deep(text, len)) return "?";
    cJSON *o = cJSON_ParseWithLength(text, len);
    if (!o) return "?";
    const cJSON *t = cJSON_GetObjectItemCaseSensitive(o, "type");
    const char *type = "?";
    for (size_t i = 0; cJSON_IsString(t) && i < sizeof(HANDLERS) / sizeof(HANDLERS[0]); i++) {
        if (strcmp(t->valuestring, HANDLERS[i].type)) continue;
        type = HANDLERS[i].type;
        HANDLERS[i].apply(pet_model_lock(), o);
        pet_model_unlock();
        if (HANDLERS[i].apply == apply_pets) assets_on_pets();  // new hashes: request what is missing
        break;
    }
    cJSON_Delete(o);
    return type;
}
