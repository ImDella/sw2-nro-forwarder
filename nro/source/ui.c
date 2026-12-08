/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include "ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Switch 2 Obsidian Dark palette (matching gui.py) */
#define COL_BG           GFX_RGB(13, 16, 23)
#define COL_SURFACE      GFX_RGB(21, 26, 36)
#define COL_SURFACE_ALT  GFX_RGB(28, 35, 49)
#define COL_INPUT_BG     GFX_RGB(14, 19, 27)
#define COL_BORDER       GFX_RGB(36, 45, 62)
#define COL_BORDER_STR   GFX_RGB(51, 65, 92)
#define COL_DIVIDER      GFX_RGB(30, 38, 54)

#define COL_TEXT         GFX_RGB(241, 245, 251)
#define COL_MUTED        GFX_RGB(148, 163, 184)
#define COL_DIM          GFX_RGB(100, 116, 139)

#define COL_ACCENT       GFX_RGB(41, 151, 255)
#define COL_CYAN         GFX_RGB(56, 189, 248)
#define COL_CORAL        GFX_RGB(255, 83, 100)
#define COL_WHITE        GFX_RGB(255, 255, 255)

#define COL_SUCCESS      GFX_RGB(34, 197, 94)
#define COL_SUCCESS_TXT  GFX_RGB(134, 239, 172)
#define COL_SUCCESS_BG   GFX_RGB(18, 43, 33)
#define COL_WARN         GFX_RGB(245, 158, 11)
#define COL_WARN_TXT     GFX_RGB(252, 211, 77)
#define COL_WARN_BG      GFX_RGB(44, 34, 17)
#define COL_ERROR        GFX_RGB(248, 113, 113)
#define COL_ERROR_TXT    GFX_RGB(254, 202, 202)
#define COL_ERROR_BG     GFX_RGB(45, 22, 27)

#define VISIBLE_ROWS 6

typedef enum {
    UI_MODAL_NONE       = 0,
    UI_MODAL_BUILD      = 1,
    UI_MODAL_EDIT       = 2,
    UI_MODAL_DONOR_PICK = 3
} UiModalKind;

typedef struct {
    int x;
    int y;
    int w;
    int h;
} UiRect;

struct UiState {
    UiPlatformCallbacks cb;
    NroAppList apps;
    size_t selected;
    size_t scroll;

    char edit_name[512];
    char edit_author[256];
    char edit_version[16];
    char edit_tid[32];
    bool skip_user_select;
    bool return_to_menu;

    bool has_donor;
    char donor_fs_path[512];
    char donor_disp_path[512];
    char donor_label[96];
    NspNpdmInfo donor_info;

    bool has_stock_loader;
    char stock_loader_fs_path[512];
    bool use_stock_loader;

    char seedswap_nsp_dir[512];
    char seedswap_disp_dir[512];

    /* Selected app icon cache (never leaked across selections) */
    uint8_t preview_rgba[NSP_ICON_RGBA_BYTES];
    uint8_t *cached_raw_icon;
    size_t cached_raw_icon_len;
    size_t cached_icon_idx;
    bool icon_valid;

    uint64_t rng_state;

    UiModalKind modal;
    int build_pct;
    char build_stage[128];
    bool build_finished;
    bool build_success;
    char build_msg[600];
    char build_out_disp[768];
    size_t build_bytes;

    int edit_cursor;
    NroDonorEntry donors[24];
    size_t donor_count;
    size_t donor_cursor;
    size_t donor_scroll;
    bool donor_pick_from_startup;
};

static void trim_ascii_whitespace(char *s) {
    if (!s || !s[0]) {
        return;
    }
    char *start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') {
        start++;
    }
    size_t len = strlen(start);
    while (len > 0u &&
           (start[len - 1u] == ' ' || start[len - 1u] == '\t' ||
            start[len - 1u] == '\r' || start[len - 1u] == '\n')) {
        len--;
    }
    if (start != s && len > 0u) {
        memmove(s, start, len);
    }
    s[len] = '\0';
}

static bool hit_rect(const UiRect *r, int x, int y) {
    return x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h;
}

