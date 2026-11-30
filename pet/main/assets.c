#include "assets.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "asset_req.h"
#include "asset_store.h"
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "pet_model.h"
#include "storage.h"

#define ASSET_DIR STORAGE_PATH "/a"
#define STALL_MS 15000  // a transfer without a chunk, or requests without any answer, for this long
#define POLL_MS 500
#define SLOTS 8             // frames queued between the WebSocket task and the storage task (PSRAM)
#define SLOT_WAIT_MS 2000   // a full queue holds the WebSocket task (and so TCP) up to this long
#define SLOT_ABORT 0xFF     // queue item: the link dropped, abort the running transfer
#define PSRAM_SPARE (256 * 1024)  // a blob is only received into PSRAM with this much left in the largest block
#define WRITES (REQ_THUMBS + 2)  // finished blobs waiting for flash: a pack, the thumbnails in flight, + 1
#define WRITE_PIECE ASSET_FRAME_MAX
#define LOAD_RETRY_MIN_MS 5000
#define LOAD_RETRY_MAX_MS 60000

static const char *TAG = "assets";

// A pack in PSRAM. Shared by the UI and the flash writer: freed when the last reference goes.
typedef struct {
    char hash[PET_HASH_LEN];
    apk_t apk;
    uint8_t *blob;
    int refs;
} pack_t;

typedef struct {
    int n;
    struct {
        char hash[PET_HASH_LEN];
        uint8_t *blob;
        const uint8_t *rle;
        size_t rle_len;
    } e[PET_MAX_PETS];
} thumbs_t;

// What the network side and the loader need of the model, copied under its lock.
typedef struct {
    char pack[PET_HASH_LEN], pack_id[PET_ID_LEN];  // selected pet
    int n;
    store_pet_t pets[PET_MAX_PETS];  // every listed pet; hash "" = not converted yet
} wants_t;

// Requests, backoffs and what is on its way. Short sections, never across I/O.
static SemaphoreHandle_t s_req_lock;
static asset_req_t s_req;
static char s_active[PET_HASH_LEN];                  // blob being received, "" if none
static char s_unwritten[WRITES][PET_HASH_LEN];       // received, not on flash yet: do not ask again
static char s_published[PET_HASH_LEN];               // pack handed to the UI ("" after a release)
static uint32_t s_last_req_ms, s_last_poll_ms, s_seen_gen;

// The store (asset_store.c): the storage task, and the loader for pin / touch / prune / delete.
static SemaphoreHandle_t s_store_lock;

// WebSocket task -> storage task: frames copied into PSRAM slots.
static uint8_t (*s_slot)[ASSET_FRAME_MAX];
static uint16_t s_slot_len[SLOTS];
static QueueHandle_t s_free_q, s_work_q;  // slot indices

static volatile uint32_t s_last_rx_ms;  // last chunk received
static volatile uint32_t s_pets_gen;    // bumped by every `pets` message
static TaskHandle_t s_loader;

// Pack progress for the UI, under a spinlock (a few word copies, never across I/O).
static portMUX_TYPE s_prog_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    bool active;
    char hash[PET_HASH_LEN];
    uint32_t received, total;
} s_prog;

// -> UI hand-off. A new pack is swapped into s_pack_pending (dropping one the UI never took); the UI
// swaps it out and drops what it showed before. s_release (set only by the pack loader) asks the UI to
// drop its pack early when PSRAM is too short for two.
static pack_t *s_pack_pending;
static thumbs_t *s_thumbs_pending;
static bool s_release;
static pack_t *s_pack_ui;  // UI task only
static thumbs_t *s_thumbs_ui;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void pack_unref(pack_t *p)
{
    if (!p || __atomic_sub_fetch(&p->refs, 1, __ATOMIC_ACQ_REL) > 0) return;
    heap_caps_free(p->blob);
    free(p);
}

static void free_thumbs(thumbs_t *t)
{
    if (!t) return;
    for (int i = 0; i < t->n; i++) heap_caps_free(t->e[i].blob);
    free(t);
}

