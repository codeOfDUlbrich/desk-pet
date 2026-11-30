// P2 asset formats (docs/PLAN.md, "P2 asset spec (v1)"): FNV-1a 64 hashes, RLE565 frames, APK1 packs,
// APT1 thumbnails and the binary "AP" chunk header. Pure C without ESP-IDF, so it builds in host tests.
// Everything here treats its input as untrusted host data.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ASSET_HASH_LEN 16                 // lowercase hex digits
#define ASSET_MAX_LEN (2u * 1024 * 1024)  // largest blob (pack)
#define ASSET_THUMB_MAX_LEN (64u * 1024)  // a 64x64 thumbnail is at most ~16 KiB even with 1-pixel runs
#define ASSET_FRAME_MAX 8192              // one binary WebSocket frame, header included
#define ASSET_ID_MAX 23                   // id_len in the chunk header
#define ASSET_CHUNK_HDR 29                // header bytes before the id

#define APK_W 192
#define APK_H 192
#define APT_W 64
#define APT_H 64
#define APK_NCLIPS 7  // one clip per mood, in pet_mood_t order
#define APK_MAX_FRAMES 64

#define ASSET_FNV_INIT 0xcbf29ce484222325ULL

typedef enum { ASSET_PACK = 1, ASSET_THUMB = 2 } asset_kind_t;

uint64_t asset_fnv1a64(uint64_t h, const void *data, size_t len);  // start with ASSET_FNV_INIT
void asset_hash_hex(uint64_t h, char out[ASSET_HASH_LEN + 1]);
bool asset_hash_valid(const char *s);  // exactly 16 lowercase hex digits

// True if d[0..len) is exactly one well-formed w x h RLE565 frame: every run >= 1, the runs sum to
// w*h, literal data stays inside len, and no bytes are left over.
bool rle565_check(const uint8_t *d, size_t len, int w, int h);

typedef struct {
    uint8_t fps, first, count;
} apk_clip_t;

// A parsed pack. Points into the blob, which must outlive it.
typedef struct {
    const uint8_t *blob;
    size_t len;
    int nframes;
    apk_clip_t clips[APK_NCLIPS];
    uint32_t off[APK_MAX_FRAMES], flen[APK_MAX_FRAMES];
} apk_t;

// Validates the APK1 header (magic, 192x192, nclips 7, 1-64 frames), the clip table (fps 1-30, frames
// inside nframes) and the frame table (offsets and lengths inside the blob, after the tables). With
// check_rle also every frame's RLE565 data. False on any error.
bool apk_parse(apk_t *p, const uint8_t *blob, size_t len, bool check_rle);
// Frame k (taken modulo the clip length) of clip `clip`.
void apk_frame(const apk_t *p, int clip, int k, const uint8_t **data, size_t *len);

// APT1: "APT1", u16 w (64), u16 h (64), one RLE565 frame. Validates header and (always) the frame.
bool apt_parse(const uint8_t *blob, size_t len, const uint8_t **rle, size_t *rle_len);

// One binary WebSocket frame: "AP", version 1, kind, total_len, offset, hash, id, payload.
typedef struct {
    asset_kind_t kind;
    uint32_t total, offset;
    char hash[ASSET_HASH_LEN + 1];
    char id[ASSET_ID_MAX + 1];
    const uint8_t *payload;  // points into the frame
    size_t payload_len;
} asset_chunk_t;

// Validates the header: magic, version, kind, 1 <= total <= the kind's limit, hash, 1 <= id_len <= 23
// printable, a non-empty payload, offset + payload_len <= total. False on any error.
bool asset_chunk_parse(const uint8_t *d, size_t len, asset_chunk_t *c);

// Receives one blob (pack or thumbnail) into memory from its chunks, with the transfer rules of the
// spec: offset 0 starts it (the caller only passes offset-0 chunks it requested), every further chunk
// must continue exactly where the last one ended, with the same kind, hash and total. On the last
// chunk the magic and the FNV-1a 64 of the whole blob are checked.
typedef struct {
    bool active;
    asset_kind_t kind;
    char hash[ASSET_HASH_LEN + 1];
    uint8_t *buf;  // total bytes, from alloc
    uint32_t total, received, last_ms;
    uint64_t fnv;
} asset_blob_rx_t;

typedef enum {
    BLOB_MORE,    // stored, more to come
    BLOB_DONE,    // complete and verified: the caller owns rx->buf (rx is idle again)
    BLOB_REJECT,  // not part of the running blob (nothing running, a gap, an overlap, a changed size): the
                  // running blob, if any, is dropped
    BLOB_FAIL,    // no memory, or wrong magic / hash: dropped
} blob_res_t;

// alloc(n) returns n bytes or NULL; release frees what alloc returned. An offset-0 chunk drops any
// running blob first.
blob_res_t blob_rx_chunk(asset_blob_rx_t *rx, const asset_chunk_t *c, uint32_t now_ms, void *(*alloc)(size_t),
                         void (*release)(void *));
void blob_rx_abort(asset_blob_rx_t *rx, void (*release)(void *));

// Reassembles one binary WebSocket frame that esp_websocket_client delivers in pieces
// (payload_offset / payload_len / data_len per event).
typedef struct {
    uint8_t buf[ASSET_FRAME_MAX];
    size_t len, want;  // bytes so far, frame size
    bool ok;           // collecting a frame whose pieces have all fitted so far
} asset_rx_t;

// Feed one piece. True when the frame is complete (rx->buf[0..rx->len)); a frame larger than
// ASSET_FRAME_MAX or pieces that do not line up are dropped.
bool asset_rx_feed(asset_rx_t *rx, const void *data, int data_len, int offset, int payload_len);
