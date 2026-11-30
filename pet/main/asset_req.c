#include "asset_req.h"

#include <string.h>

bool req_is_requested(const asset_req_t *r, asset_kind_t kind, const char *hash)
{
    if (!hash[0]) return false;
    if (kind == ASSET_PACK) return !strcmp(r->pack, hash);
    for (int i = 0; i < r->nthumbs; i++)
        if (!strcmp(r->thumbs[i], hash)) return true;
    return false;
}

bool req_add(asset_req_t *r, asset_kind_t kind, const char *hash)
{
    if (!asset_hash_valid(hash)) return false;
    if (kind == ASSET_PACK) {
        memcpy(r->pack, hash, ASSET_HASH_LEN + 1);
        return true;
    }
    if (req_is_requested(r, kind, hash)) return true;
    if (r->nthumbs == REQ_THUMBS) return false;
    memcpy(r->thumbs[r->nthumbs++], hash, ASSET_HASH_LEN + 1);
    return true;
}

void req_remove(asset_req_t *r, const char *hash)
{
    if (!strcmp(r->pack, hash)) r->pack[0] = 0;
    for (int i = 0; i < r->nthumbs; i++) {
        if (strcmp(r->thumbs[i], hash)) continue;
        memcpy(r->thumbs[i], r->thumbs[--r->nthumbs], ASSET_HASH_LEN + 1);
        break;
    }
}

void req_forget(asset_req_t *r)
{
    r->pack[0] = 0;
    r->nthumbs = 0;
}

static int off_index(const asset_req_t *r, const char *hash)
{
    for (int i = 0; i < r->noff; i++)
        if (!strcmp(r->off[i].hash, hash)) return i;
    return -1;
}

void req_succeeded(asset_req_t *r, const char *hash)
{
    req_remove(r, hash);
    int i = off_index(r, hash);
    if (i >= 0) r->off[i] = r->off[--r->noff];
}

void req_failed(asset_req_t *r, const char *hash, uint32_t now_ms)
{
    req_remove(r, hash);
    if (!asset_hash_valid(hash)) return;
    int i = off_index(r, hash);
    if (i < 0) {
        if (r->noff == REQ_BACKOFF_MAX) {  // full: replace the entry that ends first
            i = 0;
            for (int k = 1; k < r->noff; k++)
                if ((int32_t)(r->off[k].until_ms - r->off[i].until_ms) < 0) i = k;
        } else {
            i = r->noff++;
        }
        memcpy(r->off[i].hash, hash, ASSET_HASH_LEN + 1);
        r->off[i].delay_ms = REQ_BACKOFF_MIN_MS;
    } else {
        uint32_t d = r->off[i].delay_ms * 2;
        r->off[i].delay_ms = d > REQ_BACKOFF_MAX_MS ? REQ_BACKOFF_MAX_MS : d;
    }
    r->off[i].until_ms = now_ms + r->off[i].delay_ms;
}

bool req_backing_off(const asset_req_t *r, const char *hash, uint32_t now_ms)
{
    int i = off_index(r, hash);
    return i >= 0 && (int32_t)(r->off[i].until_ms - now_ms) > 0;  // the entry stays: the next failure doubles
}