static void set_progress(bool active, const char *hash, uint32_t received, uint32_t total)
{
    taskENTER_CRITICAL(&s_prog_mux);
    s_prog.active = active;
    if (hash) strlcpy(s_prog.hash, hash, sizeof(s_prog.hash));
    s_prog.received = received;
    s_prog.total = total;
    taskEXIT_CRITICAL(&s_prog_mux);
}

static void read_wants(wants_t *w)
{
    memset(w, 0, sizeof(*w));
    const pet_model_t *m = pet_model_lock();
    const pet_entry_t *sel = pet_model_selected(m);
    if (sel && sel->asset_hash[0]) {
        strlcpy(w->pack, sel->asset_hash, sizeof(w->pack));
        strlcpy(w->pack_id, sel->id, sizeof(w->pack_id));
    }
    for (int i = 0; i < m->pet_count; i++) {
        strlcpy(w->pets[w->n].id, m->pets[i].id, STORE_ID_LEN);
        strlcpy(w->pets[w->n].hash, m->pets[i].thumb_hash, PET_HASH_LEN);
        w->n++;
    }
    pet_model_release();
}

static size_t free_bytes(void)
{
    size_t total = 0, used = 0;
    if (esp_littlefs_info("storage", &total, &used) != ESP_OK || used > total) return 0;
    return total - used;
}

static void *psram_alloc(size_t n)
{
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < n + PSRAM_SPARE) return NULL;
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static void psram_free(void *p)
{
    heap_caps_free(p);
}

static void publish_pack(pack_t *p)  // the caller's reference goes to the UI
{
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    strlcpy(s_published, p->hash, sizeof(s_published));
    xSemaphoreGive(s_req_lock);
    pack_unref(__atomic_exchange_n(&s_pack_pending, p, __ATOMIC_ACQ_REL));
}

// ---- WebSocket task: no flash access ----

void assets_on_binary(const uint8_t *frame, size_t len)
{
    asset_chunk_t c;
    if (!asset_chunk_parse(frame, len, &c)) {
        ESP_LOGW(TAG, "binary frame of %u bytes with a bad asset header dropped", (unsigned)len);
        return;
    }
    if (c.offset == 0) {  // a transfer starts only for what we asked for
        xSemaphoreTake(s_req_lock, portMAX_DELAY);
        bool asked = req_is_requested(&s_req, c.kind, c.hash);
        xSemaphoreGive(s_req_lock);
        if (!asked) {
            ESP_LOGW(TAG, "%s %s was not requested: dropped", c.kind == ASSET_PACK ? "pack" : "thumb", c.hash);
            return;
        }
    }
    uint8_t slot;
    if (xQueueReceive(s_free_q, &slot, pdMS_TO_TICKS(SLOT_WAIT_MS)) != pdTRUE) {
        ESP_LOGW(TAG, "storage queue full for %d ms: chunk of %s dropped", SLOT_WAIT_MS, c.hash);
        return;  // the transfer is out of step now; it is dropped and asked for again
    }
    memcpy(s_slot[slot], frame, len);
    s_slot_len[slot] = (uint16_t)len;
    xQueueSend(s_work_q, &slot, portMAX_DELAY);
}

void assets_on_pets(void)
{
    s_pets_gen++;
    if (s_loader) xTaskNotifyGive(s_loader);
}

void assets_on_disconnect(void)
{
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    req_forget(&s_req);
    xSemaphoreGive(s_req_lock);
    uint8_t abort = SLOT_ABORT;  // behind any queued chunks of the old link
    xQueueSend(s_work_q, &abort, portMAX_DELAY);
}

// ---- storage task: receives blobs into PSRAM, then writes them to flash in the background ----
//
// A blob is received completely into PSRAM (as fast as the network allows), verified, and a pack is
// handed to the UI at once. Writing it to LittleFS (~150 KB/s: every 4 KB block is erased first)
// happens afterwards, one 8 KiB piece whenever no chunk is waiting.

