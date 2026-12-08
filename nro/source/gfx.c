/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include "gfx.h"

#include "font8x8.h"
#include "stb_truetype.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GFX_GLYPH_CAP 512

typedef struct {
    bool valid;
    uint32_t cp;
    int px_size;
    uint8_t *alpha;
    int w;
    int h;
    int xoff;
    int yoff;
    int adv;
    uint32_t stamp;
} GlyphSlot;

static struct {
    int x0, y0, x1, y1;
} g_clip = {0, 0, 1280, 720};

static struct {
    bool has_ttf;
    stbtt_fontinfo font;
    int ascent;
    int descent;
    GlyphSlot cache[GFX_GLYPH_CAP];
    uint32_t use_counter;
} g_font;

static inline uint32_t *row_ptr(GfxCanvas *c, int y) {
    return (uint32_t *)((uint8_t *)c->px + (size_t)y * (size_t)c->stride_bytes);
}

static inline uint32_t blend_pixel(uint32_t dst, uint32_t src, unsigned alpha) {
    if (alpha >= 255u) {
        return src | 0xFF000000u;
    }
    if (alpha == 0u) {
        return dst;
    }
    unsigned inv = 255u - alpha;
    uint32_t rb = (((src & 0x00FF00FFu) * alpha + (dst & 0x00FF00FFu) * inv) >> 8) & 0x00FF00FFu;
    uint32_t g = (((src & 0x0000FF00u) * alpha + (dst & 0x0000FF00u) * inv) >> 8) & 0x0000FF00u;
    return rb | g | 0xFF000000u;
}

static inline void plot_cov(GfxCanvas *c, int x, int y, uint32_t color, float cov) {
    if (cov <= 0.0f || x < g_clip.x0 || x >= g_clip.x1 || y < g_clip.y0 || y >= g_clip.y1) {
        return;
    }
    if (cov > 1.0f) {
        cov = 1.0f;
    }
    unsigned a = (unsigned)((float)((color >> 24) & 0xFFu) * cov + 0.5f);
    if (a == 0u) {
        return;
    }
    uint32_t *p = row_ptr(c, y) + x;
    *p = blend_pixel(*p, color, a);
}

void gfx_clip(int x, int y, int w, int h) {
    int nx0 = x < 0 ? 0 : x;
    int ny0 = y < 0 ? 0 : y;
    int nx1 = x + w;
    int ny1 = y + h;
    if (nx1 < nx0) nx1 = nx0;
    if (ny1 < ny0) ny1 = ny0;
    g_clip.x0 = nx0;
    g_clip.y0 = ny0;
    g_clip.x1 = nx1;
    g_clip.y1 = ny1;
}

void gfx_unclip(const GfxCanvas *c) {
    g_clip.x0 = 0;
    g_clip.y0 = 0;
    g_clip.x1 = c ? c->w : 1280;
    g_clip.y1 = c ? c->h : 720;
}

bool gfx_init_ttf(const void *ttf_data, size_t ttf_len) {
    gfx_free();
    if (!ttf_data || ttf_len < 64u) {
        return false;
    }
    int offset = stbtt_GetFontOffsetForIndex((const unsigned char *)ttf_data, 0);
    if (offset < 0) {
        offset = 0;
    }
    if (!stbtt_InitFont(&g_font.font, (const unsigned char *)ttf_data, offset)) {
        return false;
    }
    stbtt_GetFontVMetrics(&g_font.font, &g_font.ascent, &g_font.descent, NULL);
    g_font.has_ttf = true;
    return true;
}

void gfx_free(void) {
    for (int i = 0; i < GFX_GLYPH_CAP; i++) {
        if (g_font.cache[i].alpha) {
            stbtt_FreeBitmap(g_font.cache[i].alpha, NULL);
            g_font.cache[i].alpha = NULL;
        }
        g_font.cache[i].valid = false;
    }
    g_font.has_ttf = false;
}

void gfx_clear(GfxCanvas *c, uint32_t color) {
    if (!c || !c->px) {
        return;
    }
    uint32_t solid = color | 0xFF000000u;
    for (int y = 0; y < c->h; y++) {
        uint32_t *row = row_ptr(c, y);
        for (int x = 0; x < c->w; x++) {
            row[x] = solid;
        }
    }
}

