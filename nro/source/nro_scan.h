/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#ifndef SW2_NRO_SCAN_H
#define SW2_NRO_SCAN_H

#include "nsp_core.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    char fs_path[512];
    char sd_path[NSP_FWD_PATH_CAP];
    char display_path[NSP_FWD_PATH_CAP];
    char name[512];
    char author[256];
    char version[16];
    bool has_spaces;
    bool has_aset;
    bool has_icon;
    uint64_t file_size;
} NroAppEntry;

typedef struct {
    NroAppEntry *items;
    size_t count;
    size_t capacity;
} NroAppList;

typedef struct {
    char fs_path[512];
    char display_path[512];
    char label[96];
    NspNpdmInfo info;
} NroDonorEntry;

void nro_detect_seedswap_nsp_dir(const char *sd_root, char *out_dir, size_t out_cap);

bool nro_detect_stock_loader(const char *sd_root, char *out_fs_path, size_t out_cap);

bool nro_mkdir_p(const char *path);

void nro_sanitize_filename(const char *name, char *out, size_t out_cap);

bool nro_find_default_donor(
    const char *sd_root,
    const char *self_nro_path,
    char *out_fs_path,
    size_t out_cap,
    NspNpdmInfo *out_info
);

size_t nro_scan_donor_candidates(
    const char *sd_root,
    const char *self_nro_path,
    NroDonorEntry *out_list,
    size_t max_items
);

bool nro_scan_apps(
    const char *sd_root,
    const char *self_nro_path,
    NroAppList *out_list
);

void nro_app_list_free(NroAppList *list);

#endif /* SW2_NRO_SCAN_H */