static asset_blob_rx_t s_rx;
static struct {
    int64_t t0_us;
    int next_pct;
} s_rate;

static struct {
    asset_kind_t kind;
    char hash[PET_HASH_LEN];
    const uint8_t *data;
    uint32_t len, off;
    pack_t *pack;    // reference held while writing (packs)
    uint8_t *owned;  // buffer freed after writing (thumbnails)
    int64_t t0_us;
} s_writes[WRITES];
static int s_nwrites;

static void log_rate(const asset_chunk_t *c)
{
    int pct = (int)((uint64_t)(c->offset + c->payload_len) * 100 / c->total);
    if (pct < s_rate.next_pct || c->total <= ASSET_FRAME_MAX) return;
    int64_t us = esp_timer_get_time() - s_rate.t0_us;
    uint32_t got = c->offset + (uint32_t)c->payload_len;
    ESP_LOGI(TAG, "%s %s %3d%% %u/%u KB, %u KB/s", c->kind == ASSET_PACK ? "pack" : "thumb", c->hash, pct,
             (unsigned)(got / 1024), (unsigned)(c->total / 1024),
             (unsigned)(us > 0 ? (uint64_t)got * 1000000 / 1024 / us : 0));
    s_rate.next_pct = pct / 10 * 10 + 10;
}

static void unwritten_set(const char *hash, bool on)
{
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    for (int i = 0; i < WRITES; i++) {
        if (on && !s_unwritten[i][0]) {
            strlcpy(s_unwritten[i], hash, PET_HASH_LEN);
            break;
        }
        if (!on && !strcmp(s_unwritten[i], hash)) {
            s_unwritten[i][0] = 0;
            break;
        }
    }
    xSemaphoreGive(s_req_lock);
}

static bool is_unwritten(const char *hash)  // under s_req_lock
{
    for (int i = 0; i < WRITES; i++)
        if (hash[0] && !strcmp(s_unwritten[i], hash)) return true;
    return false;
}

static void transfer_dropped(asset_kind_t kind, const char *hash, uint32_t received, uint32_t total, const char *why)
{
    ESP_LOGW(TAG, "%s %s dropped at %u/%u bytes: %s", kind == ASSET_PACK ? "pack" : "thumb", hash,
             (unsigned)received, (unsigned)total, why);
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    req_remove(&s_req, hash);  // asked for again on the next poll
    s_active[0] = 0;
    xSemaphoreGive(s_req_lock);
    if (kind == ASSET_PACK) set_progress(false, NULL, 0, 0);
}

static void failed(asset_kind_t kind, const char *hash, const char *why)
{
    ESP_LOGW(TAG, "%s %s failed (%s): retried after a backoff", kind == ASSET_PACK ? "pack" : "thumb", hash, why);
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    req_failed(&s_req, hash, now_ms());
    s_active[0] = 0;
    xSemaphoreGive(s_req_lock);
    if (kind == ASSET_PACK) set_progress(false, NULL, 0, 0);
}

