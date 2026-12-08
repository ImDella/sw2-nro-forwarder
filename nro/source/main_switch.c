/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include <switch.h>

#include "embedded_loader.h"
#include "gfx.h"
#include "ui.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    Framebuffer fb;
    UiState *ui;
    bool csrng_ok;
    bool time_ok;
} SwitchAppCtx;

static uint64_t switch_rng_u64(void *ctx) {
    SwitchAppCtx *app = (SwitchAppCtx *)ctx;
    uint64_t val = 0ULL;
    if (app && app->csrng_ok && R_SUCCEEDED(csrngGetRandomBytes(&val, sizeof(val)))) {
        return val;
    }
    return armGetSystemTick() ^ 0x9E3779B97F4A7C15ULL;
}

static bool switch_edit_text(
    void *ctx,
    const char *header,
    const char *initial,
    char *out,
    size_t out_cap,
    size_t max_len
) {
    (void)ctx;
    if (!out || out_cap == 0u) {
        return false;
    }

    SwkbdConfig kbd;
    if (R_FAILED(swkbdCreate(&kbd, 0))) {
        return false;
    }
    swkbdConfigMakePresetDefault(&kbd);
    if (header) {
        swkbdConfigSetHeaderText(&kbd, header);
    }
    if (initial) {
        swkbdConfigSetInitialText(&kbd, initial);
    }
    u32 cap = (u32)(max_len < (out_cap - 1u) ? max_len : (out_cap - 1u));
    if (cap > 0u) {
        swkbdConfigSetStringLenMax(&kbd, cap);
    }

    memset(out, 0, out_cap);
    Result rc = swkbdShow(&kbd, out, out_cap);
    swkbdClose(&kbd);
    return R_SUCCEEDED(rc);
}

static void switch_present_frame(void *ctx) {
    SwitchAppCtx *app = (SwitchAppCtx *)ctx;
    if (!app || !app->ui) {
        return;
    }
    u32 stride = 0u;
    uint32_t *buf = (uint32_t *)framebufferBegin(&app->fb, &stride);
    if (!buf) {
        return;
    }
    GfxCanvas canvas = {
        .px = buf,
        .w = UI_SCREEN_W,
        .h = UI_SCREEN_H,
        .stride_bytes = (int)stride
    };
    ui_render(app->ui, &canvas);
    framebufferEnd(&app->fb);
}

static bool switch_get_clock_hm(void *ctx, char out_hm[8]) {
    SwitchAppCtx *app = (SwitchAppCtx *)ctx;
    if (app && app->time_ok) {
        u64 ts = 0ULL;
        if (R_SUCCEEDED(timeGetCurrentTime(TimeType_LocalSystemClock, &ts)) && ts >= 1600000000ULL) {
            time_t tt = (time_t)ts;
            struct tm *tm_now = gmtime(&tt);
            if (tm_now != NULL) {
                snprintf(out_hm, 8u, "%02d:%02d", tm_now->tm_hour, tm_now->tm_min);
                return true;
            }
        }
    }
    snprintf(out_hm, 8u, "--:--");
    return false;
}

static uint32_t map_pad_buttons(u64 k_down, u64 k_rep) {
    uint32_t mask = 0u;
    if ((k_down | k_rep) & (HidNpadButton_Up | HidNpadButton_StickLUp))       mask |= UI_BTN_UP;
    if ((k_down | k_rep) & (HidNpadButton_Down | HidNpadButton_StickLDown))   mask |= UI_BTN_DOWN;
    if ((k_down | k_rep) & (HidNpadButton_Left | HidNpadButton_StickLLeft))   mask |= UI_BTN_LEFT;
    if ((k_down | k_rep) & (HidNpadButton_Right | HidNpadButton_StickLRight)) mask |= UI_BTN_RIGHT;
    if (k_down & HidNpadButton_A)     mask |= UI_BTN_A;
    if (k_down & HidNpadButton_B)     mask |= UI_BTN_B;
    if (k_down & HidNpadButton_X)     mask |= UI_BTN_X;
    if (k_down & HidNpadButton_Y)     mask |= UI_BTN_Y;
    if (k_down & HidNpadButton_L)     mask |= UI_BTN_L;
    if (k_down & HidNpadButton_R)     mask |= UI_BTN_R;
    if (k_down & HidNpadButton_Plus)  mask |= UI_BTN_PLUS;
    if (k_down & HidNpadButton_Minus) mask |= UI_BTN_MINUS;
    return mask;
}

