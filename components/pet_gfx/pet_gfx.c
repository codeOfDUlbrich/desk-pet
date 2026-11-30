#include "pet_gfx.h"

#include <assert.h>
#include <math.h>
#include <string.h>
#include "esp_heap_caps.h"

void gfx_init(gfx_t *g)
{
    g->px = heap_caps_malloc(GFX_W * GFX_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(g->px);
    gfx_reset(g);
    gfx_clear(g, 0);
}

void gfx_gen(uint16_t *dst, int y0, int rows, int x0, int w, void *ctx)
{
    const gfx_t *g = ctx;
    for (int r = 0; r < rows; r++) memcpy(dst + r * w, g->px + (y0 + r) * GFX_W + x0, w * sizeof(uint16_t));
}

void gfx_set_origin(gfx_t *g, int ox, int oy)
{
    g->ox = ox;
    g->oy = oy;
}

void gfx_set_clip(gfx_t *g, int x0, int y0, int x1, int y1)
{
    g->cx0 = x0 < 0 ? 0 : x0;
    g->cy0 = y0 < 0 ? 0 : y0;
    g->cx1 = x1 > GFX_W ? GFX_W : x1;
    g->cy1 = y1 > GFX_H ? GFX_H : y1;
}

void gfx_reset(gfx_t *g)
{
    gfx_set_origin(g, 0, 0);
    gfx_set_clip(g, 0, 0, GFX_W, GFX_H);
}

// Horizontal span [x0, x1) on row y, in page coordinates (origin applied here).
static inline void span(gfx_t *g, int y, int x0, int x1, uint16_t c)
{
    y += g->oy;
    if (y < g->cy0 || y >= g->cy1) return;
    x0 += g->ox;
    x1 += g->ox;
    if (x0 < g->cx0) x0 = g->cx0;
    if (x1 > g->cx1) x1 = g->cx1;
    uint16_t *p = g->px + y * GFX_W + x0;
    for (int n = x1 - x0; n > 0; n--) *p++ = c;
}

void gfx_clear(gfx_t *g, uint16_t c)
{
    for (int y = g->cy0; y < g->cy1; y++) {
        uint16_t *p = g->px + y * GFX_W + g->cx0;
        for (int n = g->cx1 - g->cx0; n > 0; n--) *p++ = c;
    }
}

void gfx_rect(gfx_t *g, int x, int y, int w, int h, uint16_t c)
{
    for (int j = 0; j < h; j++) span(g, y + j, x, x + w, c);
}

void gfx_round_rect(gfx_t *g, int x, int y, int w, int h, int r, uint16_t c)
{
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int j = 0; j < h; j++) {
        int d = j < r ? r - j : j >= h - r ? j - (h - 1 - r) : 0;  // rows into a corner
        int in = d ? r - (int)sqrtf((float)(r * r - (d - 0.5f) * (d - 0.5f))) : 0;
        span(g, y + j, x + in, x + w - in, c);
    }
}

void gfx_ellipse(gfx_t *g, int cx, int cy, int rx, int ry, uint16_t c)
{
    if (rx <= 0 || ry <= 0) return;
    for (int j = -ry; j <= ry; j++) {
        float t = 1.0f - (float)(j * j) / (float)(ry * ry);
        int hw = (int)(rx * sqrtf(t > 0 ? t : 0) + 0.5f);
        span(g, cy + j, cx - hw, cx + hw + 1, c);
    }
}

void gfx_circle(gfx_t *g, int cx, int cy, int r, uint16_t c)
{
    gfx_ellipse(g, cx, cy, r, r, c);
}

// Clockwise (screen y down) from u to v.
static inline float cross(float ux, float uy, float vx, float vy)
{
    return ux * vy - uy * vx;
}

void gfx_ring(gfx_t *g, int cx, int cy, int r_out, int thick, float a0, float a1, uint16_t c)
{
    int r_in = r_out - thick;
    if (r_in < 0) r_in = 0;
    float sweep = a1 - a0;
    if (sweep <= 0) return;
    bool full = sweep >= 360.0f;
    // Angle test without atan2: inside a sweep <= 180 means clockwise of the start and
    // counter-clockwise of the end; a larger sweep is the complement of a small one.
    bool big = sweep > 180.0f;
    float s0 = a0 * (float)M_PI / 180.0f, s1 = a1 * (float)M_PI / 180.0f;
    float sx = sinf(s0), sy = -cosf(s0), ex = sinf(s1), ey = -cosf(s1);
    int ro2 = r_out * r_out, ri2 = r_in * r_in;
    for (int j = -r_out; j <= r_out; j++) {
        int y = cy + j + g->oy;
        if (y < g->cy0 || y >= g->cy1) continue;
        int xo = (int)sqrtf((float)(ro2 - j * j));
        int xi = j * j < ri2 ? (int)ceilf(sqrtf((float)(ri2 - j * j))) : 0;
        if (full) {
            if (xi == 0) {
                span(g, cy + j, cx - xo, cx + xo + 1, c);
            } else {
                span(g, cy + j, cx - xo, cx - xi + 1, c);
                span(g, cy + j, cx + xi, cx + xo + 1, c);
            }
            continue;
        }
        for (int i = -xo; i <= xo; i++) {
            if (i > -xi && i < xi) {
                i = xi - 1;
                continue;
            }
            int x = cx + i + g->ox;
            if (x < g->cx0 || x >= g->cx1) continue;
            float px = (float)i, py = (float)j;
            bool in_small = big ? (cross(ex, ey, px, py) >= 0 && cross(px, py, sx, sy) >= 0)
                                : (cross(sx, sy, px, py) >= 0 && cross(px, py, ex, ey) >= 0);
            if (in_small != big) g->px[y * GFX_W + x] = c;
        }
    }
}