// A complete, hash-checked blob: validate, hand a pack to the UI, queue the flash write.
static void received(asset_kind_t kind, const char *hash, uint8_t *buf, uint32_t len)
{
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    req_succeeded(&s_req, hash);
    s_active[0] = 0;
    xSemaphoreGive(s_req_lock);
    if (kind == ASSET_PACK) set_progress(false, NULL, 0, 0);
    if (s_nwrites == WRITES) {  // more finished than requests allow: never silently, or it is asked again at once
        heap_caps_free(buf);
        failed(kind, hash, "flash write queue full");
        return;
    }
    const uint8_t *rle;
    size_t rle_len;
    pack_t *p = NULL;
    int64_t t0 = esp_timer_get_time();
    if (kind == ASSET_PACK) {
        p = calloc(1, sizeof(*p));
        if (!p || !apk_parse(&p->apk, buf, len, true)) {
            free(p);
            heap_caps_free(buf);
            failed(kind, hash, "invalid pack");
            return;
        }
        p->blob = buf;
        strlcpy(p->hash, hash, sizeof(p->hash));
        p->refs = 1;  // the writer's
        wants_t w;
        read_wants(&w);
        if (!strcmp(w.pack, hash)) {  // still the selected pet: show it now
            p->refs = 2;
            publish_pack(p);
            ESP_LOGI(TAG, "pack %s shown: %d frames, validated in %d ms (written to flash in the background)", hash,
                     p->apk.nframes, (int)((esp_timer_get_time() - t0) / 1000));
        }
    } else if (!apt_parse(buf, len, &rle, &rle_len)) {
        heap_caps_free(buf);
        failed(kind, hash, "invalid thumbnail");
        return;
    }
    unwritten_set(hash, true);
    s_writes[s_nwrites++] = (typeof(s_writes[0])){.kind = kind, .data = buf, .len = len, .pack = p,
                                                  .owned = p ? NULL : buf, .t0_us = esp_timer_get_time()};
    strlcpy(s_writes[s_nwrites - 1].hash, hash, PET_HASH_LEN);
}

static void handle_frame(const uint8_t *frame, size_t len)
{
    asset_chunk_t c;
    if (!asset_chunk_parse(frame, len, &c)) return;
    asset_blob_rx_t before = s_rx;
    uint32_t now = now_ms();
    if (c.offset == 0) s_rate = (typeof(s_rate)){.t0_us = esp_timer_get_time(), .next_pct = 10};
    blob_res_t r = blob_rx_chunk(&s_rx, &c, now, psram_alloc, psram_free);
    bool other = before.active && (before.kind != c.kind || strcmp(before.hash, c.hash));
    if (before.active && ((c.offset == 0 && other) || r == BLOB_REJECT))
        transfer_dropped(before.kind, before.hash, before.received, before.total,
                         c.offset == 0 ? "another transfer started" : "chunk out of step");
    switch (r) {
    case BLOB_MORE:
        s_last_rx_ms = now;
        log_rate(&c);
        xSemaphoreTake(s_req_lock, portMAX_DELAY);
        strlcpy(s_active, c.hash, sizeof(s_active));
        xSemaphoreGive(s_req_lock);
        if (c.kind == ASSET_PACK) set_progress(true, c.hash, s_rx.received, s_rx.total);
        break;
    case BLOB_DONE:
        s_last_rx_ms = now;
        log_rate(&c);
        ESP_LOGI(TAG, "%s %s received: %u bytes in %d ms", c.kind == ASSET_PACK ? "pack" : "thumb", c.hash,
                 (unsigned)c.total, (int)((esp_timer_get_time() - s_rate.t0_us) / 1000));
        received(c.kind, c.hash, s_rx.buf, s_rx.total);
        memset(&s_rx, 0, sizeof(s_rx));
        break;
    case BLOB_FAIL:
        failed(c.kind, c.hash, c.offset == 0 ? "no PSRAM for it" : "magic or hash mismatch");
        break;
    case BLOB_REJECT:
        break;
    }
}

// Write the next piece of the oldest finished blob to flash.
static void write_step(void)
{
    typeof(s_writes[0]) *j = &s_writes[0];
    uint32_t n = j->len - j->off < WRITE_PIECE ? j->len - j->off : WRITE_PIECE;
    asset_chunk_t c = {.kind = j->kind, .total = j->len, .offset = j->off, .payload = j->data + j->off,
                       .payload_len = n};
    strlcpy(c.hash, j->hash, sizeof(c.hash));
    wants_t w;
    read_wants(&w);
    xSemaphoreTake(s_store_lock, portMAX_DELAY);
    xfer_res_t r = store_chunk(&c, now_ms(), w.pack);
    xSemaphoreGive(s_store_lock);
    if (r == XFER_MORE) {
        j->off += n;
        return;
    }
    if (r == XFER_DONE) {
        ESP_LOGI(TAG, "%s %s written to flash in %d ms", j->kind == ASSET_PACK ? "pack" : "thumb", j->hash,
                 (int)((esp_timer_get_time() - j->t0_us) / 1000));
        xTaskNotifyGive(s_loader);
    } else {
        failed(j->kind, j->hash, "no room or write error");
    }
    unwritten_set(j->hash, false);
    pack_unref(j->pack);
    heap_caps_free(j->owned);
    memmove(&s_writes[0], &s_writes[1], sizeof(s_writes[0]) * --s_nwrites);
}