static uint64_t ui_rng_u64(void *ctx) {
    UiState *ui = (UiState *)ctx;
    if (ui->cb.rng_u64) {
        return ui->cb.rng_u64(ui->cb.ctx);
    }
    uint64_t z = (ui->rng_state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static void format_size(uint64_t bytes, char *out, size_t cap) {
    if (bytes < 1024ULL) {
        snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024ULL * 1024ULL) {
        snprintf(out, cap, "%.0f KB", (double)bytes / 1024.0);
    } else {
        snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
}

static void randomize_title_id(UiState *ui) {
    char hex[32];
    const NspNpdmInfo *donor = ui->has_donor ? &ui->donor_info : NULL;
    if (nsp_random_title_id(donor, ui_rng_u64, ui, NULL, hex, sizeof(hex), NULL, 0)) {
        snprintf(ui->edit_tid, sizeof(ui->edit_tid), "%s", hex);
    } else {
        snprintf(ui->edit_tid, sizeof(ui->edit_tid), "0400F00000000000");
    }
}

static void make_display_path(const char *sd_root, const char *fs_path, char *out, size_t cap) {
    if (!fs_path || !fs_path[0]) {
        snprintf(out, cap, "(none)");
        return;
    }
    char root_buf[512];
    const char *raw_root = (sd_root && sd_root[0]) ? sd_root : "sdmc:";
    snprintf(root_buf, sizeof(root_buf), "%s", raw_root);
    for (char *p = root_buf; *p; p++) {
        if (*p == '\\') *p = '/';
    }
    size_t rlen = strlen(root_buf);
    while (rlen > 1u && root_buf[rlen - 1u] == '/') {
        root_buf[--rlen] = '\0';
    }
    if (strncmp(fs_path, root_buf, rlen) == 0 && fs_path[rlen] == '/') {
        snprintf(out, cap, "sdmc:%s", fs_path + rlen);
    } else {
        snprintf(out, cap, "%s", fs_path);
    }
}

static void compute_output_paths(
    const UiState *ui,
    char *out_fs_opt,
    size_t fs_cap,
    char *out_disp_opt,
    size_t disp_cap
) {
    char slug[128];
    const char *base_name = (ui->edit_name[0] != '\0') ? ui->edit_name : "forwarder";
    nro_sanitize_filename(base_name, slug, sizeof(slug));

    if (out_fs_opt && fs_cap > 0u) {
        snprintf(out_fs_opt, fs_cap, "%s/%s_sw2.nsp", ui->seedswap_nsp_dir, slug);
    }
    if (out_disp_opt && disp_cap > 0u) {
        snprintf(out_disp_opt, disp_cap, "%s/%s_sw2.nsp", ui->seedswap_disp_dir, slug);
    }
}

static void sync_selection_cache(UiState *ui, bool randomize_tid) {
    if (ui->apps.count == 0u) {
        free(ui->cached_raw_icon);
        ui->cached_raw_icon = NULL;
        ui->cached_raw_icon_len = 0u;
        ui->cached_icon_idx = (size_t)-1;
        ui->icon_valid = true;
        nsp_render_icon_preview_rgba(NULL, 0u, ui->preview_rgba, NULL, 0);
        snprintf(ui->edit_name, sizeof(ui->edit_name), "No .nro Found");
        snprintf(ui->edit_author, sizeof(ui->edit_author), "Homebrew");
        snprintf(ui->edit_version, sizeof(ui->edit_version), "1.0.0");
        if (randomize_tid) {
            randomize_title_id(ui);
        }
        return;
    }

    if (ui->selected >= ui->apps.count) {
        ui->selected = ui->apps.count - 1u;
    }
    const NroAppEntry *app = &ui->apps.items[ui->selected];

    if (!ui->icon_valid || ui->cached_icon_idx != ui->selected) {
        memcpy(ui->edit_name, app->name, sizeof(ui->edit_name));
        memcpy(ui->edit_author, app->author, sizeof(ui->edit_author));
        memcpy(ui->edit_version, app->version, sizeof(ui->edit_version));
        if (randomize_tid) {
            randomize_title_id(ui);
        }

        free(ui->cached_raw_icon);
        ui->cached_raw_icon = NULL;
        ui->cached_raw_icon_len = 0u;

        NspNroMeta dummy_meta;
        if (nsp_parse_nro_file(
                app->fs_path, app->display_path, &dummy_meta,
                &ui->cached_raw_icon, &ui->cached_raw_icon_len, NULL, 0) &&
            ui->cached_raw_icon && ui->cached_raw_icon_len > 0u) {
            if (!nsp_render_icon_preview_rgba(
                    ui->cached_raw_icon, ui->cached_raw_icon_len,
                    ui->preview_rgba, NULL, 0)) {
                free(ui->cached_raw_icon);
                ui->cached_raw_icon = NULL;
                ui->cached_raw_icon_len = 0u;
                nsp_render_icon_preview_rgba(NULL, 0u, ui->preview_rgba, NULL, 0);
            }
        } else {
            nsp_render_icon_preview_rgba(NULL, 0u, ui->preview_rgba, NULL, 0);
        }
        ui->cached_icon_idx = ui->selected;
        ui->icon_valid = true;
    }

    if (ui->selected < ui->scroll) {
        ui->scroll = ui->selected;
    } else if (ui->selected >= ui->scroll + VISIBLE_ROWS) {
        ui->scroll = ui->selected - VISIBLE_ROWS + 1u;
    }
}

static void apply_selected_donor(UiState *ui, const NroDonorEntry *d) {
    ui->has_donor = true;
    snprintf(ui->donor_fs_path, sizeof(ui->donor_fs_path), "%s", d->fs_path);
    make_display_path(ui->cb.sd_root, d->fs_path, ui->donor_disp_path, sizeof(ui->donor_disp_path));
    snprintf(ui->donor_label, sizeof(ui->donor_label), "%s", d->label);
    ui->donor_info = d->info;
}

static bool paths_eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + 32) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + 32) : *b;
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

void ui_rescan(UiState *ui) {
    if (!ui) {
        return;
    }
    nro_detect_seedswap_nsp_dir(ui->cb.sd_root, ui->seedswap_nsp_dir, sizeof(ui->seedswap_nsp_dir));
    make_display_path(ui->cb.sd_root, ui->seedswap_nsp_dir, ui->seedswap_disp_dir, sizeof(ui->seedswap_disp_dir));

    ui->has_stock_loader = nro_detect_stock_loader(
        ui->cb.sd_root, ui->stock_loader_fs_path, sizeof(ui->stock_loader_fs_path)
    );
    if (!ui->has_stock_loader) {
        ui->use_stock_loader = false;
    }

    ui->donor_count = nro_scan_donor_candidates(ui->cb.sd_root, ui->cb.self_nro_path, ui->donors, 24u);
    ui->donor_cursor = 0u;
    ui->donor_scroll = 0u;
    ui->donor_pick_from_startup = false;

    if (ui->donor_count == 0u) {
        ui->has_donor = false;
        ui->donor_fs_path[0] = '\0';
        ui->donor_label[0] = '\0';
        snprintf(ui->donor_disp_path, sizeof(ui->donor_disp_path), "Missing");
    } else {
        /* Explicit local main.npdm takes automatic priority; multiple SeedSwap hosts prompt picker */
        char self_npdm[512];
        self_npdm[0] = '\0';
        if (ui->cb.self_nro_path && ui->cb.self_nro_path[0]) {
            snprintf(self_npdm, sizeof(self_npdm), "%s", ui->cb.self_nro_path);
            for (char *p = self_npdm; *p; p++) {
                if (*p == '\\') *p = '/';
            }
            char *sl = strrchr(self_npdm, '/');
            if (sl && (size_t)(sl - self_npdm) + 12u < sizeof(self_npdm)) {
                memcpy(sl + 1, "main.npdm", 10u);
            } else {
                self_npdm[0] = '\0';
            }
        }

        int explicit_idx = -1;
        for (size_t i = 0; i < ui->donor_count; i++) {
            if ((self_npdm[0] != '\0' && paths_eq_ci(ui->donors[i].fs_path, self_npdm)) ||
                paths_eq_ci(ui->donors[i].display_path, "/switch/sw2-nro-forwarder/main.npdm")) {
                explicit_idx = (int)i;
                break;
            }
        }

        if (explicit_idx >= 0) {
            apply_selected_donor(ui, &ui->donors[explicit_idx]);
        } else {
            apply_selected_donor(ui, &ui->donors[0]);
            if (ui->donor_count >= 2u) {
                ui->modal = UI_MODAL_DONOR_PICK;
                ui->donor_pick_from_startup = true;
            }
        }
    }

    nro_scan_apps(ui->cb.sd_root, ui->cb.self_nro_path, &ui->apps);
    ui->selected = 0u;
    ui->scroll = 0u;
    ui->icon_valid = false;
    ui->cached_icon_idx = (size_t)-1;
    sync_selection_cache(ui, true);
}

UiState *ui_create(const UiPlatformCallbacks *cb) {
    UiState *ui = (UiState *)calloc(1u, sizeof(UiState));
    if (!ui) {
        return NULL;
    }
    if (cb) {
        ui->cb = *cb;
    }
    if (!ui->cb.sd_root || !ui->cb.sd_root[0]) {
        ui->cb.sd_root = "sdmc:";
    }
    ui->rng_state = 0x4A7E8B1C9D2F0135ULL;
    ui->cached_icon_idx = (size_t)-1;
    ui_rescan(ui);
    return ui;
}

void ui_free(UiState *ui) {
    if (!ui) {
        return;
    }
    free(ui->cached_raw_icon);
    ui->cached_raw_icon = NULL;
    nro_app_list_free(&ui->apps);
    free(ui);
}

static void build_progress_cb(void *ctx, int pct, const char *stage) {
    UiState *ui = (UiState *)ctx;
    ui->build_pct = pct;
    snprintf(ui->build_stage, sizeof(ui->build_stage), "%s", stage ? stage : "");
    if (ui->cb.present_frame) {
        ui->cb.present_frame(ui->cb.ctx);
    }
}

static bool load_stock_loader_bytes(const char *path, uint8_t **out_buf, size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0u;
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long fsz = ftell(fp);
    if (fsz < 0x100 || fsz > (long)(4u * 1024u * 1024u) || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }
    size_t sz = (size_t)fsz;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        fclose(fp);
        return false;
    }
    bool ok = fread(buf, 1u, sz, fp) == sz;
    fclose(fp);
    if (!ok) {
        free(buf);
        return false;
    }
    *out_buf = buf;
    *out_len = sz;
    return true;
}

