#include "asset_store.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LRU_MAX 16
#define STORE_PATH 160  // dir (< 128) + "/" + 16 hex + ".ext"
#define DIR_MAX 32      // packs considered by one eviction pass

static char s_dir[128];
static size_t (*s_free_bytes)(void);
static char s_lru[LRU_MAX][ASSET_HASH_LEN + 1];  // pack hashes, most recently used first
static int s_nlru;
static char s_pin[ASSET_HASH_LEN + 1];

static struct {
    store_xfer_t x;
    FILE *f;
    uint64_t fnv;
    uint8_t magic[4];
} s_t;

static const char *ext(asset_kind_t kind)
{
    return kind == ASSET_PACK ? "apk" : "apt";
}

void store_path(asset_kind_t kind, const char *hash, char *out, size_t n)
{
    snprintf(out, n, "%s/%s.%s", s_dir, hash, ext(kind));
}

static void tmp_path(const char *hash, char *out, size_t n)
{
    snprintf(out, n, "%s/%s.tmp", s_dir, hash);
}

static void lru_path(char *out, size_t n)
{
    snprintf(out, n, "%s/lru", s_dir);
}

// "<16 hex>.<e>" -> hash; false for any other name.
static bool name_hash(const char *name, const char *e, char hash[ASSET_HASH_LEN + 1])
{
    if (strlen(name) != ASSET_HASH_LEN + 4 || name[ASSET_HASH_LEN] != '.' || strcmp(name + ASSET_HASH_LEN + 1, e))
        return false;
    memcpy(hash, name, ASSET_HASH_LEN);
    hash[ASSET_HASH_LEN] = 0;
    return asset_hash_valid(hash);
}

static void lru_save(void)
{
    char p[STORE_PATH];
    lru_path(p, sizeof(p));
    FILE *f = fopen(p, "w");
    if (!f) return;
    for (int i = 0; i < s_nlru; i++) fprintf(f, "%s\n", s_lru[i]);
    fclose(f);
}

void store_init(const char *dir, size_t (*free_bytes)(void))
{
    snprintf(s_dir, sizeof(s_dir), "%s", dir);
    s_free_bytes = free_bytes;
    s_pin[0] = 0;
    mkdir(s_dir, 0755);
    memset(&s_t, 0, sizeof(s_t));
    char p[STORE_PATH], h[ASSET_HASH_LEN + 1];
    DIR *d = opendir(s_dir);
    if (d) {  // an interrupted transfer from before the reset
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!name_hash(e->d_name, "tmp", h)) continue;
            tmp_path(h, p, sizeof(p));
            unlink(p);
        }
        closedir(d);
    }
    s_nlru = 0;
    lru_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[40];
    while (s_nlru < LRU_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (asset_hash_valid(line)) memcpy(s_lru[s_nlru++], line, ASSET_HASH_LEN + 1);
    }
    fclose(f);
}

bool store_has(asset_kind_t kind, const char *hash)
{
    if (!asset_hash_valid(hash)) return false;
    char p[STORE_PATH];
    struct stat st;
    store_path(kind, hash, p, sizeof(p));
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

void store_delete(asset_kind_t kind, const char *hash)
{
    if (!asset_hash_valid(hash)) return;
    char p[STORE_PATH];
    store_path(kind, hash, p, sizeof(p));
    unlink(p);
}

void store_pin(const char *hash)
{
    snprintf(s_pin, sizeof(s_pin), "%s", hash);
}

void store_touch_pack(const char *hash)
{
    if (!asset_hash_valid(hash)) return;
    if (s_nlru > 0 && !strcmp(s_lru[0], hash)) return;  // already first: no write
    int i = 0;
    while (i < s_nlru && strcmp(s_lru[i], hash)) i++;
    if (i == s_nlru && s_nlru < LRU_MAX) s_nlru++;
    if (i == LRU_MAX) i = LRU_MAX - 1;  // full: the oldest entry drops out
    memmove(s_lru[1], s_lru[0], (size_t)i * sizeof(s_lru[0]));
    memcpy(s_lru[0], hash, ASSET_HASH_LEN + 1);
    lru_save();
}

static int lru_rank(const char *hash)
{
    for (int i = 0; i < s_nlru; i++)
        if (!strcmp(s_lru[i], hash)) return i;
    return LRU_MAX;  // unknown: older than everything listed
}

void store_evict_packs(int max, const char *keep, size_t need)
{
    char packs[DIR_MAX][ASSET_HASH_LEN + 1];
    int n = 0;
    DIR *d = opendir(s_dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && n < DIR_MAX)
        if (name_hash(e->d_name, "apk", packs[n])) n++;
    closedir(d);
    while (n > max || (need && s_free_bytes && s_free_bytes() < need)) {
        int victim = -1, worst = -1;
        for (int i = 0; i < n; i++) {
            if ((keep && !strcmp(packs[i], keep)) || !strcmp(packs[i], s_pin)) continue;
            int r = lru_rank(packs[i]);
            if (r > worst) worst = r, victim = i;
        }
        if (victim < 0) break;  // only kept packs are left
        store_delete(ASSET_PACK, packs[victim]);
        memcpy(packs[victim], packs[--n], sizeof(packs[0]));
    }
}

void store_prune_thumbs(store_pet_t *map, int *nmap, const store_pet_t *cur, int ncur)
{
    // Resolve the new list: a pet without a hash keeps the one known for it.
    store_pet_t next[STORE_PRUNE_MAX];
    if (ncur > STORE_PRUNE_MAX) ncur = STORE_PRUNE_MAX;
    bool unknown = false;  // a listed pet whose thumbnail we cannot name
    for (int i = 0; i < ncur; i++) {
        next[i] = cur[i];
        if (next[i].hash[0]) continue;
        for (int k = 0; k < *nmap; k++)
            if (!strcmp(map[k].id, cur[i].id)) memcpy(next[i].hash, map[k].hash, sizeof(next[i].hash));
        if (!next[i].hash[0]) unknown = true;
    }
    char h[ASSET_HASH_LEN + 1];
    DIR *d = opendir(s_dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!name_hash(e->d_name, "apt", h)) continue;
            bool used = false, known = false;
            for (int i = 0; i < ncur && !used; i++) used = !strcmp(next[i].hash, h);
            for (int k = 0; k < *nmap && !known; k++) known = !strcmp(map[k].hash, h);
            if (!used && (known || !unknown)) store_delete(ASSET_THUMB, h);
        }
        closedir(d);
    }
    memcpy(map, next, sizeof(next[0]) * ncur);
    *nmap = ncur;
}