static void storage_task(void *arg)
{
    (void)arg;
    for (;;) {
        uint8_t slot;
        // Flash writes only while nothing is being received: a write stalls this task ~70 ms per 8 KiB,
        // which would hold the WebSocket task (and TCP) back.
        bool can_write = s_nwrites && !s_rx.active;
        if (xQueueReceive(s_work_q, &slot, can_write ? 0 : pdMS_TO_TICKS(1000)) == pdTRUE) {
            if (slot == SLOT_ABORT) {
                if (s_rx.active)
                    transfer_dropped(s_rx.kind, s_rx.hash, s_rx.received, s_rx.total, "disconnected");
                blob_rx_abort(&s_rx, psram_free);
                continue;
            }
            handle_frame(s_slot[slot], s_slot_len[slot]);
            xQueueSend(s_free_q, &slot, portMAX_DELAY);
        } else if (can_write) {
            write_step();
        }
        if (s_rx.active && now_ms() - s_rx.last_ms > STALL_MS) {
            transfer_dropped(s_rx.kind, s_rx.hash, s_rx.received, s_rx.total, "stalled");
            blob_rx_abort(&s_rx, psram_free);
        }
    }
}

// ---- network task: requests ----

static bool request(bool (*send)(const char *, void *), void *ctx, const char *kind, const char *id, const char *hash)
{
    char buf[160];
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "type", "request_asset");
    cJSON_AddStringToObject(o, "kind", kind);
    cJSON_AddStringToObject(o, "id", id);
    cJSON_AddStringToObject(o, "hash", hash);
    bool ok = cJSON_PrintPreallocated(o, buf, sizeof(buf), false) && send(buf, ctx);
    cJSON_Delete(o);
    if (ok) ESP_LOGI(TAG, "request %s %s (%s)", kind, hash, id);
    return ok;
}

void assets_poll(bool (*send)(const char *json, void *ctx), void *ctx)
{
    uint32_t now = now_ms();
    if (now - s_last_poll_ms < POLL_MS) return;
    s_last_poll_ms = now;
    wants_t w;
    read_wants(&w);
    // Cached? (stat only: no store state, no lock)
    bool pack_cached = w.pack[0] && store_has(ASSET_PACK, w.pack);
    bool thumb_cached[PET_MAX_PETS];
    for (int i = 0; i < w.n; i++) thumb_cached[i] = !w.pets[i].hash[0] || store_has(ASSET_THUMB, w.pets[i].hash);

    // Decide under the lock, send after it.
    bool want_pack = false;
    int thumbs[REQ_THUMBS], nthumbs = 0;
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    uint32_t gen = s_pets_gen;
    if (gen != s_seen_gen) {  // a new pets list: ask again for whatever is still missing
        s_seen_gen = gen;
        req_forget(&s_req);
    } else if ((s_req.pack[0] || s_req.nthumbs) && !s_active[0] && now - s_last_rx_ms > STALL_MS &&
               now - s_last_req_ms > STALL_MS) {
        ESP_LOGW(TAG, "no asset data for %d s: asking again", STALL_MS / 1000);
        req_forget(&s_req);
    }
    if (w.pack[0] && !pack_cached && !is_unwritten(w.pack) && !req_is_requested(&s_req, ASSET_PACK, w.pack) &&
        strcmp(s_active, w.pack) && !req_backing_off(&s_req, w.pack, now)) {
        want_pack = req_add(&s_req, ASSET_PACK, w.pack);
    }
    for (int i = 0; i < w.n && nthumbs < REQ_THUMBS; i++) {
        const char *h = w.pets[i].hash;
        if (thumb_cached[i] || is_unwritten(h) || req_is_requested(&s_req, ASSET_THUMB, h) || !strcmp(s_active, h) ||
            req_backing_off(&s_req, h, now))
            continue;
        if (!req_add(&s_req, ASSET_THUMB, h)) break;  // 4 in flight
        thumbs[nthumbs++] = i;
    }
    if (want_pack || nthumbs) s_last_req_ms = now;
    xSemaphoreGive(s_req_lock);

    if (want_pack) {
        if (request(send, ctx, "pack", w.pack_id, w.pack)) {
            set_progress(true, w.pack, 0, 0);
        } else {
            xSemaphoreTake(s_req_lock, portMAX_DELAY);
            req_remove(&s_req, w.pack);  // retried on the next poll
            xSemaphoreGive(s_req_lock);
        }
    }
    for (int k = 0; k < nthumbs; k++) {
        const store_pet_t *p = &w.pets[thumbs[k]];
        if (request(send, ctx, "thumb", p->id, p->hash)) continue;
        xSemaphoreTake(s_req_lock, portMAX_DELAY);
        req_remove(&s_req, p->hash);
        xSemaphoreGive(s_req_lock);
    }
}

