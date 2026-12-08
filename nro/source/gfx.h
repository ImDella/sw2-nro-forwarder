/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#ifndef SW2_GFX_H
#define SW2_GFX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GFX_RGBA(r, g, b, a) \
    ((uint32_t)(((uint32_t)(r) & 0xFFu) | \
                (((uint32_t)(g) & 0xFFu) << 8) | \
                (((uint32_t)(b) & 0xFFu) << 16) | \
                (((uint32_t)(a) & 0xFFu) << 24)))

#define GFX_RGB(r, g, b) GFX_RGBA((r), (g), (b), 0xFFu)

typedef struct {
    uint32_t *px;
    int w;
    int h;
    int stride_bytes;
} GfxCanvas;

bool gfx_init_ttf(const void *ttf_data, size_t ttf_len);
void gfx_free(void);

void gfx_clip(int x, int y, int w, int h);
void gfx_unclip(const GfxCanvas *c);

void gfx_clear(GfxCanvas *c, uint32_t color);
void gfx_fill_rect(GfxCanvas *c, int x, int y, int w, int h, uint32_t color);
void gfx_fill_round_rect(GfxCanvas *c, int x, int y, int w, int h, int radius, uint32_t color);
void gfx_stroke_round_rect(GfxCanvas *c, int x, int y, int w, int h, int radius, float thickness, uint32_t color);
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
);
void gfx_fill_circle(GfxCanvas *c, float cx, float cy, float radius, uint32_t color);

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
);

void gfx_draw_app_logo(GfxCanvas *c, int x, int y, int size);

int gfx_measure_text(int px_size, const char *text);
void gfx_draw_text(GfxCanvas *c, int x, int y, int px_size, uint32_t color, const char *text);
void gfx_draw_text_ellipsis(
    GfxCanvas *c,
    int x,
    int y,
    int max_w,
    int px_size,
    uint32_t color,
    const char *text
);

#endif /* SW2_GFX_H */
