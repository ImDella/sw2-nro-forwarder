/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#ifndef SW2_NSP_CORE_H
#define SW2_NSP_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NSP_PFS_BLOCK       0x10000u
#define NSP_IVFC_BLOCK      0x4000u
#define NSP_IVFC_LEVELS     6u
#define NSP_SDK_VERSION     0x000C1100u
#define NSP_MAX_ICON_BYTES  0x20000u
#define NSP_MAX_NPDM_SIZE   0x4000u
#define NSP_ROMFS_NONE      0xFFFFFFFFu

#define NSP_SW2_PID_MIN     0x0400000000010000ULL
#define NSP_SW2_PID_MAX     0x04FFFFFFFFFFF000ULL
#define NSP_SW2_PREF_MIN    0x0400F00000000000ULL
#define NSP_SW2_PREF_MAX    0x0400FFFFFFFFF000ULL

#define NSP_FWD_PATH_CAP    512u
#define NSP_FWD_ARGV_CAP    2048u
#define NSP_FWD_STRUCT_SIZE (8u + NSP_FWD_PATH_CAP + NSP_FWD_ARGV_CAP + 8u)

#define NSP_ICON_SIZE       256u
#define NSP_ICON_RGB_BYTES  (NSP_ICON_SIZE * NSP_ICON_SIZE * 3u)
#define NSP_ICON_RGBA_BYTES (NSP_ICON_SIZE * NSP_ICON_SIZE * 4u)

typedef enum {
    NSO_MODE_UNSUPPORTED    = 0,
    NSO_MODE_UNIVERSAL      = 1,
    NSO_MODE_STOCK_HBLOADER = 2
} NsoForwarderMode;

typedef struct {
    size_t size;
    NsoForwarderMode mode;
    uint32_t flags;
    uint32_t text_size;
    uint32_t ro_size;
    uint32_t data_size;
} NspNsoInfo;

typedef struct {
    size_t size;
    uint64_t host_pid;
    uint64_t pid_min;
    uint64_t pid_max;
    uint32_t stack_size;
    uint32_t system_resource_size;
    uint32_t aci_off;
    uint32_t acid_off;
    uint32_t acid_size;
} NspNpdmInfo;

typedef struct {
    char name[512];
    char author[256];
    char version[16];
    bool has_aset;
    bool has_icon;
    uint64_t nro_size;
    uint64_t file_size;
} NspNroMeta;

typedef struct {
    const char *name;
    const uint8_t *data;
    size_t size;
} NspMemEntry;

typedef void (*NspProgressFn)(void *ctx, int pct, const char *stage);
typedef uint64_t (*NspRngU64Fn)(void *ctx);

typedef struct {
    const uint8_t *loader_bytes;
    size_t loader_size;
    const char *npdm_path;
    const char *out_path;
    const char *name;
    const char *author;
    const char *version;
    const char *title_id_hex;
    const uint8_t *icon_bytes;
    size_t icon_size;
    const char *nro_path;
    const char *nro_argv;
    bool return_to_menu;
    bool no_user_select;
    bool verify;
    NspProgressFn progress_cb;
    void *progress_ctx;
} NspBuildConfig;

bool nsp_inspect_npdm(
    const uint8_t *data,
    size_t len,
    NspNpdmInfo *out_info,
    char *err,
    size_t err_cap
);

bool nsp_patch_npdm(
    const uint8_t *data,
    size_t len,
    uint64_t title_id,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_parse_title_id(const char *text, uint64_t *out_tid, char *err, size_t err_cap);

bool nsp_random_title_id(
    const NspNpdmInfo *donor_opt,
    NspRngU64Fn rng_u64,
    void *rng_ctx,
    uint64_t *out_tid,
    char *out_hex_opt,
    size_t hex_cap,
    char *err,
    size_t err_cap
);

bool nsp_normalize_sd_nro_path(
    const char *text,
    char *out_norm,
    size_t out_cap,
    char *err,
    size_t err_cap
);

bool nsp_inspect_nso(
    const uint8_t *data,
    size_t len,
    NspNsoInfo *out_info,
    char *err,
    size_t err_cap
);

bool nsp_patch_nso_forwarder(
    const uint8_t *nso_bytes,
    size_t nso_len,
    const char *nro_path,
    const char *nro_argv,
    bool return_to_menu,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_parse_nro_file(
    const char *fs_path,
    const char *display_path_opt,
    NspNroMeta *out_meta,
    uint8_t **out_icon_opt,
    size_t *out_icon_size_opt,
    char *err,
    size_t err_cap
);

bool nsp_validate_baseline_jpeg(
    const uint8_t *jpeg,
    size_t len,
    int *out_w_opt,
    int *out_h_opt,
    char *err,
    size_t err_cap
);

void nsp_render_default_icon_rgb(uint8_t *out_rgb_256);

bool nsp_render_icon_preview_rgba(
    const uint8_t *icon_bytes_opt,
    size_t icon_size,
    uint8_t *out_rgba_256,
    char *err,
    size_t err_cap
);

bool nsp_prepare_icon_jpeg(
    const uint8_t *icon_bytes_opt,
    size_t icon_size,
    uint8_t **out_jpeg,
    size_t *out_jpeg_len,
    char *err,
    size_t err_cap
);

bool nsp_build_nacp(
    uint64_t title_id,
    const char *name,
    const char *author,
    const char *version_str,
    bool no_user_select,
    uint8_t **out_nacp,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_build_cnmt(
    uint64_t title_id,
    const uint8_t prog_sha[32],
    uint64_t prog_size,
    const uint8_t ctrl_sha[32],
    uint64_t ctrl_size,
    uint8_t **out_cnmt,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_build_pfs0(
    const NspMemEntry *entries,
    size_t count,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_build_small_romfs(
    const NspMemEntry *entries,
    size_t count,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
);

bool nsp_make_pfs_section(
    const uint8_t *pfs_bytes,
    size_t pfs_len,
    uint8_t out_fs_hdr[0x200],
    uint8_t **out_payload,
    size_t *out_payload_len,
    char *err,
    size_t err_cap
);

bool nsp_make_ivfc_section(
    const uint8_t *romfs_bytes,
    size_t romfs_len,
    uint8_t out_fs_hdr[0x200],
    uint8_t **out_payload,
    size_t *out_payload_len,
    char *err,
    size_t err_cap
);

bool nsp_verify_buffer(
    const uint8_t *nsp_bytes,
    size_t nsp_len,
    char *err,
    size_t err_cap
);

bool nsp_build_to_file(
    const NspBuildConfig *cfg,
    size_t *out_written_opt,
    char *err,
    size_t err_cap
);

#endif /* SW2_NSP_CORE_H */
