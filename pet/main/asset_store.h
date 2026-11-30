// The asset cache on disk (docs/PLAN.md, P2): <dir>/<hash>.apk packs and <hash>.apt thumbnails, written
// through <hash>.tmp by chunked transfers. Plain stdio/POSIX, no locking and no ESP-IDF: the caller
// (assets.c) serialises access; host tests use it directly.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "asset_fmt.h"

#define STORE_MAX_PACKS 3            // packs kept on disk; thumbnails are not limited
#define STORE_HEADROOM (128 * 1024)  // free bytes kept beyond a pack being made room for (LittleFS overhead)
#define STORE_ID_LEN 24
#define STORE_PRUNE_MAX 16  // pets considered by store_prune_thumbs (the model holds 12)

// dir is created if needed; left-over .tmp files are deleted and the pack LRU order is loaded.
// free_bytes reports the free space of the partition (NULL: unknown, room is made by count only).
void store_init(const char *dir, size_t (*free_bytes)(void));
bool store_has(asset_kind_t kind, const char *hash);
void store_path(asset_kind_t kind, const char *hash, char *out, size_t n);
void store_delete(asset_kind_t kind, const char *hash);

typedef enum {
    XFER_MORE,    // chunk stored, more to come
    XFER_DONE,    // last chunk: magic and hash verified, file renamed into the cache
    XFER_REJECT,  // chunk refused (no matching transfer, or offsets not contiguous: transfer aborted)
    XFER_FAIL,    // transfer aborted: no room, write error, wrong magic or wrong hash
} xfer_res_t;

// One transfer at a time. Offset 0 starts (or restarts) the transfer of (kind, hash) and drops any
// other running one (the caller only passes offset-0 chunks it asked for); every other chunk must
// continue the running transfer exactly where it ended with the same total, else the transfer is
// aborted and its .tmp deleted. A pack start first evicts least recently used packs until at most
// STORE_MAX_PACKS - 1 remain and total + STORE_HEADROOM bytes are free. A failed write evicts the
// same way for the rest of the blob and is retried once. keep (the selected pet's pack, may be "")
// and the pinned hash are never evicted.
xfer_res_t store_chunk(const asset_chunk_t *c, uint32_t now_ms, const char *keep);
void store_abort(void);  // drop the running transfer, if any, and delete its .tmp

typedef struct {
    bool active;
    asset_kind_t kind;
    char hash[ASSET_HASH_LEN + 1];
    uint32_t received, total, last_ms;  // last_ms: time of the last chunk
} store_xfer_t;
void store_xfer(store_xfer_t *out);

void store_touch_pack(const char *hash);  // mark as most recently used (persisted)
void store_pin(const char *hash);         // never evict this pack (the loader is reading it); "" unpins
// Delete least recently used packs until at most max remain and (with need > 0) need bytes are free;
// keep and the pinned pack are never deleted.
void store_evict_packs(int max, const char *keep, size_t need);

// Thumbnail pruning after a new pets list (P2 spec, "hashes going missing"). map holds what each pet's
// thumbnail hash was last known to be; cur is the new list, where "" means "not converted yet". A
// thumbnail is deleted only when its pet is gone from the list or lists a different non-empty hash.
// While a listed pet has no hash and none is known for it, thumbnails unknown to the map are kept too
// (they may be that pet's). map is updated to the new list.
typedef struct {
    char id[STORE_ID_LEN];
    char hash[ASSET_HASH_LEN + 1];
} store_pet_t;
void store_prune_thumbs(store_pet_t *map, int *nmap, const store_pet_t *cur, int ncur);