// ---- loader task: cached files into PSRAM ----

// Whole file into PSRAM; NULL if it is missing, larger than max or there is no room. Only the pack
// loader passes allow_release: then the UI may be asked to drop the shown pack to make room.
static uint8_t *read_file(asset_kind_t kind, const char *hash, size_t max, size_t *len, bool allow_release,
                          bool *released)
{
    char p[64];
    store_path(kind, hash, p, sizeof(p));
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    uint8_t *b = NULL;
    long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (n > 0 && (size_t)n <= max && fseek(f, 0, SEEK_SET) == 0) {
        if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < (size_t)n && allow_release &&
            __atomic_load_n(&s_pack_ui, __ATOMIC_ACQUIRE)) {
            // Not enough PSRAM next to the shown pack: let the UI drop it first.
            xSemaphoreTake(s_req_lock, portMAX_DELAY);
            s_published[0] = 0;
            xSemaphoreGive(s_req_lock);
            __atomic_store_n(&s_release, true, __ATOMIC_RELEASE);
            *released = true;
            for (int i = 0; i < 50 && __atomic_load_n(&s_release, __ATOMIC_ACQUIRE); i++) vTaskDelay(pdMS_TO_TICKS(20));
        }
        if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) >= (size_t)n)
            b = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (b && fread(b, 1, n, f) != (size_t)n) {
            heap_caps_free(b);
            b = NULL;
        }
    }
    fclose(f);
    *len = b ? (size_t)n : 0;
    return b;
}

static void drop_bad_file(asset_kind_t kind, const char *hash)
{
    xSemaphoreTake(s_store_lock, portMAX_DELAY);
    store_delete(kind, hash);
    xSemaphoreGive(s_store_lock);
    xSemaphoreTake(s_req_lock, portMAX_DELAY);
    req_failed(&s_req, hash, now_ms());  // asked for again after the backoff
    xSemaphoreGive(s_req_lock);
    ESP_LOGW(TAG, "%s %s is invalid: deleted", kind == ASSET_PACK ? "pack" : "thumb", hash);
}