static void start_build(UiState *ui) {
    ui->modal = UI_MODAL_BUILD;
    ui->build_finished = true;
    ui->build_success = false;
    ui->build_pct = 0;
    ui->build_bytes = 0u;
    ui->build_out_disp[0] = '\0';

    if (!ui->has_donor) {
        snprintf(ui->build_stage, sizeof(ui->build_stage), "Donor main.npdm Missing");
        snprintf(
            ui->build_msg,
            sizeof(ui->build_msg),
            "Copy a Switch 2 donor main.npdm to SD:/switch/sw2-nro-forwarder/main.npdm or set up a Switch 2 host in SeedSwap."
        );
        return;
    }
    if (ui->apps.count == 0u) {
        snprintf(ui->build_stage, sizeof(ui->build_stage), "No Homebrew Found");
        snprintf(ui->build_msg, sizeof(ui->build_msg), "No .nro apps found in SD:/hbmenu.nro or SD:/switch/.");
        return;
    }

    const uint8_t *loader_ptr = ui->cb.loader_bytes;
    size_t loader_len = ui->cb.loader_size;
    uint8_t *stock_buf = NULL;
    size_t stock_len = 0u;
    if (ui->use_stock_loader && ui->has_stock_loader) {
        if (!load_stock_loader_bytes(ui->stock_loader_fs_path, &stock_buf, &stock_len)) {
            snprintf(ui->build_stage, sizeof(ui->build_stage), "Loader Error");
            snprintf(ui->build_msg, sizeof(ui->build_msg), "Could not read SD:/kaihen/bin/game/main.");
            return;
        }
        loader_ptr = stock_buf;
        loader_len = stock_len;
    }

    if (!loader_ptr || loader_len == 0u) {
        free(stock_buf);
        snprintf(ui->build_stage, sizeof(ui->build_stage), "Build Error");
        snprintf(ui->build_msg, sizeof(ui->build_msg), "Forwarder loader binary is missing.");
        return;
    }

    const NroAppEntry *app = &ui->apps.items[ui->selected];
    if (!nro_mkdir_p(ui->seedswap_nsp_dir)) {
        free(stock_buf);
        snprintf(ui->build_stage, sizeof(ui->build_stage), "Storage Error");
        snprintf(ui->build_msg, sizeof(ui->build_msg), "Failed creating output folder '%s'.", ui->seedswap_disp_dir);
        return;
    }

    char out_fs[768];
    char out_disp[768];
    compute_output_paths(ui, out_fs, sizeof(out_fs), out_disp, sizeof(out_disp));

    ui->build_finished = false;
    ui->build_pct = 5;
    snprintf(ui->build_stage, sizeof(ui->build_stage), "Starting NSP build...");
    if (ui->cb.present_frame) {
        ui->cb.present_frame(ui->cb.ctx);
    }

    NspBuildConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.loader_bytes = loader_ptr;
    cfg.loader_size = loader_len;
    cfg.npdm_path = ui->donor_fs_path;
    cfg.out_path = out_fs;
    cfg.name = ui->edit_name;
    cfg.author = ui->edit_author;
    cfg.version = ui->edit_version;
    cfg.title_id_hex = ui->edit_tid;
    cfg.icon_bytes = ui->cached_raw_icon;
    cfg.icon_size = ui->cached_raw_icon_len;
    cfg.nro_path = app->sd_path;
    cfg.nro_argv = "";
    cfg.return_to_menu = ui->return_to_menu;
    cfg.no_user_select = ui->skip_user_select;
    cfg.verify = true;
    cfg.progress_cb = build_progress_cb;
    cfg.progress_ctx = ui;

    char err[512];
    size_t written = 0u;
    bool ok = nsp_build_to_file(&cfg, &written, err, sizeof(err));
    free(stock_buf);

    ui->build_finished = true;
    ui->build_success = ok;
    if (ok) {
        ui->build_pct = 100;
        ui->build_bytes = written;
        snprintf(ui->build_stage, sizeof(ui->build_stage), "Build & SHA-256 Verification Passed");
        snprintf(ui->build_out_disp, sizeof(ui->build_out_disp), "%s", out_disp);
        snprintf(ui->build_msg, sizeof(ui->build_msg), "Open SeedSwap -> HOME -> Add a game to HOME -> Press A (System Memory)");
    } else {
        ui->build_pct = 100;
        snprintf(ui->build_stage, sizeof(ui->build_stage), "Build Failed");
        snprintf(ui->build_msg, sizeof(ui->build_msg), "%s", err);
    }
}

static void sync_donor_picker_scroll(UiState *ui) {
    if (ui->donor_cursor < ui->donor_scroll) {
        ui->donor_scroll = ui->donor_cursor;
    } else if (ui->donor_cursor >= ui->donor_scroll + 5u) {
        ui->donor_scroll = ui->donor_cursor - 4u;
    }
}

static void execute_edit_item(UiState *ui) {
    switch (ui->edit_cursor) {
        case 0: {
            ui->donor_count = nro_scan_donor_candidates(ui->cb.sd_root, ui->cb.self_nro_path, ui->donors, 24u);
            ui->donor_cursor = 0u;
            for (size_t i = 0; i < ui->donor_count; i++) {
                if (paths_eq_ci(ui->donors[i].fs_path, ui->donor_fs_path)) {
                    ui->donor_cursor = i;
                    break;
                }
            }
            ui->donor_scroll = 0u;
            sync_donor_picker_scroll(ui);
            ui->donor_pick_from_startup = false;
            ui->modal = UI_MODAL_DONOR_PICK;
            break;
        }
        case 1: {
            if (ui->has_stock_loader) {
                ui->use_stock_loader = !ui->use_stock_loader;
            }
            break;
        }
        case 2: {
            if (ui->cb.edit_text) {
                char buf[512];
                if (ui->cb.edit_text(ui->cb.ctx, "Tile Name (HOME Menu)", ui->edit_name, buf, sizeof(buf), 120u)) {
                    trim_ascii_whitespace(buf);
                    if (buf[0] != '\0') {
                        snprintf(ui->edit_name, sizeof(ui->edit_name), "%s", buf);
                    }
                }
            }
            break;
        }
        case 3: {
            if (ui->cb.edit_text) {
                char buf[256];
                if (ui->cb.edit_text(ui->cb.ctx, "Publisher / Author", ui->edit_author, buf, sizeof(buf), 80u)) {
                    trim_ascii_whitespace(buf);
                    if (buf[0] != '\0') {
                        snprintf(ui->edit_author, sizeof(ui->edit_author), "%s", buf);
                    }
                }
            }
            break;
        }
        case 4: {
            if (ui->cb.edit_text) {
                char buf[32];
                if (ui->cb.edit_text(ui->cb.ctx, "Title ID (16 hex chars, 04...000)", ui->edit_tid, buf, sizeof(buf), 18u)) {
                    uint64_t tid = 0ULL;
                    if (nsp_parse_title_id(buf, &tid, NULL, 0)) {
                        snprintf(ui->edit_tid, sizeof(ui->edit_tid), "%016llX", (unsigned long long)tid);
                    }
                }
            }
            break;
        }
        case 5: {
            ui->modal = UI_MODAL_NONE;
            ui_rescan(ui);
            break;
        }
        default:
            break;
    }
}