int main(int argc, char **argv) {
    SwitchAppCtx app;
    memset(&app, 0, sizeof(app));

    appletLockExit();
    appletSetScreenShotPermission(AppletScreenShotPermission_Enable);

    if (R_FAILED(framebufferCreate(
            &app.fb, nwindowGetDefault(), UI_SCREEN_W, UI_SCREEN_H, PIXEL_FORMAT_RGBA_8888, 2))) {
        appletUnlockExit();
        return 1;
    }
    if (R_FAILED(framebufferMakeLinear(&app.fb))) {
        framebufferClose(&app.fb);
        appletUnlockExit();
        return 1;
    }

    bool pl_ok = R_SUCCEEDED(plInitialize(PlServiceType_User));
    if (pl_ok) {
        PlFontData font;
        if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)) &&
            font.address != NULL && font.size > 0u) {
            gfx_init_ttf(font.address, font.size);
        }
    }

    app.csrng_ok = R_SUCCEEDED(csrngInitialize());
    app.time_ok = R_SUCCEEDED(timeInitialize());

    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeAny(&pad);
    PadRepeater rep;
    padRepeaterInitialize(&rep, 20, 6);
    hidInitializeTouchScreen();

    UiPlatformCallbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.ctx = &app;
    cb.rng_u64 = switch_rng_u64;
    cb.edit_text = switch_edit_text;
    cb.present_frame = switch_present_frame;
    cb.get_clock_hm = switch_get_clock_hm;
    cb.loader_bytes = EMBEDDED_LOADER_MAIN;
    cb.loader_size = EMBEDDED_LOADER_MAIN_size;
    cb.sd_root = "sdmc:";
    cb.self_nro_path = (argc > 0 && argv && argv[0]) ? argv[0] : "";

    app.ui = ui_create(&cb);

    bool was_touching = false;
    while (appletMainLoop() && app.ui != NULL) {
        padUpdate(&pad);
        u64 k_down = padGetButtonsDown(&pad);
        u64 k_held = padGetButtons(&pad);
        padRepeaterUpdate(&rep, k_held & (HidNpadButton_Up | HidNpadButton_Down |
                                          HidNpadButton_Left | HidNpadButton_Right |
                                          HidNpadButton_StickLUp | HidNpadButton_StickLDown |
                                          HidNpadButton_StickLLeft | HidNpadButton_StickLRight));
        u64 k_rep = padRepeaterGetButtons(&rep);
        uint32_t btn_mask = map_pad_buttons(k_down, k_rep);

        HidTouchScreenState touch;
        touch.count = 0;
        bool touch_down = false;
        int touch_x = 0;
        int touch_y = 0;
        if (hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0) {
            if (!was_touching) {
                touch_down = true;
                touch_x = (int)touch.touches[0].x;
                touch_y = (int)touch.touches[0].y;
            }
            was_touching = true;
        } else {
            was_touching = false;
        }

        if (ui_handle_input(app.ui, btn_mask, touch_down, touch_x, touch_y)) {
            break;
        }

        switch_present_frame(&app);
    }

    ui_free(app.ui);
    app.ui = NULL;
    gfx_free();
    if (app.time_ok) {
        timeExit();
    }
    if (app.csrng_ok) {
        csrngExit();
    }
    if (pl_ok) {
        plExit();
    }
    framebufferClose(&app.fb);
    appletUnlockExit();
    return 0;
}