// NULL on failure; *bad when the file itself is invalid (deleted).
static pack_t *load_pack(const char *hash, bool *bad)
{
    size_t len;
    bool released = false;
    *bad = false;
    uint8_t *b = read_file(ASSET_PACK, hash, ASSET_MAX_LEN, &len, true, &released);
    if (!b) {
        ESP_LOGW(TAG, "pack %s: cannot read it into PSRAM (largest free block %u bytes)", hash,
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return NULL;
    }
    pack_t *p = calloc(1, sizeof(*p));
    if (p && apk_parse(&p->apk, b, len, true)) {
        p->blob = b;
        p->refs = 1;
        strlcpy(p->hash, hash, sizeof(p->hash));
        return p;
    }
    free(p);
    heap_caps_free(b);
    drop_bad_file(ASSET_PACK, hash);
    *bad = true;
    return NULL;
}

static thumbs_t *load_thumbs(char (*hashes)[PET_HASH_LEN], int n)
{
    thumbs_t *t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    for (int i = 0; i < n; i++) {
        size_t len;
        bool released;
        uint8_t *b = read_file(ASSET_THUMB, hashes[i], ASSET_THUMB_MAX_LEN, &len, false, &released);
        if (!b) continue;
        if (!apt_parse(b, len, &t->e[t->n].rle, &t->e[t->n].rle_len)) {
            heap_caps_free(b);
            drop_bad_file(ASSET_THUMB, hashes[i]);
            continue;
        }
        t->e[t->n].blob = b;
        strlcpy(t->e[t->n].hash, hashes[i], PET_HASH_LEN);
        t->n++;
    }
    return t;
}

static void loader_task(void *arg)
{
    (void)arg;
    char failed_hash[PET_HASH_LEN] = "";
    uint32_t retry_at = 0, retry_ms = LOAD_RETRY_MIN_MS;
    char shown[PET_MAX_PETS][PET_HASH_LEN];  // thumbnails handed to the UI
    int nshown = 0;
    store_pet_t map[PET_MAX_PETS];  // thumbnail hash last known per pet (pruning)
    int nmap = 0;
    uint32_t gen = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000));
        wants_t w;
        read_wants(&w);
        uint32_t g = s_pets_gen, now = now_ms();
        bool new_list = g != gen;
        gen = g;

        // The selected pet's pack from flash (unless it was just received); a failed load is retried on
        // a timer (5 s doubling to 60 s).
        xSemaphoreTake(s_req_lock, portMAX_DELAY);
        bool shown_pack = w.pack[0] && !strcmp(w.pack, s_published);
        xSemaphoreGive(s_req_lock);
        bool retry_due = strcmp(w.pack, failed_hash) || (int32_t)(now - retry_at) >= 0;
        if (w.pack[0] && !shown_pack && retry_due && store_has(ASSET_PACK, w.pack)) {
            xSemaphoreTake(s_store_lock, portMAX_DELAY);
            store_pin(w.pack);  // not evicted while it is read
            xSemaphoreGive(s_store_lock);
            int64_t t0 = esp_timer_get_time();
            bool bad;
            pack_t *p = load_pack(w.pack, &bad);
            xSemaphoreTake(s_store_lock, portMAX_DELAY);
            store_pin("");
            if (p) store_touch_pack(w.pack);
            xSemaphoreGive(s_store_lock);
            if (p) {
                ESP_LOGI(TAG, "pack %s loaded from flash: %d frames, %u bytes, %d ms (loader stack %u bytes unused)",
                         w.pack, p->apk.nframes, (unsigned)p->apk.len, (int)((esp_timer_get_time() - t0) / 1000),
                         (unsigned)uxTaskGetStackHighWaterMark(NULL));
                publish_pack(p);
                failed_hash[0] = 0;
                retry_ms = LOAD_RETRY_MIN_MS;
            } else if (!bad) {  // no PSRAM or a read error: try again later
                retry_ms = strcmp(failed_hash, w.pack) ? LOAD_RETRY_MIN_MS : retry_ms * 2;
                if (retry_ms > LOAD_RETRY_MAX_MS) retry_ms = LOAD_RETRY_MAX_MS;
                strlcpy(failed_hash, w.pack, sizeof(failed_hash));
                retry_at = now + retry_ms;
            }
        }

        // Thumbnails: prune by the amended rule on a new list; reload the set when the cached ones change.
        char have[PET_MAX_PETS][PET_HASH_LEN];
        int nhave = 0;
        if (new_list && w.n > 0) {
            xSemaphoreTake(s_store_lock, portMAX_DELAY);
            store_prune_thumbs(map, &nmap, w.pets, w.n);
            xSemaphoreGive(s_store_lock);
        }
        for (int i = 0; i < w.n; i++)
            if (w.pets[i].hash[0] && store_has(ASSET_THUMB, w.pets[i].hash))
                strlcpy(have[nhave++], w.pets[i].hash, PET_HASH_LEN);
        bool same = nhave == nshown;
        for (int i = 0; same && i < nhave; i++) same = !strcmp(have[i], shown[i]);
        if (same) continue;
        thumbs_t *t = load_thumbs(have, nhave);
        if (!t) continue;
        free_thumbs(__atomic_exchange_n(&s_thumbs_pending, t, __ATOMIC_ACQ_REL));
        memcpy(shown, have, sizeof(have[0]) * nhave);
        nshown = nhave;
        ESP_LOGI(TAG, "%d thumbnail%s loaded", t->n, t->n == 1 ? "" : "s");
    }
}

