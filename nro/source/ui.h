/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#ifndef SW2_UI_H
#define SW2_UI_H

#include "gfx.h"
#include "nro_scan.h"
#include "nsp_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UI_SCREEN_W 1280
#define UI_SCREEN_H 720

enum {
    UI_BTN_UP    = 1u << 0,
    UI_BTN_DOWN  = 1u << 1,
    UI_BTN_LEFT  = 1u << 2,
    UI_BTN_RIGHT = 1u << 3,
    UI_BTN_A     = 1u << 4,
    UI_BTN_B     = 1u << 5,
    UI_BTN_X     = 1u << 6,
    UI_BTN_Y     = 1u << 7,
    UI_BTN_L     = 1u << 8,
    UI_BTN_R     = 1u << 9,
    UI_BTN_PLUS  = 1u << 10,
    UI_BTN_MINUS = 1u << 11
};

typedef struct {
    void *ctx;
    uint64_t (*rng_u64)(void *ctx);
    bool (*edit_text)(
        void *ctx,
        const char *header,
        const char *initial,
        char *out,
        size_t out_cap,
        size_t max_len
    );
    void (*present_frame)(void *ctx);
    bool (*get_clock_hm)(void *ctx, char out_hm[8]);
    const uint8_t *loader_bytes;
    size_t loader_size;
    const char *sd_root;
    const char *self_nro_path;
} UiPlatformCallbacks;

typedef struct UiState UiState;

UiState *ui_create(const UiPlatformCallbacks *cb);
void ui_free(UiState *ui);

void ui_rescan(UiState *ui);
bool ui_handle_input(UiState *ui, uint32_t buttons_down, bool touch_down, int touch_x, int touch_y);
void ui_render(UiState *ui, GfxCanvas *c);

#endif /* SW2_UI_H */