/* Shared geometry helpers (used by both renderer and touch hit testing) */
static const UiRect R_OPT_USER   = {612, 348, 620, 48};
static const UiRect R_OPT_RETURN = {612, 404, 620, 48};
static const UiRect R_OPT_EDIT   = {612, 460, 620, 48};

static const UiRect R_FOOT_BUILD  = {28,  662, 168, 40};
static const UiRect R_FOOT_NEWID  = {208, 662, 134, 40};
static const UiRect R_FOOT_USER   = {354, 662, 166, 40};
static const UiRect R_FOOT_RETURN = {532, 662, 132, 40};
static const UiRect R_FOOT_EDIT   = {676, 662, 178, 40};
static const UiRect R_FOOT_EXIT   = {1132, 662, 120, 40};

static const UiRect R_MODAL_BOX   = {290, 145, 700, 420};
static const UiRect R_MODAL_BTN   = {826, 498, 136, 42};

bool ui_handle_input(UiState *ui, uint32_t buttons_down, bool touch_down, int touch_x, int touch_y) {
    if (!ui) {
        return false;
    }

    if (ui->modal == UI_MODAL_BUILD) {
        if (ui->build_finished &&
            ((buttons_down & (UI_BTN_A | UI_BTN_B)) ||
             (touch_down && (hit_rect(&R_MODAL_BTN, touch_x, touch_y) || !hit_rect(&R_MODAL_BOX, touch_x, touch_y))))) {
            ui->modal = UI_MODAL_NONE;
        }
        return false;
    }

    if (ui->modal == UI_MODAL_EDIT) {
        if ((buttons_down & UI_BTN_B) || (touch_down && !hit_rect(&R_MODAL_BOX, touch_x, touch_y))) {
            ui->modal = UI_MODAL_NONE;
            return false;
        }
        if (buttons_down & UI_BTN_UP) {
            ui->edit_cursor = (ui->edit_cursor + 5) % 6;
        }
        if (buttons_down & UI_BTN_DOWN) {
            ui->edit_cursor = (ui->edit_cursor + 1) % 6;
        }
        if (buttons_down & UI_BTN_A) {
            execute_edit_item(ui);
        }
        if (touch_down) {
            for (int i = 0; i < 6; i++) {
                UiRect rr = {314, 212 + i * 48, 652, 42};
                if (hit_rect(&rr, touch_x, touch_y)) {
                    ui->edit_cursor = i;
                    execute_edit_item(ui);
                    break;
                }
            }
        }
        return false;
    }

    if (ui->modal == UI_MODAL_DONOR_PICK) {
        if ((buttons_down & UI_BTN_B) || (touch_down && !hit_rect(&R_MODAL_BOX, touch_x, touch_y))) {
            ui->modal = ui->donor_pick_from_startup ? UI_MODAL_NONE : UI_MODAL_EDIT;
            return false;
        }
        if (ui->donor_count > 0u) {
            if (buttons_down & UI_BTN_UP) {
                ui->donor_cursor = (ui->donor_cursor == 0u) ? (ui->donor_count - 1u) : (ui->donor_cursor - 1u);
                sync_donor_picker_scroll(ui);
            }
            if (buttons_down & UI_BTN_DOWN) {
                ui->donor_cursor = (ui->donor_cursor + 1u) % ui->donor_count;
                sync_donor_picker_scroll(ui);
            }
            bool pick = (buttons_down & UI_BTN_A) != 0u;
            if (touch_down) {
                size_t shown = (ui->donor_count - ui->donor_scroll) < 5u ? (ui->donor_count - ui->donor_scroll) : 5u;
                for (size_t row = 0; row < shown; row++) {
                    UiRect rr = {314, 218 + (int)row * 52, 642, 46};
                    if (hit_rect(&rr, touch_x, touch_y)) {
                        ui->donor_cursor = ui->donor_scroll + row;
                        pick = true;
                        break;
                    }
                }
            }
            if (pick) {
                apply_selected_donor(ui, &ui->donors[ui->donor_cursor]);
                randomize_title_id(ui);
                ui->modal = UI_MODAL_NONE;
            }
        }
        return false;
    }

    /* Main Screen Input */
    if (buttons_down & UI_BTN_PLUS) {
        return true;
    }
    if (ui->apps.count > 0u) {
        if (buttons_down & UI_BTN_UP) {
            ui->selected = (ui->selected == 0u) ? (ui->apps.count - 1u) : (ui->selected - 1u);
            sync_selection_cache(ui, true);
        }
        if (buttons_down & UI_BTN_DOWN) {
            ui->selected = (ui->selected + 1u) % ui->apps.count;
            sync_selection_cache(ui, true);
        }
    }
    if (buttons_down & UI_BTN_Y) {
        randomize_title_id(ui);
    }
    if (buttons_down & UI_BTN_X) {
        ui->skip_user_select = !ui->skip_user_select;
    }
    if (buttons_down & UI_BTN_L) {
        ui->return_to_menu = !ui->return_to_menu;
    }
    if (buttons_down & UI_BTN_R) {
        ui->edit_cursor = 0;
        ui->modal = UI_MODAL_EDIT;
    }
    if (buttons_down & UI_BTN_A) {
        start_build(ui);
    }

    if (touch_down) {
        if (hit_rect(&R_FOOT_EXIT, touch_x, touch_y)) {
            return true;
        }
        if (hit_rect(&R_FOOT_BUILD, touch_x, touch_y)) {
            start_build(ui);
            return false;
        }
        if (hit_rect(&R_FOOT_NEWID, touch_x, touch_y)) {
            randomize_title_id(ui);
            return false;
        }
        if (hit_rect(&R_FOOT_USER, touch_x, touch_y) || hit_rect(&R_OPT_USER, touch_x, touch_y)) {
            ui->skip_user_select = !ui->skip_user_select;
            return false;
        }
        if (hit_rect(&R_FOOT_RETURN, touch_x, touch_y) || hit_rect(&R_OPT_RETURN, touch_x, touch_y)) {
            ui->return_to_menu = !ui->return_to_menu;
            return false;
        }
        if (hit_rect(&R_FOOT_EDIT, touch_x, touch_y) || hit_rect(&R_OPT_EDIT, touch_x, touch_y)) {
            ui->edit_cursor = 0;
            ui->modal = UI_MODAL_EDIT;
            return false;
        }

        for (size_t row = 0; row < VISIBLE_ROWS; row++) {
            size_t idx = ui->scroll + row;
            if (idx >= ui->apps.count) {
                break;
            }
            UiRect rr = {28, 122 + (int)row * 82, 526, 74};
            if (hit_rect(&rr, touch_x, touch_y)) {
                if (idx == ui->selected) {
                    start_build(ui);
                } else {
                    ui->selected = idx;
                    sync_selection_cache(ui, true);
                }
                break;
            }
        }
    }

    return false;
}