void gfx_fill_rect(GfxCanvas *c, int x, int y, int w, int h, uint32_t color) {
    if (!c || !c->px || w <= 0 || h <= 0) {
        return;
    }
    int x0 = x < g_clip.x0 ? g_clip.x0 : x;
    int y0 = y < g_clip.y0 ? g_clip.y0 : y;
    int x1 = (x + w > g_clip.x1) ? g_clip.x1 : (x + w);
    int y1 = (y + h > g_clip.y1) ? g_clip.y1 : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    unsigned a = (color >> 24) & 0xFFu;
    if (a == 0u) {
        return;
    }
    for (int py = y0; py < y1; py++) {
        uint32_t *row = row_ptr(c, py);
        if (a == 255u) {
            for (int px = x0; px < x1; px++) {
                row[px] = color;
            }
        } else {
            for (int px = x0; px < x1; px++) {
                row[px] = blend_pixel(row[px], color, a);
            }
        }
    }
}

static float rr_sdf(float px, float py, float x, float y, float w, float h, float r) {
    float hx = w * 0.5f;
    float hy = h * 0.5f;
    float cx = x + hx;
    float cy = y + hy;
    float dx = fabsf(px - cx) - (hx - r);
    float dy = fabsf(py - cy) - (hy - r);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float ins = dx > dy ? dx : dy;
    if (ins > 0.0f) ins = 0.0f;
    return sqrtf(ox * ox + oy * oy) + ins - r;
}

void gfx_fill_round_rect(GfxCanvas *c, int x, int y, int w, int h, int radius, uint32_t color) {
    if (!c || !c->px || w <= 0 || h <= 0) {
        return;
    }
    if (radius <= 0) {
        gfx_fill_rect(c, x, y, w, h, color);
        return;
    }
    int max_r = (w < h ? w : h) / 2;
    if (radius > max_r) radius = max_r;

    /* Fast solid interior horizontal core, SDF AA edges & corners */
    if (w > 2 * (radius + 2)) {
        gfx_fill_rect(c, x + radius + 1, y + 1, w - 2 * (radius + 1), h - 2, color);
    }

    int x0 = x - 1;
    int y0 = y - 1;
    int x1 = x + w + 1;
    int y1 = y + h + 1;
    if (x0 < g_clip.x0) x0 = g_clip.x0;
    if (y0 < g_clip.y0) y0 = g_clip.y0;
    if (x1 > g_clip.x1) x1 = g_clip.x1;
    if (y1 > g_clip.y1) y1 = g_clip.y1;

    int core_x0 = x + radius + 1;
    int core_x1 = x + w - radius - 1;
    int core_y0 = y + 1;
    int core_y1 = y + h - 1;

    float r = (float)radius;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            if (px >= core_x0 && px < core_x1 && py >= core_y0 && py < core_y1) {
                continue;
            }
            float d = rr_sdf((float)px + 0.5f, (float)py + 0.5f, (float)x, (float)y, (float)w, (float)h, r);
            float cov = 0.5f - d;
            if (cov > 0.0f) {
                plot_cov(c, px, py, color, cov);
            }
        }
    }
}

void gfx_stroke_round_rect(GfxCanvas *c, int x, int y, int w, int h, int radius, float thickness, uint32_t color) {
    if (!c || !c->px || w <= 0 || h <= 0 || thickness <= 0.0f) {
        return;
    }
    int max_r = (w < h ? w : h) / 2;
    if (radius > max_r) radius = max_r;
    if (radius < 0) radius = 0;

    int pad = (int)ceilf(thickness) + 1;
    int x0 = x - pad;
    int y0 = y - pad;
    int x1 = x + w + pad;
    int y1 = y + h + pad;
    if (x0 < g_clip.x0) x0 = g_clip.x0;
    if (y0 < g_clip.y0) y0 = g_clip.y0;
    if (x1 > g_clip.x1) x1 = g_clip.x1;
    if (y1 > g_clip.y1) y1 = g_clip.y1;

    int in_x0 = x + radius + pad + 1;
    int in_x1 = x + w - radius - pad - 1;
    int in_y0 = y + pad + 1;
    int in_y1 = y + h - pad - 1;

    float r = (float)radius;
    float half_t = thickness * 0.5f;
    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            if (px >= in_x0 && px < in_x1 && py >= in_y0 && py < in_y1) {
                continue;
            }
            float d = rr_sdf((float)px + 0.5f, (float)py + 0.5f, (float)x, (float)y, (float)w, (float)h, r);
            float cov = (half_t + 0.5f) - fabsf(d);
            if (cov > 0.0f) {
                plot_cov(c, px, py, color, cov);
            }
        }
    }
}

