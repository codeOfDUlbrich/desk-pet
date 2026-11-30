#include "pet_model.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static pet_model_t s_live, s_frame;
static SemaphoreHandle_t s_lock;

static const char *const MOOD_NAMES[MOOD_COUNT] = {
    "idle", "working", "waiting", "done", "celebrate", "sleepy", "levelup",
};

const char *pet_mood_name(pet_mood_t m)
{
    return m < MOOD_COUNT ? MOOD_NAMES[m] : "?";
}

static void add_pet(pet_model_t *m, const char *id, const char *name)
{
    pet_entry_t *p = &m->pets[m->pet_count++];
    strlcpy(p->id, id, sizeof(p->id));
    strlcpy(p->name, name, sizeof(p->name));
}

static void add_agent(pet_model_t *m, const char *kind, agent_state_t st, const char *project)
{
    pet_agent_t *a = &m->agents[m->agent_count++];
    strlcpy(a->kind, kind, sizeof(a->kind));
    a->state = st;
    strlcpy(a->project, project, sizeof(a->project));
}

// Demo content until the host sends real state.
static void load_demo(pet_model_t *m)
{
    memset(m, 0, sizeof(*m));
    strlcpy(m->pet_id, "blob", sizeof(m->pet_id));
    m->mood = MOOD_IDLE;
    strlcpy(m->chat_line, "Refactoring the parser, almost there!", sizeof(m->chat_line));
    add_agent(m, "claude", AGENT_WORKING, "desk-pet");
    add_agent(m, "claude", AGENT_WAITING, "agentpet");
    add_agent(m, "codex", AGENT_IDLE, "website");
    m->active_count = m->agent_count;

    m->care.level = 7;
    m->care.xp = 640;
    m->care.xp_next = 1000;
    strlcpy(m->care.stage, "Teen", sizeof(m->care.stage));
    m->care.hunger = 35;
    m->care.streak = 12;
    m->care.tokens_today = 184250;
    static const int days[PET_DAYS] = {42, 88, 0, 120, 160, 95, 30, 0, 75, 210, 140, 180, 60, 184};
    for (int i = 0; i < PET_DAYS; i++) m->care.days[i] = days[i] * 1000;

    add_pet(m, "blob", "Blob");
    add_pet(m, "fox", "Fox");
    add_pet(m, "cat", "Cat");
    add_pet(m, "owl", "Owl");
    add_pet(m, "frog", "Frog");
    add_pet(m, "dragon", "Dragon");
    strlcpy(m->selected_id, "blob", sizeof(m->selected_id));

    m->settings.animations_enabled = true;
    m->settings.animation_fps = 12;
    m->settings.show_chat = true;
    m->settings.sound_muted = false;
}

void pet_model_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    load_demo(&s_live);
    s_live.version = 1;
    s_frame = s_live;
}

pet_model_t *pet_model_lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    return &s_live;
}

void pet_model_unlock(void)
{
    s_live.version++;
    xSemaphoreGive(s_lock);
}

void pet_model_release(void)
{
    xSemaphoreGive(s_lock);
}

const pet_entry_t *pet_model_selected(const pet_model_t *m)
{
    for (int i = 0; i < m->pet_count; i++)
        if (!strcmp(m->pets[i].id, m->selected_id)) return &m->pets[i];
    return NULL;
}

void pet_model_sync(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_live.version != s_frame.version) s_frame = s_live;
    xSemaphoreGive(s_lock);
}

const pet_model_t *pet_model_frame(void)
{
    return &s_frame;
}