/* -------------------------------------------------------------------------- */
/* Drawing Helpers                                                            */
/* -------------------------------------------------------------------------- */

static void draw_button_badge(GfxCanvas *c, int cx, int cy, int r, const char *label, uint32_t bg, uint32_t fg) {
    gfx_fill_circle(c, (float)cx, (float)cy, (float)r, bg);
    int px = (r * 13) / 10;
    int tw = gfx_measure_text(px, label);
    gfx_draw_text(c, cx - tw / 2, cy - (px * 11) / 20, px, fg, label);
}

static void draw_toggle_pill(GfxCanvas *c, int right_x, int cy, bool on) {
    int pw = 60;
    int ph = 26;
    int px = right_x - pw;
    int py = cy - ph / 2;
    uint32_t bg = on ? COL_SUCCESS_BG : COL_SURFACE_ALT;
    uint32_t border = on ? COL_SUCCESS : COL_BORDER_STR;
    uint32_t txt_c = on ? COL_SUCCESS : COL_MUTED;
    const char *lbl = on ? "ON" : "OFF";

    gfx_fill_round_rect(c, px, py, pw, ph, ph / 2, bg);
    gfx_stroke_round_rect(c, px, py, pw, ph, ph / 2, 1.0f, border);
    int tw = gfx_measure_text(14, lbl);
    gfx_draw_text(c, px + (pw - tw) / 2, py + 5, 14, txt_c, lbl);
}

static void draw_footer_pill(
    GfxCanvas *c,
    const UiRect *r,
    const char *btn_lbl,
    const char *text,
    bool primary
) {
    uint32_t bg = primary ? COL_ACCENT : COL_SURFACE_ALT;
    uint32_t border = primary ? COL_CYAN : COL_BORDER_STR;
    uint32_t b_bg = primary ? COL_WHITE : GFX_RGB(18, 24, 34);
    uint32_t b_fg = primary ? COL_ACCENT : COL_CYAN;
    uint32_t t_fg = primary ? COL_WHITE : COL_TEXT;

    gfx_fill_round_rect(c, r->x, r->y, r->w, r->h, r->h / 2, bg);
    gfx_stroke_round_rect(c, r->x, r->y, r->w, r->h, r->h / 2, 1.0f, border);

    int cy = r->y + r->h / 2;
    draw_button_badge(c, r->x + 22, cy, 12, btn_lbl, b_bg, b_fg);
    gfx_draw_text(c, r->x + 42, r->y + 10, 16, t_fg, text);
}