void gfx_stroke_glow_ring(
    GfxCanvas *c,
    int x,
    int y,
    int w,
    int h,
    int radius,
    float thickness,
    uint32_t color_left,
    uint32_t color_right
) {
    if (!c || !c->px || w <= 0 || h <= 0) {
        return;
    }
    int max_r = (w < h ? w : h) / 2;
    if (radius > max_r) radius = max_r;
    if (radius < 0) radius = 0;

    int pad = (int)ceilf(thickness) + 6;
    int x0 = x - pad;
    int y0 = y - pad;
    int x1 = x + w + pad;
    int y1 = y + h + pad;
    if (x0 < g_clip.x0) x0 = g_clip.x0;
    if (y0 < g_clip.y0) y0 = g_clip.y0;
    if (x1 > g_clip.x1) x1 = g_clip.x1;
    if (y1 > g_clip.y1) y1 = g_clip.y1;

    int in_x0 = x + radius + pad;
    int in_x1 = x + w - radius - pad;
    int in_y0 = y + pad;
    int in_y1 = y + h - pad;

    float r = (float)radius;
    float half_t = thickness * 0.5f;
    float r0 = (float)(color_left & 0xFFu), g0 = (float)((color_left >> 8) & 0xFFu), b0 = (float)((color_left >> 16) & 0xFFu);
    float r1 = (float)(color_right & 0xFFu), g1 = (float)((color_right >> 8) & 0xFFu), b1 = (float)((color_right >> 16) & 0xFFu);

    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            if (px >= in_x0 && px < in_x1 && py >= in_y0 && py < in_y1) {
                continue;
            }
            float d = rr_sdf((float)px + 0.5f, (float)py + 0.5f, (float)x, (float)y, (float)w, (float)h, r);
            float ad = fabsf(d);
            if (ad > half_t + 5.0f) {
                continue;
            }
            float t = (float)(px - x) / (float)(w > 1 ? w : 1);
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            uint8_t cr = (uint8_t)(r0 + (r1 - r0) * t + 0.5f);
            uint8_t cg = (uint8_t)(g0 + (g1 - g0) * t + 0.5f);
            uint8_t cb = (uint8_t)(b0 + (b1 - b0) * t + 0.5f);

            float core_cov = (half_t + 0.5f) - ad;
            float cov = 0.0f;
            if (core_cov > 0.0f) {
                cov = core_cov > 1.0f ? 1.0f : core_cov;
            } else {
                float dist_halo = ad - half_t;
                if (dist_halo < 5.0f) {
                    float f = 1.0f - dist_halo / 5.0f;
                    cov = 0.24f * f * f;
                }
            }
            if (cov > 0.0f) {
                plot_cov(c, px, py, GFX_RGB(cr, cg, cb), cov);
            }
        }
    }
}

void gfx_fill_circle(GfxCanvas *c, float cx, float cy, float radius, uint32_t color) {
    if (!c || !c->px || radius <= 0.0f) {
        return;
    }
    int x0 = (int)floorf(cx - radius - 1.0f);
    int y0 = (int)floorf(cy - radius - 1.0f);
    int x1 = (int)ceilf(cx + radius + 1.0f);
    int y1 = (int)ceilf(cy + radius + 1.0f);
    if (x0 < g_clip.x0) x0 = g_clip.x0;
    if (y0 < g_clip.y0) y0 = g_clip.y0;
    if (x1 > g_clip.x1) x1 = g_clip.x1;
    if (y1 > g_clip.y1) y1 = g_clip.y1;

    for (int py = y0; py < y1; py++) {
        for (int px = x0; px < x1; px++) {
            float dx = ((float)px + 0.5f) - cx;
            float dy = ((float)py + 0.5f) - cy;
            float dist = sqrtf(dx * dx + dy * dy);
            float cov = (radius + 0.5f) - dist;
            if (cov > 0.0f) {
                plot_cov(c, px, py, color, cov);
            }
        }
    }
}

