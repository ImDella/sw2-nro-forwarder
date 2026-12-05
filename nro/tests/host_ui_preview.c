#include "embedded_loader.h"
#include "gfx.h"
#include "stb_image_write.h"
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *path;
    bool ok;
} PngCtx;

static void write_png_file_cb(void *ctx, void *data, int size) {
    PngCtx *p = (PngCtx *)ctx;
    FILE *fp = fopen(p->path, "wb");
    if (!fp) {
        p->ok = false;
        return;
    }
    size_t n = fwrite(data, 1u, (size_t)size, fp);
    int rc = fclose(fp);
    p->ok = (n == (size_t)size && rc == 0);
}

static bool host_clock(void *ctx, char out_hm[8]) {
    (void)ctx;
    snprintf(out_hm, 8u, "21:55");
    return true;
}

static void save_screenshot(UiState *ui, GfxCanvas *c, const char *png_path) {
    ui_render(ui, c);
    PngCtx pc = {png_path, false};
    int ok = stbi_write_png_to_func(write_png_file_cb, &pc, c->w, c->h, 4, c->px, c->stride_bytes);
    if (!ok || !pc.ok) {
        fprintf(stderr, "Failed writing PNG screenshot: %s\n", png_path);
        exit(1);
    }
    printf("Saved screenshot: %s\n", png_path);
}

int main(int argc, char **argv) {
    if (argc < 6) {
        fprintf(stderr, "Usage: host_ui_preview <sd_root> <out_main.png> <out_edit.png> <out_donor.png> <out_modal.png> [ttf_path]\n");
        return 2;
    }
    const char *sd_root = argv[1];
    const char *main_png = argv[2];
    const char *edit_png = argv[3];
    const char *donor_png = argv[4];
    const char *modal_png = argv[5];
    const char *ttf_path = (argc >= 7) ? argv[6] : "C:/Windows/Fonts/segoeui.ttf";

    FILE *ffp = fopen(ttf_path, "rb");
    uint8_t *ttf_buf = NULL;
    if (ffp) {
        fseek(ffp, 0, SEEK_END);
        long sz = ftell(ffp);
        fseek(ffp, 0, SEEK_SET);
        if (sz > 0 && sz < 32 * 1024 * 1024) {
            ttf_buf = (uint8_t *)malloc((size_t)sz);
            if (ttf_buf && fread(ttf_buf, 1u, (size_t)sz, ffp) == (size_t)sz) {
                gfx_init_ttf(ttf_buf, (size_t)sz);
            }
        }
        fclose(ffp);
    }

    uint32_t *fb = (uint32_t *)calloc((size_t)UI_SCREEN_W * (size_t)UI_SCREEN_H, sizeof(uint32_t));
    if (!fb) {
        free(ttf_buf);
        return 1;
    }
    GfxCanvas canvas = {
        .px = fb,
        .w = UI_SCREEN_W,
        .h = UI_SCREEN_H,
        .stride_bytes = UI_SCREEN_W * 4
    };

    UiPlatformCallbacks cb;
    memset(&cb, 0, sizeof(cb));
    cb.get_clock_hm = host_clock;
    cb.loader_bytes = EMBEDDED_LOADER_MAIN;
    cb.loader_size = EMBEDDED_LOADER_MAIN_size;
    cb.sd_root = sd_root;

    UiState *ui = ui_create(&cb);
    if (!ui) {
        free(fb);
        free(ttf_buf);
        return 1;
    }

    /* Select Checkpoint (decoded icon) and toggle Skip User Select ON for richer preview */
    ui_handle_input(ui, UI_BTN_DOWN, false, 0, 0);
    ui_handle_input(ui, UI_BTN_DOWN | UI_BTN_X, false, 0, 0);
    save_screenshot(ui, &canvas, main_png);

    /* Open R Edit / Donor / Loader modal */
    ui_handle_input(ui, UI_BTN_R, false, 0, 0);
    save_screenshot(ui, &canvas, edit_png);

    /* Open Donor Picker modal and highlight 2nd donor (SeedSwap host.ini label) */
    ui_handle_input(ui, UI_BTN_A, false, 0, 0);
    ui_handle_input(ui, UI_BTN_DOWN, false, 0, 0);
    save_screenshot(ui, &canvas, donor_png);

    /* Select highlighted donor and build NSP */
    ui_handle_input(ui, UI_BTN_A, false, 0, 0);
    ui_handle_input(ui, UI_BTN_A, false, 0, 0);
    save_screenshot(ui, &canvas, modal_png);

    ui_free(ui);
    gfx_free();
    free(fb);
    free(ttf_buf);
    return 0;
}
