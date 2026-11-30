// Everything the pages show, in one struct shaped like protocol v1 (docs/PLAN.md): state, care,
// pets and settings. P0 fills it with demo data; the WebSocket layer will write it later.
//
// Threading: writers (any task) edit the live copy between pet_model_lock() and pet_model_unlock().
// The UI task calls pet_model_sync() once per frame and reads only pet_model_frame(), a private
// snapshot, so drawing never holds the lock.
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    MOOD_IDLE,
    MOOD_WORKING,
    MOOD_WAITING,
    MOOD_DONE,
    MOOD_CELEBRATE,
    MOOD_SLEEPY,
    MOOD_LEVELUP,
    MOOD_COUNT,
} pet_mood_t;

#define PET_MAX_AGENTS 8
#define PET_MAX_PETS 12
#define PET_DAYS 14
#define PET_ID_LEN 24
#define PET_NAME_LEN 24

typedef enum { AGENT_IDLE, AGENT_WORKING, AGENT_WAITING } agent_state_t;

typedef struct {
    char kind[16];     // e.g. "claude", "codex"
    agent_state_t state;
    char project[32];
} pet_agent_t;

#define PET_HASH_LEN 17  // 16 lowercase hex + NUL; "" if unknown

typedef struct {
    char id[PET_ID_LEN];
    char name[PET_NAME_LEN];
    char asset_hash[PET_HASH_LEN];  // pack (P2 asset spec)
    char thumb_hash[PET_HASH_LEN];  // thumbnail
} pet_entry_t;

typedef struct {
    // state
    char pet_id[PET_ID_LEN];
    pet_mood_t mood;
    char chat_line[96];
    int active_count;  // agents the host counts as active (may exceed the agents listed)
    int agent_count;
    pet_agent_t agents[PET_MAX_AGENTS];
    // care
    struct {
        int level, xp, xp_next;
        char stage[16];
        int hunger;  // 0-100
        int streak;  // days
        int tokens_today;
        int days[PET_DAYS];  // tokens per day, oldest first, today last
    } care;
    // pets
    int pet_count;
    pet_entry_t pets[PET_MAX_PETS];
    char selected_id[PET_ID_LEN];
    // settings
    struct {
        bool animations_enabled;
        int animation_fps;
        bool show_chat;
        bool sound_muted;
    } settings;
    uint32_t version;  // bumped by every pet_model_unlock()
} pet_model_t;

void pet_model_init(void);  // creates the lock and loads the demo data
pet_model_t *pet_model_lock(void);
void pet_model_unlock(void);
void pet_model_release(void);              // unlock after only reading (no new UI snapshot)
void pet_model_sync(void);                // UI task: refresh the frame snapshot if the model changed
const pet_model_t *pet_model_frame(void);  // UI task: this frame's snapshot

const char *pet_mood_name(pet_mood_t m);
const pet_entry_t *pet_model_selected(const pet_model_t *m);  // the entry of selected_id, NULL if not listed