void gfx_blit_rgba_rounded(
    GfxCanvas *c,
    int x,
    int y,
    int dst_w,
    int dst_h,
    int radius,
    const uint8_t *src_rgba,
    int src_w,
    int src_h
) {
    if (!c || !c->px || !src_rgba || dst_w <= 0 || dst_h <= 0 || src_w <= 0 || src_h <= 0) {
        return;
    }
    int x0 = x < g_clip.x0 ? g_clip.x0 : x;
    int y0 = y < g_clip.y0 ? g_clip.y0 : y;
    int x1 = (x + dst_w > g_clip.x1) ? g_clip.x1 : (x + dst_w);
    int y1 = (y + dst_h > g_clip.y1) ? g_clip.y1 : (y + dst_h);

    float sx_scale = (float)src_w / (float)dst_w;
    float sy_scale = (float)src_h / (float)dst_h;
    float r = (float)radius;

    for (int py = y0; py < y1; py++) {
        uint32_t *dst_row = row_ptr(c, py);
        for (int px = x0; px < x1; px++) {
            float cov = 1.0f;
            if (radius > 0) {
                float d = rr_sdf((float)px + 0.5f, (float)py + 0.5f, (float)x, (float)y, (float)dst_w, (float)dst_h, r);
                cov = 0.5f - d;
                if (cov <= 0.0f) {
                    continue;
                }
                if (cov > 1.0f) cov = 1.0f;
            }

            float u = (((float)(px - x) + 0.5f) * sx_scale) - 0.5f;
            float v = (((float)(py - y) + 0.5f) * sy_scale) - 0.5f;
            if (u < 0.0f) u = 0.0f;
            if (v < 0.0f) v = 0.0f;
            if (u > (float)(src_w - 1)) u = (float)(src_w - 1);
            if (v > (float)(src_h - 1)) v = (float)(src_h - 1);

            int ix0 = (int)u;
            int iy0 = (int)v;
            int ix1 = (ix0 + 1 < src_w) ? (ix0 + 1) : ix0;
            int iy1 = (iy0 + 1 < src_h) ? (iy0 + 1) : iy0;
            float fx = u - (float)ix0;
            float fy = v - (float)iy0;

            const uint8_t *p00 = src_rgba + ((size_t)iy0 * (size_t)src_w + (size_t)ix0) * 4u;
            const uint8_t *p10 = src_rgba + ((size_t)iy0 * (size_t)src_w + (size_t)ix1) * 4u;
            const uint8_t *p01 = src_rgba + ((size_t)iy1 * (size_t)src_w + (size_t)ix0) * 4u;
            const uint8_t *p11 = src_rgba + ((size_t)iy1 * (size_t)src_w + (size_t)ix1) * 4u;

            uint8_t rgba[4];
            for (int ch = 0; ch < 4; ch++) {
                float top = p00[ch] * (1.0f - fx) + p10[ch] * fx;
                float bot = p01[ch] * (1.0f - fx) + p11[ch] * fx;
                rgba[ch] = (uint8_t)(top * (1.0f - fy) + bot * fy + 0.5f);
            }
            unsigned a = (unsigned)((float)rgba[3] * cov + 0.5f);
            dst_row[px] = blend_pixel(dst_row[px], GFX_RGB(rgba[0], rgba[1], rgba[2]), a);
        }
    }
}