void gfx_blit(gfx_t *g, const uint16_t *src, int w, int h, int x, int y, int scale, int key)
{
    if (scale < 1) scale = 1;
    for (int j = 0; j < h; j++) {
        const uint16_t *row = src + j * w;
        for (int s = 0; s < scale; s++) {
            int sy = y + j * scale + s + g->oy;
            if (sy < g->cy0 || sy >= g->cy1) continue;
            uint16_t *dst = g->px + sy * GFX_W;
            for (int i = 0; i < w; i++) {
                if (key >= 0 && row[i] == (uint16_t)key) continue;
                int sx = x + i * scale + g->ox;
                for (int k = 0; k < scale; k++, sx++)
                    if (sx >= g->cx0 && sx < g->cx1) dst[sx] = row[i];
            }
        }
    }
}

bool gfx_blit_rle565(gfx_t *g, const uint8_t *d, size_t len, int w, int h, int x, int y)
{
    if (w <= 0 || h <= 0) return false;
    size_t total = (size_t)w * (size_t)h, p = 0, i = 0;
    int x0 = x + g->ox, y0 = y + g->oy;
    while (p < total) {
        if (len - i < 2) return false;
        unsigned hdr = d[i] | d[i + 1] << 8;
        i += 2;
        size_t n = hdr & 0x7FFF;
        if (n == 0 || n > total - p) return false;
        if (hdr & 0x8000) {  // transparent
            p += n;
            continue;
        }
        if ((len - i) / 2 < n) return false;
        const uint8_t *src = d + i;
        i += 2 * n;
        while (n) {  // a literal run may cross rows: copy it row by row, clipped
            int row = (int)(p / w), col = (int)(p % w);
            size_t seg = (size_t)(w - col) < n ? (size_t)(w - col) : n;
            int sy = y0 + row;
            if (sy >= g->cy0 && sy < g->cy1) {
                int a = x0 + col, b = a + (int)seg;
                int ca = a < g->cx0 ? g->cx0 : a, cb = b > g->cx1 ? g->cx1 : b;
                if (ca < cb) memcpy(g->px + sy * GFX_W + ca, src + 2 * (ca - a), 2 * (size_t)(cb - ca));
            }
            src += 2 * seg;
            p += seg;
            n -= seg;
        }
    }
    return i == len;
}

int gfx_text_width(const char *s, int scale)
{
    return (int)strlen(s) * GFX_FONT_W * scale;
}

int gfx_text(gfx_t *g, const char *s, int x, int y, int scale, uint16_t c)
{
    int x_start = x;
    for (; *s; s++, x += GFX_FONT_W * scale) {
        int ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const uint8_t *glyph = gfx_font8x16[ch - 32];
        for (int r = 0; r < GFX_FONT_H; r++) {
            uint8_t bits = glyph[r];
            for (int b = 0; bits; b++, bits <<= 1) {
                if (!(bits & 0x80)) continue;
                int run = 1;  // merge horizontal runs into one span
                while ((uint8_t)(bits << run) & 0x80) run++;
                for (int s2 = 0; s2 < scale; s2++)
                    span(g, y + r * scale + s2, x + b * scale, x + (b + run) * scale, c);
                bits <<= run - 1;
                b += run - 1;
            }
        }
    }
    return x - x_start;
}

void gfx_text_center(gfx_t *g, const char *s, int cx, int y, int scale, uint16_t c)
{
    gfx_text(g, s, cx - gfx_text_width(s, scale) / 2, y, scale, c);
}

int gfx_chord_half(int y, int inset)
{
    int r = GFX_W / 2 - inset, d = y - GFX_H / 2;
    if (r <= 0 || d * d >= r * r) return 0;
    return (int)sqrtf((float)(r * r - d * d));
}