static void render_modal(UiState *ui, GfxCanvas *c) {
    gfx_fill_rect(c, 0, 0, UI_SCREEN_W, UI_SCREEN_H, GFX_RGBA(7, 9, 14, 215));
    gfx_fill_round_rect(c, R_MODAL_BOX.x, R_MODAL_BOX.y, R_MODAL_BOX.w, R_MODAL_BOX.h, 16, COL_SURFACE);
    gfx_stroke_round_rect(c, R_MODAL_BOX.x, R_MODAL_BOX.y, R_MODAL_BOX.w, R_MODAL_BOX.h, 16, 1.5f, COL_BORDER_STR);

    int x = R_MODAL_BOX.x + 28;
    int w = R_MODAL_BOX.w - 56;
    int y = R_MODAL_BOX.y + 24;

    if (ui->modal == UI_MODAL_BUILD) {
        gfx_draw_text_ellipsis(c, x, y, w - 70, 22, COL_TEXT, "Building Switch 2 NSP");
        char pct_buf[16];
        snprintf(pct_buf, sizeof(pct_buf), "%d%%", ui->build_pct);
        int pw = gfx_measure_text(18, pct_buf);
        gfx_draw_text(c, x + w - pw, y + 3, 18, ui->build_success ? COL_SUCCESS : COL_CYAN, pct_buf);

        /* Progress track */
        int bar_y = y + 48;
        gfx_fill_round_rect(c, x, bar_y, w, 16, 8, COL_INPUT_BG);
        gfx_stroke_round_rect(c, x, bar_y, w, 16, 8, 1.0f, COL_BORDER);
        if (ui->build_pct > 0) {
            int fill_w = (w * ui->build_pct) / 100;
            if (fill_w < 16) fill_w = 16;
            uint32_t bar_col = ui->build_finished ? (ui->build_success ? COL_SUCCESS : COL_ERROR) : COL_CYAN;
            gfx_fill_round_rect(c, x, bar_y, fill_w, 16, 8, bar_col);
        }

        gfx_draw_text_ellipsis(
            c, x, bar_y + 32, w, 17,
            ui->build_finished ? (ui->build_success ? COL_SUCCESS : COL_ERROR) : COL_MUTED,
            ui->build_stage
        );

        if (ui->build_finished) {
            uint32_t box_bg = ui->build_success ? COL_SUCCESS_BG : COL_ERROR_BG;
            uint32_t box_bd = ui->build_success ? COL_SUCCESS : COL_ERROR;
            gfx_fill_round_rect(c, x, bar_y + 74, w, 170, 12, box_bg);
            gfx_stroke_round_rect(c, x, bar_y + 74, w, 170, 12, 1.0f, box_bd);

            if (ui->build_success) {
                char sz_s[32];
                format_size(ui->build_bytes, sz_s, sizeof(sz_s));
                char line1[840];
                snprintf(line1, sizeof(line1), "Saved (%s): %s", sz_s, ui->build_out_disp);
                gfx_draw_text_ellipsis(c, x + 16, bar_y + 98, w - 32, 17, COL_SUCCESS_TXT, line1);
                gfx_draw_text_ellipsis(c, x + 16, bar_y + 138, w - 32, 16, COL_TEXT, "Next steps on Switch 2:");
                gfx_draw_text_ellipsis(c, x + 16, bar_y + 168, w - 32, 16, COL_MUTED, ui->build_msg);
            } else {
                gfx_draw_text_ellipsis(c, x + 16, bar_y + 102, w - 32, 17, COL_ERROR_TXT, ui->build_msg);
                gfx_draw_text_ellipsis(
                    c, x + 16, bar_y + 144, w - 32, 15, COL_MUTED,
                    "Verify donor main.npdm and SD card free space, then retry."
                );
            }

            gfx_fill_round_rect(
                c, R_MODAL_BTN.x, R_MODAL_BTN.y, R_MODAL_BTN.w, R_MODAL_BTN.h, 21,
                ui->build_success ? COL_SUCCESS : COL_SURFACE_ALT
            );
            draw_button_badge(
                c, R_MODAL_BTN.x + 26, R_MODAL_BTN.y + 21, 12, "B",
                ui->build_success ? COL_WHITE : COL_BORDER_STR,
                ui->build_success ? COL_SUCCESS : COL_TEXT
            );
            gfx_draw_text(
                c, R_MODAL_BTN.x + 48, R_MODAL_BTN.y + 10, 17,
                ui->build_success ? GFX_RGB(7, 25, 14) : COL_TEXT, "Done"
            );
        }
        return;
    }

    if (ui->modal == UI_MODAL_EDIT) {
        gfx_draw_text(c, x, y, 22, COL_TEXT, "Donor, Loader & App Options");
        const char *labels[6] = {
            "Select Donor main.npdm",
            "Forwarder Loader",
            "Edit Tile Name",
            "Edit Author / Publisher",
            "Edit Title ID (04...000)",
            "Rescan SD (.nro & main.npdm)"
        };
        char vals[6][640];
        if (ui->has_donor && ui->donor_label[0] != '\0') {
            snprintf(vals[0], sizeof(vals[0]), "%s (%zu)", ui->donor_label, ui->donor_count);
        } else if (ui->has_donor) {
            snprintf(vals[0], sizeof(vals[0]), "%s (%zu)", ui->donor_disp_path, ui->donor_count);
        } else {
            snprintf(vals[0], sizeof(vals[0]), "None found");
        }
        if (ui->use_stock_loader && ui->has_stock_loader) {
            snprintf(vals[1], sizeof(vals[1]), "kaiHEN stock (hbmenu)");
        } else if (ui->has_stock_loader) {
            snprintf(vals[1], sizeof(vals[1]), "Embedded universal");
        } else {
            snprintf(vals[1], sizeof(vals[1]), "Embedded universal (only)");
        }
        snprintf(vals[2], sizeof(vals[2]), "%s", ui->edit_name);
        snprintf(vals[3], sizeof(vals[3]), "%s", ui->edit_author);
        snprintf(vals[4], sizeof(vals[4]), "%s", ui->edit_tid);
        snprintf(vals[5], sizeof(vals[5]), "%zu app(s), %zu donor(s)", ui->apps.count, ui->donor_count);

        for (int i = 0; i < 6; i++) {
            int ry = R_MODAL_BOX.y + 67 + i * 48;
            bool sel = (i == ui->edit_cursor);
            gfx_fill_round_rect(c, x - 4, ry, w + 8, 42, 10, sel ? COL_SURFACE_ALT : COL_INPUT_BG);
            if (sel) {
                gfx_stroke_glow_ring(c, x - 4, ry, w + 8, 42, 10, 1.5f, COL_CYAN, COL_ACCENT);
            } else {
                gfx_stroke_round_rect(c, x - 4, ry, w + 8, 42, 10, 1.0f, COL_BORDER);
            }
            gfx_draw_text(c, x + 12, ry + 11, 17, COL_TEXT, labels[i]);
            int lw = gfx_measure_text(16, vals[i]);
            int max_vw = 265;
            int draw_vw = lw < max_vw ? lw : max_vw;
            uint32_t vc = COL_CYAN;
            if (i == 0 && !ui->has_donor) vc = COL_ERROR;
            if (i == 1 && ui->use_stock_loader && ui->has_stock_loader) vc = COL_WARN;
            gfx_draw_text_ellipsis(c, x + w - draw_vw - 12, ry + 12, max_vw, 16, vc, vals[i]);
        }
        gfx_draw_text(c, x, R_MODAL_BOX.y + R_MODAL_BOX.h - 41, 15, COL_MUTED, "(A) Select / Toggle   (B) Close");
        return;
    }

    if (ui->modal == UI_MODAL_DONOR_PICK) {
        gfx_draw_text(c, x, y, 22, COL_TEXT, "Select Switch 2 Donor main.npdm");
        if (ui->donor_count == 0u) {
            gfx_fill_round_rect(c, x, y + 60, w, 170, 12, COL_ERROR_BG);
            gfx_stroke_round_rect(c, x, y + 60, w, 170, 12, 1.0f, COL_ERROR);
            gfx_draw_text(c, x + 20, y + 86, 17, COL_ERROR_TXT, "No valid Switch 2 RSA-3072 main.npdm found.");
            gfx_draw_text(c, x + 20, y + 122, 15, COL_MUTED, "Checked SeedSwap hosts/, SD:/switch/sw2-nro-forwarder/, and SD root.");
            gfx_draw_text(c, x + 20, y + 150, 15, COL_MUTED, "Tip: add any owned Switch 2 game as a host in SeedSwap first,");
            gfx_draw_text(c, x + 20, y + 174, 15, COL_MUTED, "or copy its Switch 2 main.npdm to SD:/switch/sw2-nro-forwarder/.");
        } else {
            size_t rem = ui->donor_count - ui->donor_scroll;
            size_t shown = rem < 5u ? rem : 5u;
            int list_w = (ui->donor_count > 5u) ? (w - 14) : w;
            for (size_t row = 0; row < shown; row++) {
                size_t idx = ui->donor_scroll + row;
                int ry = R_MODAL_BOX.y + 73 + (int)row * 52;
                bool sel = (idx == ui->donor_cursor);
                gfx_fill_round_rect(c, x - 4, ry, list_w + 8, 46, 10, sel ? COL_SURFACE_ALT : COL_INPUT_BG);
                if (sel) {
                    gfx_stroke_glow_ring(c, x - 4, ry, list_w + 8, 46, 10, 1.5f, COL_CYAN, COL_ACCENT);
                } else {
                    gfx_stroke_round_rect(c, x - 4, ry, list_w + 8, 46, 10, 1.0f, COL_BORDER);
                }
                char disp[700];
                if (ui->donors[idx].label[0] != '\0') {
                    snprintf(disp, sizeof(disp), "%s  (sdmc:%s)", ui->donors[idx].label, ui->donors[idx].display_path);
                } else {
                    snprintf(disp, sizeof(disp), "sdmc:%s", ui->donors[idx].display_path);
                }
                gfx_draw_text_ellipsis(c, x + 12, ry + 13, list_w - 180, 16, COL_TEXT, disp);
                char pid_s[32];
                snprintf(pid_s, sizeof(pid_s), "%016llX", (unsigned long long)ui->donors[idx].info.host_pid);
                int pw = gfx_measure_text(15, pid_s);
                gfx_draw_text(c, x + list_w - pw - 10, ry + 14, 15, COL_SUCCESS, pid_s);
            }

            if (ui->donor_count > 5u) {
                int tx = x + w - 2;
                int ty = R_MODAL_BOX.y + 73;
                int th = 5 * 52 - 6;
                gfx_fill_round_rect(c, tx, ty, 6, th, 3, COL_INPUT_BG);
                int bh = (th * 5) / (int)ui->donor_count;
                if (bh < 28) bh = 28;
                size_t max_sc = ui->donor_count - 5u;
                int by = ty + (int)(((size_t)(th - bh) * ui->donor_scroll) / (max_sc > 0u ? max_sc : 1u));
                gfx_fill_round_rect(c, tx, by, 6, bh, 3, COL_CYAN);
            }
        }
        gfx_draw_text(
            c, x, R_MODAL_BOX.y + R_MODAL_BOX.h - 41, 15, COL_MUTED,
            ui->donor_pick_from_startup ? "(A) Use Selected Donor   (B) Dismiss" : "(A) Use Donor   (B) Back"
        );
    }
}