void assets_init(void)
{
    s_req_lock = xSemaphoreCreateMutex();
    s_store_lock = xSemaphoreCreateMutex();
    store_init(ASSET_DIR, free_bytes);
    s_slot = heap_caps_malloc(SLOTS * ASSET_FRAME_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_free_q = xQueueCreate(SLOTS, 1);
    s_work_q = xQueueCreate(SLOTS + 1, 1);  // + the abort marker
    configASSERT(s_slot && s_free_q && s_work_q);
    for (uint8_t i = 0; i < SLOTS; i++) xQueueSend(s_free_q, &i, 0);
    xTaskCreatePinnedToCore(storage_task, "assets_io", 6144, NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(loader_task, "assets", 8192, NULL, 2, &s_loader, 0);
}

// ---- UI ----

void assets_ui_sync(void)
{
    if (__atomic_load_n(&s_release, __ATOMIC_ACQUIRE)) {
        pack_unref(s_pack_ui);
        __atomic_store_n(&s_pack_ui, NULL, __ATOMIC_RELEASE);
        __atomic_store_n(&s_release, false, __ATOMIC_RELEASE);
    }
    pack_t *p = __atomic_exchange_n(&s_pack_pending, NULL, __ATOMIC_ACQ_REL);
    if (p) {
        pack_unref(s_pack_ui);
        __atomic_store_n(&s_pack_ui, p, __ATOMIC_RELEASE);
        printf("UI pack %s (%d frames) on the Pet page\n", p->hash, p->apk.nframes);
    }
    thumbs_t *t = __atomic_exchange_n(&s_thumbs_pending, NULL, __ATOMIC_ACQ_REL);
    if (t) {
        free_thumbs(s_thumbs_ui);
        s_thumbs_ui = t;
        printf("UI %d thumbnail%s in the Settings list\n", t->n, t->n == 1 ? "" : "s");
    }
}

const apk_t *assets_ui_pack(const char *hash)
{
    return s_pack_ui && hash[0] && !strcmp(s_pack_ui->hash, hash) ? &s_pack_ui->apk : NULL;
}

bool assets_ui_thumb(const char *hash, const uint8_t **rle, size_t *len)
{
    for (int i = 0; s_thumbs_ui && hash[0] && i < s_thumbs_ui->n; i++) {
        if (strcmp(s_thumbs_ui->e[i].hash, hash)) continue;
        *rle = s_thumbs_ui->e[i].rle;
        *len = s_thumbs_ui->e[i].rle_len;
        return true;
    }
    return false;
}

float assets_ui_pack_progress(const char *hash)
{
    float f = -1;
    taskENTER_CRITICAL(&s_prog_mux);
    if (s_prog.active && hash[0] && !strcmp(s_prog.hash, hash))
        f = s_prog.total ? (float)s_prog.received / (float)s_prog.total : 0;
    taskEXIT_CRITICAL(&s_prog_mux);
    return f;
}
