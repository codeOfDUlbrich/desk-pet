#include "asset_fmt.h"

#include <string.h>

static inline uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint64_t asset_fnv1a64(uint64_t h, const void *data, size_t len)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

void asset_hash_hex(uint64_t h, char out[ASSET_HASH_LEN + 1])
{
    static const char HEX[] = "0123456789abcdef";
    for (int i = ASSET_HASH_LEN - 1; i >= 0; i--, h >>= 4) out[i] = HEX[h & 0xF];
    out[ASSET_HASH_LEN] = 0;
}

bool asset_hash_valid(const char *s)
{
    for (int i = 0; i < ASSET_HASH_LEN; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return s[ASSET_HASH_LEN] == 0;
}

bool rle565_check(const uint8_t *d, size_t len, int w, int h)
{
    if (w <= 0 || h <= 0) return false;
    size_t total = (size_t)w * (size_t)h, p = 0, i = 0;
    while (p < total) {
        if (len - i < 2) return false;
        uint16_t hdr = rd16(d + i);
        i += 2;
        size_t n = hdr & 0x7FFF;
        if (n == 0 || n > total - p) return false;
        if (!(hdr & 0x8000)) {
            if ((len - i) / 2 < n) return false;
            i += 2 * n;
        }
        p += n;
    }
    return i == len;
}

#define APK_HDR 12
#define APK_CLIP 4
#define APK_FRAME 8

bool apk_parse(apk_t *p, const uint8_t *blob, size_t len, bool check_rle)
{
    memset(p, 0, sizeof(*p));
    if (!blob || len < APK_HDR || len > ASSET_MAX_LEN || memcmp(blob, "APK1", 4)) return false;
    if (rd16(blob + 4) != APK_W || rd16(blob + 6) != APK_H || blob[8] != APK_NCLIPS) return false;
    int n = rd16(blob + 10);
    if (n < 1 || n > APK_MAX_FRAMES) return false;
    size_t tables_end = APK_HDR + APK_NCLIPS * APK_CLIP + (size_t)n * APK_FRAME;
    if (tables_end > len) return false;
    for (int k = 0; k < APK_NCLIPS; k++) {
        const uint8_t *c = blob + APK_HDR + k * APK_CLIP;
        if (c[0] < 1 || c[0] > 30 || c[2] < 1 || c[1] + c[2] > n) return false;
        p->clips[k] = (apk_clip_t){.fps = c[0], .first = c[1], .count = c[2]};
    }
    const uint8_t *ft = blob + APK_HDR + APK_NCLIPS * APK_CLIP;
    for (int i = 0; i < n; i++) {
        uint32_t off = rd32(ft + i * APK_FRAME), fl = rd32(ft + i * APK_FRAME + 4);
        if (off < tables_end || fl < 2 || (uint64_t)off + fl > len) return false;
        if (check_rle && !rle565_check(blob + off, fl, APK_W, APK_H)) return false;
        p->off[i] = off;
        p->flen[i] = fl;
    }
    p->blob = blob;
    p->len = len;
    p->nframes = n;
    return true;
}

void apk_frame(const apk_t *p, int clip, int k, const uint8_t **data, size_t *len)
{
    const apk_clip_t *c = &p->clips[clip >= 0 && clip < APK_NCLIPS ? clip : 0];
    int f = c->first + (k >= 0 ? k : 0) % c->count;
    *data = p->blob + p->off[f];
    *len = p->flen[f];
}

bool apt_parse(const uint8_t *blob, size_t len, const uint8_t **rle, size_t *rle_len)
{
    if (!blob || len < 8 || len > ASSET_THUMB_MAX_LEN || memcmp(blob, "APT1", 4)) return false;
    if (rd16(blob + 4) != APT_W || rd16(blob + 6) != APT_H) return false;
    if (!rle565_check(blob + 8, len - 8, APT_W, APT_H)) return false;
    *rle = blob + 8;
    *rle_len = len - 8;
    return true;
}

bool asset_chunk_parse(const uint8_t *d, size_t len, asset_chunk_t *c)
{
    memset(c, 0, sizeof(*c));
    if (len < ASSET_CHUNK_HDR || len > ASSET_FRAME_MAX || d[0] != 'A' || d[1] != 'P' || d[2] != 1) return false;
    if (d[3] != ASSET_PACK && d[3] != ASSET_THUMB) return false;
    c->kind = d[3];
    c->total = rd32(d + 4);
    c->offset = rd32(d + 8);
    if (c->total < 1 || c->total > (c->kind == ASSET_PACK ? ASSET_MAX_LEN : ASSET_THUMB_MAX_LEN)) return false;
    memcpy(c->hash, d + 12, ASSET_HASH_LEN);
    c->hash[ASSET_HASH_LEN] = 0;
    if (!asset_hash_valid(c->hash)) return false;
    size_t id_len = d[28];
    if (id_len < 1 || id_len > ASSET_ID_MAX || ASSET_CHUNK_HDR + id_len >= len) return false;  // payload >= 1
    for (size_t i = 0; i < id_len; i++) {
        uint8_t ch = d[ASSET_CHUNK_HDR + i];
        if (ch < 0x21 || ch > 0x7E) return false;
        c->id[i] = (char)ch;
    }
    c->payload = d + ASSET_CHUNK_HDR + id_len;
    c->payload_len = len - ASSET_CHUNK_HDR - id_len;
    return (uint64_t)c->offset + c->payload_len <= c->total;
}

void blob_rx_abort(asset_blob_rx_t *rx, void (*release)(void *))
{
    if (rx->active) release(rx->buf);
    memset(rx, 0, sizeof(*rx));
}

blob_res_t blob_rx_chunk(asset_blob_rx_t *rx, const asset_chunk_t *c, uint32_t now_ms, void *(*alloc)(size_t),
                         void (*release)(void *))
{
    if (c->offset == 0) {
        blob_rx_abort(rx, release);
        uint8_t *b = alloc(c->total);
        if (!b) return BLOB_FAIL;
        *rx = (asset_blob_rx_t){.active = true, .kind = c->kind, .buf = b, .total = c->total, .fnv = ASSET_FNV_INIT};
        memcpy(rx->hash, c->hash, sizeof(rx->hash));
    } else if (!rx->active || rx->kind != c->kind || strcmp(rx->hash, c->hash) || c->offset != rx->received ||
               c->total != rx->total) {
        blob_rx_abort(rx, release);
        return BLOB_REJECT;
    }
    memcpy(rx->buf + c->offset, c->payload, c->payload_len);  // offset + len <= total: asset_chunk_parse
    rx->fnv = asset_fnv1a64(rx->fnv, c->payload, c->payload_len);
    rx->received += c->payload_len;
    rx->last_ms = now_ms;
    if (rx->received < rx->total) return BLOB_MORE;
    char got[ASSET_HASH_LEN + 1];
    asset_hash_hex(rx->fnv, got);
    bool ok = rx->total >= 4 && !memcmp(rx->buf, rx->kind == ASSET_PACK ? "APK1" : "APT1", 4) && !strcmp(got, rx->hash);
    if (!ok) {
        blob_rx_abort(rx, release);
        return BLOB_FAIL;
    }
    rx->active = false;  // the caller owns buf now
    return BLOB_DONE;
}

bool asset_rx_feed(asset_rx_t *rx, const void *data, int data_len, int offset, int payload_len)
{
    if (offset == 0) {
        rx->len = 0;
        rx->want = payload_len > 0 ? (size_t)payload_len : 0;
        rx->ok = payload_len > 0 && payload_len <= ASSET_FRAME_MAX;
    }
    if (!rx->ok) return false;
    if (data_len < 0 || offset < 0 || (size_t)offset != rx->len || payload_len < 0 ||
        (size_t)payload_len != rx->want || (size_t)data_len > rx->want - rx->len) {
        rx->ok = false;  // a gap, an overlap or more than announced: drop the frame
        return false;
    }
    if (data_len > 0) memcpy(rx->buf + rx->len, data, data_len);
    rx->len += data_len;
    if (rx->len < rx->want) return false;
    rx->ok = false;  // complete; the next frame starts at offset 0
    return true;
}