void gfx_draw_app_logo(GfxCanvas *c, int x, int y, int size) {
    if (!c || !c->px || size <= 4) {
        return;
    }
    int rad = (size * 24) / 100;
    gfx_fill_round_rect(c, x, y, size, size, rad, GFX_RGB(22, 29, 43));
    gfx_stroke_round_rect(c, x, y, size, size, rad, 1.5f, GFX_RGB(51, 65, 92));

    int pad = (size * 16) / 100;
    int rail_w = (size * 22) / 100;
    int rail_r = (size * 11) / 100;
    gfx_fill_round_rect(c, x + pad, y + pad, rail_w, size - 2 * pad, rail_r, GFX_RGB(56, 189, 248));
    gfx_fill_round_rect(c, x + size - pad - rail_w, y + pad, rail_w, size - 2 * pad, rail_r, GFX_RGB(255, 83, 100));

    int cx = x + size / 2;
    int cy = y + size / 2;
    int box_w = (size * 32) / 100;
    int box_h = (size * 44) / 100;
    gfx_fill_round_rect(c, cx - box_w / 2, cy - box_h / 2, box_w, box_h, (size * 8) / 100, GFX_RGB(13, 16, 23));

    /* Clean forward triangle inside center visor */
    int tri = (size * 11) / 100;
    if (tri < 3) tri = 3;
    for (int dy = -tri; dy <= tri; dy++) {
        float span = (float)(tri - (dy < 0 ? -dy : dy)) * 1.4f;
        int x_start = cx - tri / 2;
        int x_end = x_start + (int)ceilf(span);
        gfx_fill_rect(c, x_start, cy + dy, x_end - x_start + 1, 1, GFX_RGB(241, 245, 251));
    }
}

/* -------------------------------------------------------------------------- */
/* UTF-8 decoding & stb_truetype / font8x8 text rendering                     */
/* -------------------------------------------------------------------------- */