void store_abort(void)
{
    if (!s_t.x.active) return;
    if (s_t.f) fclose(s_t.f);
    char p[STORE_PATH];
    tmp_path(s_t.x.hash, p, sizeof(p));
    unlink(p);
    memset(&s_t, 0, sizeof(s_t));
}

void store_xfer(store_xfer_t *out)
{
    *out = s_t.x;
}

static xfer_res_t finish(const char *keep)
{
    asset_kind_t kind = s_t.x.kind;
    char hash[ASSET_HASH_LEN + 1], tmp[STORE_PATH], dst[STORE_PATH];
    memcpy(hash, s_t.x.hash, sizeof(hash));
    tmp_path(hash, tmp, sizeof(tmp));
    bool ok = fclose(s_t.f) == 0;
    s_t.f = NULL;
    char got[ASSET_HASH_LEN + 1];
    asset_hash_hex(s_t.fnv, got);
    ok = ok && !memcmp(s_t.magic, kind == ASSET_PACK ? "APK1" : "APT1", 4) && !strcmp(got, hash);
    memset(&s_t, 0, sizeof(s_t));
    if (ok) {
        store_path(kind, hash, dst, sizeof(dst));
        unlink(dst);  // rename onto an existing file is not portable (LittleFS refuses)
        ok = rename(tmp, dst) == 0;
    }
    if (!ok) {
        unlink(tmp);
        return XFER_FAIL;
    }
    if (kind == ASSET_PACK) {
        store_touch_pack(hash);
        store_evict_packs(STORE_MAX_PACKS, keep, 0);
    }
    return XFER_DONE;
}

static bool write_chunk(const asset_chunk_t *c, const char *keep)
{
    if (fwrite(c->payload, 1, c->payload_len, s_t.f) == c->payload_len) return true;
    // Most likely the partition is full: evict least recently used packs (by bytes) for the rest of
    // the blob, then retry once from where this chunk starts.
    size_t rest = c->total - c->offset;
    store_evict_packs(STORE_MAX_PACKS - 1, keep, rest + STORE_HEADROOM);
    clearerr(s_t.f);
    return fseek(s_t.f, (long)c->offset, SEEK_SET) == 0 &&
           fwrite(c->payload, 1, c->payload_len, s_t.f) == c->payload_len;
}

xfer_res_t store_chunk(const asset_chunk_t *c, uint32_t now_ms, const char *keep)
{
    bool same = s_t.x.active && s_t.x.kind == c->kind && !strcmp(s_t.x.hash, c->hash);
    if (c->offset == 0) {
        store_abort();  // a new transfer, or the host restarting this one
        if (c->kind == ASSET_PACK) {  // room for it, by count and by bytes
            store_evict_packs(STORE_MAX_PACKS - 1, keep, (size_t)c->total + STORE_HEADROOM);
            if (s_free_bytes && s_free_bytes() < (size_t)c->total + STORE_HEADROOM) return XFER_FAIL;
        }
        char p[STORE_PATH];
        tmp_path(c->hash, p, sizeof(p));
        s_t.f = fopen(p, "wb");
        if (!s_t.f) return XFER_FAIL;
        s_t.x = (store_xfer_t){.active = true, .kind = c->kind, .total = c->total};
        memcpy(s_t.x.hash, c->hash, sizeof(s_t.x.hash));
        s_t.fnv = ASSET_FNV_INIT;
    } else if (!same) {
        store_abort();  // a chunk of something that is not running: the transfer is out of step
        return XFER_REJECT;
    } else if (c->offset != s_t.x.received || c->total != s_t.x.total) {
        store_abort();  // gap, overlap or a changed size
        return XFER_REJECT;
    }
    for (size_t i = 0; i < c->payload_len && c->offset + i < 4; i++) s_t.magic[c->offset + i] = c->payload[i];
    if (!write_chunk(c, keep)) {
        store_abort();
        return XFER_FAIL;
    }
    s_t.fnv = asset_fnv1a64(s_t.fnv, c->payload, c->payload_len);
    s_t.x.received += c->payload_len;
    s_t.x.last_ms = now_ms;
    return s_t.x.received == s_t.x.total ? finish(keep) : XFER_MORE;
}