void ui_render(UiState *ui, GfxCanvas *c) {
    if (!ui || !c || !c->px) {
        return;
    }

    gfx_unclip(c);
    gfx_clear(c, COL_BG);

    /* Joy-Con side edge accents */
    gfx_fill_rect(c, 0, 0, 8, UI_SCREEN_H, COL_CYAN);
    gfx_fill_rect(c, UI_SCREEN_W - 8, 0, 8, UI_SCREEN_H, COL_CORAL);

    /* Top Header Bar */
    gfx_fill_rect(c, 8, 0, UI_SCREEN_W - 16, 72, COL_SURFACE);
    gfx_fill_rect(c, 8, 72, UI_SCREEN_W - 16, 1, COL_DIVIDER);

    gfx_draw_app_logo(c, 28, 18, 36);
    gfx_draw_text(c, 78, 22, 24, COL_TEXT, "SW2 NRO Forwarder");

    int pill_x = 78 + gfx_measure_text(24, "SW2 NRO Forwarder") + 14;
    gfx_fill_round_rect(c, pill_x, 22, 60, 28, 14, COL_SURFACE_ALT);
    gfx_stroke_round_rect(c, pill_x, 22, 60, 28, 14, 1.0f, COL_BORDER_STR);
    int nro_w = gfx_measure_text(15, "NRO");
    gfx_draw_text(c, pill_x + (60 - nro_w) / 2, 26, 15, COL_CYAN, "NRO");

    /* Header Right Readiness + Clock */
    char clock_buf[8] = "--:--";
    if (ui->cb.get_clock_hm) {
        ui->cb.get_clock_hm(ui->cb.ctx, clock_buf);
    }
    int clock_w = gfx_measure_text(17, clock_buf);
    int right_x = UI_SCREEN_W - 28 - clock_w;
    gfx_draw_text(c, right_x, 25, 17, COL_MUTED, clock_buf);

    bool stock_active = ui->use_stock_loader && ui->has_stock_loader;
    const char *loader_lbl = stock_active ? "Loader: kaiHEN stock" : "Loader: Embedded";
    uint32_t loader_col = stock_active ? COL_WARN : COL_CYAN;
    int loader_lbl_w = gfx_measure_text(16, loader_lbl);
    int loader_x = right_x - 28 - loader_lbl_w;
    gfx_fill_circle(c, (float)(loader_x - 10), 36.0f, 5.0f, loader_col);
    gfx_draw_text(c, loader_x, 26, 16, loader_col, loader_lbl);

    const char *donor_lbl = ui->has_donor ? "Donor NPDM" : "Donor Missing";
    uint32_t donor_col = ui->has_donor ? COL_SUCCESS : COL_ERROR;
    int donor_w = gfx_measure_text(16, donor_lbl);
    int donor_x = loader_x - 36 - donor_w;
    gfx_fill_circle(c, (float)(donor_x - 10), 36.0f, 5.0f, donor_col);
    gfx_draw_text(c, donor_x, 26, 16, donor_col, donor_lbl);

    /* Left Column: SD Homebrew List */
    gfx_draw_text(c, 28, 88, 17, COL_MUTED, "Homebrew Apps (sdmc:/)");
    char count_str[32];
    snprintf(count_str, sizeof(count_str), "%zu .nro", ui->apps.count);
    int cw = gfx_measure_text(16, count_str);
    gfx_draw_text(c, 554 - cw, 89, 16, COL_DIM, count_str);

    if (ui->apps.count == 0u) {
        gfx_fill_round_rect(c, 28, 122, 526, 150, 14, COL_SURFACE);
        gfx_stroke_round_rect(c, 28, 122, 526, 150, 14, 1.0f, COL_BORDER);
        gfx_draw_text(c, 52, 154, 18, COL_TEXT, "No homebrew .nro files found");
        gfx_draw_text(c, 52, 190, 15, COL_MUTED, "Place apps in SD:/hbmenu.nro or SD:/switch/<app>/");
        gfx_draw_text(c, 52, 218, 15, COL_MUTED, "Press (R) to rescan SD card.");
    } else {
        for (size_t row = 0; row < VISIBLE_ROWS; row++) {
            size_t idx = ui->scroll + row;
            if (idx >= ui->apps.count) {
                break;
            }
            const NroAppEntry *app = &ui->apps.items[idx];
            bool sel = (idx == ui->selected);
            int ry = 122 + (int)row * 82;

            gfx_fill_round_rect(c, 28, ry, 526, 74, 12, sel ? COL_SURFACE_ALT : COL_SURFACE);
            if (sel) {
                gfx_stroke_glow_ring(c, 28, ry, 526, 74, 12, 2.0f, COL_CYAN, COL_ACCENT);
            } else {
                gfx_stroke_round_rect(c, 28, ry, 526, 74, 12, 1.0f, COL_BORDER);
            }

            char sz_str[24];
            format_size(app->file_size, sz_str, sizeof(sz_str));
            int sw = gfx_measure_text(15, sz_str);
            gfx_draw_text(c, 536 - sw, ry + 13, 15, sel ? COL_CYAN : COL_DIM, sz_str);
            gfx_draw_text_ellipsis(c, 46, ry + 11, 474 - sw, 20, sel ? COL_TEXT : GFX_RGB(203, 213, 225), app->name);

            char sub[820];
            snprintf(sub, sizeof(sub), "%s  -  %s v%s", app->display_path, app->author, app->version);
            gfx_draw_text_ellipsis(c, 46, ry + 41, 488, 15, COL_MUTED, sub);
        }

        if (ui->apps.count > VISIBLE_ROWS) {
            int track_x = 562;
            int track_y = 122;
            int track_h = VISIBLE_ROWS * 82 - 8;
            gfx_fill_round_rect(c, track_x, track_y, 6, track_h, 3, COL_SURFACE);
            int thumb_h = (track_h * VISIBLE_ROWS) / (int)ui->apps.count;
            if (thumb_h < 32) thumb_h = 32;
            size_t max_scroll = ui->apps.count - VISIBLE_ROWS;
            int thumb_y = track_y + (int)(((size_t)(track_h - thumb_h) * ui->scroll) / (max_scroll > 0u ? max_scroll : 1u));
            gfx_fill_round_rect(c, track_x, thumb_y, 6, thumb_h, 3, COL_CYAN);
        }
    }

    /* Right Column: HOME Preview & Options */
    gfx_draw_text(c, 592, 88, 17, COL_MUTED, "HOME Tile Preview & Options");

    /* Card 1: HOME Preview */
    gfx_fill_round_rect(c, 592, 122, 660, 196, 14, COL_SURFACE);
    gfx_stroke_round_rect(c, 592, 122, 660, 196, 14, 1.0f, COL_BORDER);

    /* Concentric cyan icon ring + 144x144 icon */
    gfx_fill_round_rect(c, 612, 140, 160, 160, 20, COL_BG);
    gfx_stroke_glow_ring(c, 612, 140, 160, 160, 20, 2.0f, COL_CYAN, COL_ACCENT);
    gfx_blit_rgba_rounded(c, 620, 148, 144, 144, 14, ui->preview_rgba, NSP_ICON_SIZE, NSP_ICON_SIZE);

    int meta_x = 792;
    int meta_w = 442;
    gfx_draw_text_ellipsis(c, meta_x, 140, meta_w, 24, COL_TEXT, ui->edit_name);

    char auth_ver[300];
    snprintf(auth_ver, sizeof(auth_ver), "%s  -  v%s", ui->edit_author, ui->edit_version);
    gfx_draw_text_ellipsis(c, meta_x, 174, meta_w, 16, COL_MUTED, auth_ver);

    char tid_line[64];
    snprintf(tid_line, sizeof(tid_line), "Title ID: %s", ui->edit_tid);
    gfx_draw_text_ellipsis(c, meta_x, 204, meta_w, 16, COL_CYAN, tid_line);

    char target_line[600];
    if (ui->apps.count > 0u) {
        snprintf(target_line, sizeof(target_line), "Target: %s", ui->apps.items[ui->selected].sd_path);
    } else {
        snprintf(target_line, sizeof(target_line), "Target: (none)");
    }
    gfx_draw_text_ellipsis(c, meta_x, 232, meta_w, 15, COL_MUTED, target_line);

    char out_disp[768];
    char out_line[800];
    compute_output_paths(ui, NULL, 0u, out_disp, sizeof(out_disp));
    snprintf(out_line, sizeof(out_line), "Output: %s", out_disp);
    gfx_draw_text_ellipsis(c, meta_x, 260, meta_w, 15, COL_MUTED, out_line);

    /* Card 2: Options */
    gfx_fill_round_rect(c, 592, 334, 660, 192, 14, COL_SURFACE);
    gfx_stroke_round_rect(c, 592, 334, 660, 192, 14, 1.0f, COL_BORDER);

    const UiRect opt_rects[3] = {R_OPT_USER, R_OPT_RETURN, R_OPT_EDIT};
    const char *opt_btns[3] = {"X", "L", "R"};
    const char *opt_titles[3] = {
        "Skip User Select",
        "Return to hbmenu on exit",
        "Donor / Loader / Edit"
    };
    for (int i = 0; i < 3; i++) {
        const UiRect *r = &opt_rects[i];
        gfx_fill_round_rect(c, r->x, r->y, r->w, r->h, 10, COL_INPUT_BG);
        gfx_stroke_round_rect(c, r->x, r->y, r->w, r->h, 10, 1.0f, COL_BORDER);
        draw_button_badge(c, r->x + 26, r->y + r->h / 2, 12, opt_btns[i], COL_SURFACE_ALT, COL_CYAN);
        gfx_draw_text(c, r->x + 50, r->y + 14, 17, COL_TEXT, opt_titles[i]);
        if (i == 0) {
            draw_toggle_pill(c, r->x + r->w - 14, r->y + r->h / 2, ui->skip_user_select);
        } else if (i == 1) {
            draw_toggle_pill(c, r->x + r->w - 14, r->y + r->h / 2, ui->return_to_menu);
        } else {
            const char *donor_right = (ui->has_donor && ui->donor_label[0] != '\0')
                                          ? ui->donor_label
                                          : ui->donor_disp_path;
            int dw = gfx_measure_text(15, donor_right);
            int max_dw = 280;
            int draw_dw = dw < max_dw ? dw : max_dw;
            gfx_draw_text_ellipsis(
                c, r->x + r->w - 14 - draw_dw, r->y + 15, max_dw, 15,
                ui->has_donor ? COL_SUCCESS : COL_ERROR,
                donor_right
            );
        }
    }

    /* Card 3: Status Strip */
    uint32_t st_bg = COL_SUCCESS_BG;
    uint32_t st_bd = COL_SUCCESS;
    uint32_t st_fg = COL_SUCCESS_TXT;
    const char *st_msg = "Icon & metadata read from .nro ASET - Ready to build for SeedSwap";
    if (!ui->has_donor) {
        st_bg = COL_ERROR_BG;
        st_bd = COL_ERROR;
        st_fg = COL_ERROR_TXT;
        st_msg = "Missing main.npdm: add a Switch 2 host in SeedSwap or copy main.npdm";
    } else if (ui->apps.count == 0u) {
        st_bg = COL_WARN_BG;
        st_bd = COL_WARN;
        st_fg = COL_WARN_TXT;
        st_msg = "No .nro apps detected - copy homebrew into SD:/switch/ and press (R)";
    } else if (ui->use_stock_loader && ui->has_stock_loader &&
               (strlen(ui->apps.items[ui->selected].sd_path) > 16u || ui->return_to_menu)) {
        st_bg = COL_WARN_BG;
        st_bd = COL_WARN;
        st_fg = COL_WARN_TXT;
        st_msg = "Stock kaiHEN loader only supports /hbmenu.nro - switch Loader via (R)";
    } else if (ui->apps.items[ui->selected].has_spaces) {
        st_bg = COL_WARN_BG;
        st_bd = COL_WARN;
        st_fg = COL_WARN_TXT;
        st_msg = "Warning: .nro path contains spaces. Remove spaces in filename/folder.";
    } else if (!ui->apps.items[ui->selected].has_icon) {
        st_msg = "No embedded .nro icon (default SW2 cube icon used) - Ready to build";
    }

    gfx_fill_round_rect(c, 592, 542, 660, 74, 12, st_bg);
    gfx_stroke_round_rect(c, 592, 542, 660, 74, 12, 1.0f, st_bd);
    gfx_fill_circle(c, 616.0f, 579.0f, 5.0f, st_bd);
    gfx_draw_text_ellipsis(c, 632, 569, 604, 16, st_fg, st_msg);

    /* Footer Bar */
    gfx_fill_rect(c, 8, 648, UI_SCREEN_W - 16, 1, COL_DIVIDER);
    gfx_fill_rect(c, 8, 649, UI_SCREEN_W - 16, 71, COL_SURFACE);

    draw_footer_pill(c, &R_FOOT_BUILD, "A", "Build NSP", true);
    draw_footer_pill(c, &R_FOOT_NEWID, "Y", "New ID", false);
    draw_footer_pill(c, &R_FOOT_USER, "X", "User Select", false);
    draw_footer_pill(c, &R_FOOT_RETURN, "L", "Return", false);
    draw_footer_pill(c, &R_FOOT_EDIT, "R", "Edit / Donor", false);
    draw_footer_pill(c, &R_FOOT_EXIT, "+", "Exit", false);

    if (ui->modal != UI_MODAL_NONE) {
        render_modal(ui, c);
    }
}