static uint32_t utf8_next(const char **p) {
    const unsigned char *s = (const unsigned char *)*p;
    if (*s == 0u) {
        return 0u;
    }
    uint32_t cp = '?';
    if (s[0] < 0x80u) {
        cp = s[0];
        *p += 1;
    } else if ((s[0] & 0xE0u) == 0xC0u && (s[1] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(s[0] & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
        *p += 2;
    } else if ((s[0] & 0xF0u) == 0xE0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(s[0] & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (uint32_t)(s[2] & 0x3Fu);
        *p += 3;
    } else if ((s[0] & 0xF8u) == 0xF0u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
        cp = ((uint32_t)(s[0] & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
             ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu);
        *p += 4;
    } else {
        *p += 1;
    }
    return cp;
}

static const GlyphSlot *get_ttf_glyph(uint32_t cp, int px_size) {
    g_font.use_counter++;
    int empty_idx = -1;
    int lru_idx = 0;
    uint32_t lru_stamp = 0xFFFFFFFFu;

    for (int i = 0; i < GFX_GLYPH_CAP; i++) {
        GlyphSlot *slot = &g_font.cache[i];
        if (slot->valid) {
            if (slot->cp == cp && slot->px_size == px_size) {
                slot->stamp = g_font.use_counter;
                return slot;
            }
            if (slot->stamp < lru_stamp) {
                lru_stamp = slot->stamp;
                lru_idx = i;
            }
        } else if (empty_idx < 0) {
            empty_idx = i;
        }
    }

    int target = (empty_idx >= 0) ? empty_idx : lru_idx;
    GlyphSlot *slot = &g_font.cache[target];
    if (slot->alpha) {
        stbtt_FreeBitmap(slot->alpha, NULL);
        slot->alpha = NULL;
    }

    float scale = stbtt_ScaleForPixelHeight(&g_font.font, (float)px_size);
    int glyph_idx = stbtt_FindGlyphIndex(&g_font.font, (int)cp);
    if (glyph_idx == 0 && cp != ' ') {
        glyph_idx = stbtt_FindGlyphIndex(&g_font.font, '?');
    }

    int adv_raw = 0, lsb_raw = 0;
    stbtt_GetGlyphHMetrics(&g_font.font, glyph_idx, &adv_raw, &lsb_raw);
    (void)lsb_raw;

    int w = 0, h = 0, xoff = 0, yoff = 0;
    uint8_t *bmp = NULL;
    if (glyph_idx != 0 && cp != ' ') {
        bmp = stbtt_GetGlyphBitmap(&g_font.font, scale, scale, glyph_idx, &w, &h, &xoff, &yoff);
    }

    slot->valid = true;
    slot->cp = cp;
    slot->px_size = px_size;
    slot->alpha = bmp;
    slot->w = w;
    slot->h = h;
    slot->xoff = xoff;
    slot->yoff = yoff;
    slot->adv = (int)roundf((float)adv_raw * scale);
    slot->stamp = g_font.use_counter;
    return slot;
}

static int fallback_scale(int px_size) {
    int s = (px_size + 4) / 8;
    return s < 1 ? 1 : s;
}

int gfx_measure_text(int px_size, const char *text) {
    if (!text || !text[0]) {
        return 0;
    }
    int width = 0;
    const char *p = text;
    if (g_font.has_ttf) {
        while (*p) {
            uint32_t cp = utf8_next(&p);
            if (!cp) break;
            const GlyphSlot *g = get_ttf_glyph(cp, px_size);
            width += g->adv;
        }
        return width;
    }

    int step = fallback_scale(px_size) * 8;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (!cp) break;
        width += step;
    }
    return width;
}

void gfx_draw_text(GfxCanvas *c, int x, int y, int px_size, uint32_t color, const char *text) {
    if (!c || !c->px || !text || !text[0]) {
        return;
    }

    const char *p = text;
    if (g_font.has_ttf) {
        float scale = stbtt_ScaleForPixelHeight(&g_font.font, (float)px_size);
        int baseline_y = y + (int)roundf((float)g_font.ascent * scale);
        int pen_x = x;
        unsigned base_a = (color >> 24) & 0xFFu;

        while (*p) {
            uint32_t cp = utf8_next(&p);
            if (!cp) break;
            const GlyphSlot *g = get_ttf_glyph(cp, px_size);
            if (g->alpha && g->w > 0 && g->h > 0) {
                int gx0 = pen_x + g->xoff;
                int gy0 = baseline_y + g->yoff;
                for (int r = 0; r < g->h; r++) {
                    int py = gy0 + r;
                    if (py < g_clip.y0 || py >= g_clip.y1) continue;
                    uint32_t *dst_row = row_ptr(c, py);
                    const uint8_t *src_row = g->alpha + (size_t)r * (size_t)g->w;
                    for (int col = 0; col < g->w; col++) {
                        int px = gx0 + col;
                        if (px < g_clip.x0 || px >= g_clip.x1) continue;
                        unsigned ga = src_row[col];
                        if (ga == 0u) continue;
                        unsigned a = (ga * base_a + 127u) / 255u;
                        dst_row[px] = blend_pixel(dst_row[px], color, a);
                    }
                }
            }
            pen_x += g->adv;
        }
        return;
    }

    int s = fallback_scale(px_size);
    int pen_x = x;
    int top_y = y + (px_size - s * 8) / 2;
    while (*p) {
        uint32_t cp = utf8_next(&p);
        if (!cp) break;
        if (cp == 0xB7u) cp = '.';
        if (cp < 0x20u || cp > 0x7Eu) cp = '?';
        const uint8_t *rows = FONT8X8_ASCII[cp - 0x20u];
        for (int row = 0; row < 8; row++) {
            uint8_t bits = rows[row];
            if (!bits) continue;
            for (int col = 0; col < 8; col++) {
                if (bits & (0x80u >> col)) {
                    gfx_fill_rect(c, pen_x + col * s, top_y + row * s, s, s, color);
                }
            }
        }
        pen_x += s * 8;
    }
}

void gfx_draw_text_ellipsis(
    GfxCanvas *c,
    int x,
    int y,
    int max_w,
    int px_size,
    uint32_t color,
    const char *text
) {
    if (!c || !text || !text[0] || max_w <= 0) {
        return;
    }
    if (gfx_measure_text(px_size, text) <= max_w) {
        gfx_draw_text(c, x, y, px_size, color, text);
        return;
    }

    char buf[512];
    size_t len = strlen(text);
    if (len >= sizeof(buf)) {
        len = sizeof(buf) - 1u;
    }
    memcpy(buf, text, len);
    buf[len] = '\0';

    int ell_w = gfx_measure_text(px_size, "...");
    if (ell_w >= max_w) {
        return;
    }

    while (len > 0u) {
        len--;
        while (len > 0u && (((unsigned char)buf[len] & 0xC0u) == 0x80u)) {
            len--;
        }
        buf[len] = '\0';
        if (gfx_measure_text(px_size, buf) + ell_w <= max_w) {
            break;
        }
    }

    char final_str[520];
    snprintf(final_str, sizeof(final_str), "%s...", buf);
    gfx_draw_text(c, x, y, px_size, color, final_str);
}
