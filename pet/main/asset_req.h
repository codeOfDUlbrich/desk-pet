// What the device has asked the host for, and which hashes are backing off after a failure (P2 spec:
// failures are not sticky; retried after 5 s, doubling up to 60 s). Pure C; the caller locks.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "asset_fmt.h"

#define REQ_THUMBS 4  // thumbnail requests in flight
#define REQ_BACKOFF_MAX 8
#define REQ_BACKOFF_MIN_MS 5000
#define REQ_BACKOFF_MAX_MS 60000

typedef struct {
    char pack[ASSET_HASH_LEN + 1];  // requested pack, "" if none
    char thumbs[REQ_THUMBS][ASSET_HASH_LEN + 1];
    int nthumbs;
    struct {
        char hash[ASSET_HASH_LEN + 1];
        uint32_t until_ms, delay_ms;
    } off[REQ_BACKOFF_MAX];
    int noff;
} asset_req_t;

// Requested and not yet arrived: the only (kind, hash) whose offset-0 chunk is accepted.
bool req_is_requested(const asset_req_t *r, asset_kind_t kind, const char *hash);
bool req_add(asset_req_t *r, asset_kind_t kind, const char *hash);  // false if no room (thumbs) or ""
void req_remove(asset_req_t *r, const char *hash);                  // arrived or given up
void req_forget(asset_req_t *r);                                    // all requests (not the backoffs)
void req_succeeded(asset_req_t *r, const char *hash);  // removes it and clears its backoff
// Removes it and backs it off: 5 s the first time, doubling up to 60 s on each further failure.
void req_failed(asset_req_t *r, const char *hash, uint32_t now_ms);
bool req_backing_off(const asset_req_t *r, const char *hash, uint32_t now_ms);
