/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include "nro_scan.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#endif

static void clean_sd_root(const char *sd_root, char *out, size_t cap) {
    if (!out || cap == 0u) {
        return;
    }
    const char *src = (sd_root && sd_root[0]) ? sd_root : "sdmc:";
    snprintf(out, cap, "%s", src);
    for (char *p = out; *p; p++) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    size_t len = strlen(out);
    while (len > 1u && out[len - 1u] == '/') {
        out[--len] = '\0';
    }
}

static bool path_is_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    return S_ISDIR(st.st_mode);
}

static bool path_is_file(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    return S_ISREG(st.st_mode);
}

static bool ascii_strcasecmp_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) {
            return false;
        }
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static int ascii_strcasecmp_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) {
            return ca - cb;
        }
        a++;
        b++;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static bool has_suffix_ci(const char *name, const char *suffix) {
    size_t nl = strlen(name);
    size_t sl = strlen(suffix);
    if (nl < sl) {
        return false;
    }
    return ascii_strcasecmp_eq(name + nl - sl, suffix);
}

static bool join_rel(const char *root, const char *rel, char *out, size_t cap) {
    if (!out || cap == 0u) {
        return false;
    }
    if (strcmp(root, "/") == 0) {
        size_t rl = strlen(rel);
        if (rl >= cap) {
            out[0] = '\0';
            return false;
        }
        memcpy(out, rel, rl + 1u);
        return true;
    }
    size_t al = strlen(root);
    size_t bl = strlen(rel);
    if (al + bl >= cap) {
        out[0] = '\0';
        return false;
    }
    memcpy(out, root, al);
    memcpy(out + al, rel, bl + 1u);
    return true;
}

static bool join_dir_file(const char *dir, const char *name, char *out, size_t cap) {
    if (!out || cap == 0u || !dir || !name) {
        return false;
    }
    size_t dl = strlen(dir);
    size_t nl = strlen(name);
    bool need_slash = (dl > 0u && dir[dl - 1u] != '/');
    size_t total = dl + (need_slash ? 1u : 0u) + nl;
    if (total >= cap) {
        out[0] = '\0';
        return false;
    }
    memcpy(out, dir, dl);
    if (need_slash) {
        out[dl++] = '/';
    }
    memcpy(out + dl, name, nl + 1u);
    return true;
}

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) {
        return;
    }
    size_t sl = strlen(src);
    size_t take = sl < (cap - 1u) ? sl : (cap - 1u);
    memcpy(dst, src, take);
    dst[take] = '\0';
}

void nro_detect_seedswap_nsp_dir(const char *sd_root, char *out_dir, size_t out_cap) {
    if (!out_dir || out_cap == 0u) {
        return;
    }
    char root[512];
    clean_sd_root(sd_root, root, sizeof(root));

    char legacy_nsp[512];
    char legacy_dir[512];
    char modern_dir[512];
    join_rel(root, "/seedswap/nsp", legacy_nsp, sizeof(legacy_nsp));
    join_rel(root, "/seedswap", legacy_dir, sizeof(legacy_dir));
    join_rel(root, "/switch/seedswap", modern_dir, sizeof(modern_dir));

    if (path_is_dir(legacy_nsp) || (path_is_dir(legacy_dir) && !path_is_dir(modern_dir))) {
        safe_copy(out_dir, out_cap, legacy_nsp);
    } else {
        join_rel(root, "/switch/seedswap/nsp", out_dir, out_cap);
    }
}

static int mkdir_one(const char *p) {
#ifdef _WIN32
    return _mkdir(p);
#else
    return mkdir(p, 0777);
#endif
}

bool nro_mkdir_p(const char *path) {
    if (!path || !path[0]) {
        return false;
    }
    char buf[512];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf; *p; p++) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    size_t len = strlen(buf);
    while (len > 1u && buf[len - 1u] == '/') {
        buf[--len] = '\0';
    }
    if (path_is_dir(buf)) {
        return true;
    }

    size_t start = 1u;
    const char *colon = strchr(buf, ':');
    if (colon) {
        start = (size_t)(colon - buf) + 1u;
        if (buf[start] == '/') {
            start++;
        }
    }

    for (size_t i = start; i < len; i++) {
        if (buf[i] == '/') {
            buf[i] = '\0';
            if (buf[0] != '\0' && !path_is_dir(buf)) {
                if (mkdir_one(buf) != 0 && errno != EEXIST && !path_is_dir(buf)) {
                    return false;
                }
            }
            buf[i] = '/';
        }
    }

    if (!path_is_dir(buf)) {
        if (mkdir_one(buf) != 0 && errno != EEXIST && !path_is_dir(buf)) {
            return false;
        }
    }
    return path_is_dir(buf);
}

void nro_sanitize_filename(const char *name, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) {
        return;
    }
    size_t pos = 0u;
    bool prev_us = false;
    if (name) {
        for (const char *p = name; *p && pos + 1u < out_cap; p++) {
            unsigned char c = (unsigned char)*p;
            if ((c >= 'A' && c <= 'Z') ||
                (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') ||
                c == '-' || c == '_') {
                out[pos++] = (char)c;
                prev_us = (c == '_');
            } else if (c == '.' && pos > 0u) {
                out[pos++] = '.';
                prev_us = false;
            } else if (pos > 0u && !prev_us) {
                out[pos++] = '_';
                prev_us = true;
            }
        }
    }
    while (pos > 0u && (out[pos - 1u] == '_' || out[pos - 1u] == '.')) {
        pos--;
    }
    if (pos == 0u) {
        snprintf(out, out_cap, "forwarder");
    } else {
        out[pos] = '\0';
    }
}

static bool inspect_donor_file(const char *path, NspNpdmInfo *out_info) {
    if (!path_is_file(path)) {
        return false;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long fsz = ftell(fp);
    if (fsz < 0x80 || fsz > (long)NSP_MAX_NPDM_SIZE || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }
    size_t sz = (size_t)fsz;
    uint8_t *buf = (uint8_t *)malloc(sz);
    if (!buf) {
        fclose(fp);
        return false;
    }
    bool read_ok = fread(buf, 1u, sz, fp) == sz;
    fclose(fp);

    bool valid = read_ok && nsp_inspect_npdm(buf, sz, out_info, NULL, 0);
    free(buf);
    return valid;
}

static void extract_self_dir(const char *self_nro_path, char *out_dir, size_t cap) {
    out_dir[0] = '\0';
    if (!self_nro_path || !self_nro_path[0]) {
        return;
    }
    snprintf(out_dir, cap, "%s", self_nro_path);
    for (char *p = out_dir; *p; p++) {
        if (*p == '\\') {
            *p = '/';
        }
    }
    char *slash = strrchr(out_dir, '/');
    if (slash) {
        *slash = '\0';
    } else {
        out_dir[0] = '\0';
    }
}

static void make_display_path_from_fs(const char *root, const char *fs_path, char *out, size_t cap) {
    size_t rlen = strlen(root);
    if (strncmp(fs_path, root, rlen) == 0 && fs_path[rlen] == '/') {
        safe_copy(out, cap, fs_path + rlen);
    } else {
        safe_copy(out, cap, fs_path);
    }
}

static void read_sibling_host_ini_name(const char *npdm_fs_path, char *out_label, size_t out_cap) {
    if (!out_label || out_cap == 0u) {
        return;
    }
    out_label[0] = '\0';
    if (!npdm_fs_path || !npdm_fs_path[0]) {
        return;
    }
    char dir[512];
    safe_copy(dir, sizeof(dir), npdm_fs_path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        return;
    }
    *slash = '\0';

    char ini_path[512];
    if (!join_dir_file(dir, "host.ini", ini_path, sizeof(ini_path)) || !path_is_file(ini_path)) {
        return;
    }
    FILE *fp = fopen(ini_path, "rb");
    if (!fp) {
        return;
    }
    char buf[2049];
    size_t n = fread(buf, 1u, sizeof(buf) - 1u, fp);
    fclose(fp);
    buf[n] = '\0';

    char *cursor = buf;
    while (*cursor) {
        char *eol = strpbrk(cursor, "\r\n");
        if (eol) {
            *eol = '\0';
        }
        char *line = cursor;
        while (*line == ' ' || *line == '\t') {
            line++;
        }
        if (strncmp(line, "name=", 5u) == 0) {
            char *val = line + 5u;
            while (*val == ' ' || *val == '\t') {
                val++;
            }
            size_t vl = strlen(val);
            while (vl > 0u && (val[vl - 1u] == ' ' || val[vl - 1u] == '\t')) {
                val[--vl] = '\0';
            }
            if (val[0] != '\0') {
                safe_copy(out_label, out_cap, val);
                return;
            }
        }
        if (!eol) {
            break;
        }
        cursor = eol + 1u;
    }
}

static void add_donor_if_valid(
    const char *root,
    const char *fs_path,
    NroDonorEntry *list,
    size_t max_items,
    size_t *count
) {
    if (*count >= max_items) {
        return;
    }
    for (size_t i = 0; i < *count; i++) {
        if (ascii_strcasecmp_eq(list[i].fs_path, fs_path)) {
            return;
        }
    }
    NspNpdmInfo info;
    if (!inspect_donor_file(fs_path, &info)) {
        return;
    }
    NroDonorEntry *ent = &list[*count];
    memset(ent, 0, sizeof(*ent));
    safe_copy(ent->fs_path, sizeof(ent->fs_path), fs_path);
    make_display_path_from_fs(root, fs_path, ent->display_path, sizeof(ent->display_path));
    read_sibling_host_ini_name(fs_path, ent->label, sizeof(ent->label));
    ent->info = info;
    (*count)++;
}

static void scan_dir_for_npdm(
    const char *root,
    const char *dir_path,
    bool recurse_subdirs,
    NroDonorEntry *list,
    size_t max_items,
    size_t *count
) {
    DIR *dir = opendir(dir_path);
    if (!dir) {
        return;
    }
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && *count < max_items) {
        if (de->d_name[0] == '.') {
            continue;
        }
        char full[512];
        if (!join_dir_file(dir_path, de->d_name, full, sizeof(full))) {
            continue;
        }
        if (path_is_dir(full)) {
            if (recurse_subdirs) {
                scan_dir_for_npdm(root, full, false, list, max_items, count);
            }
        } else if (has_suffix_ci(de->d_name, ".npdm")) {
            add_donor_if_valid(root, full, list, max_items, count);
        }
    }
    closedir(dir);
}

bool nro_find_default_donor(
    const char *sd_root,
    const char *self_nro_path,
    char *out_fs_path,
    size_t out_cap,
    NspNpdmInfo *out_info
) {
    if (!out_fs_path || out_cap == 0u) {
        return false;
    }
    out_fs_path[0] = '\0';

    char root[512];
    clean_sd_root(sd_root, root, sizeof(root));

    char self_dir[512];
    extract_self_dir(self_nro_path, self_dir, sizeof(self_dir));

    char candidates[4][512];
    size_t n = 0u;
    if (self_dir[0] != '\0' && join_dir_file(self_dir, "main.npdm", candidates[n], 512u)) {
        n++;
    }
    if (join_rel(root, "/switch/sw2-nro-forwarder/main.npdm", candidates[n], 512u)) {
        n++;
    }
    if (join_rel(root, "/switch/main.npdm", candidates[n], 512u)) {
        n++;
    }
    if (join_rel(root, "/main.npdm", candidates[n], 512u)) {
        n++;
    }

    for (size_t i = 0; i < n; i++) {
        NspNpdmInfo info;
        if (inspect_donor_file(candidates[i], &info)) {
            safe_copy(out_fs_path, out_cap, candidates[i]);
            if (out_info) {
                *out_info = info;
            }
            return true;
        }
    }

    NroDonorEntry fallback;
    size_t count = 0u;
    char hosts_modern[512];
    if (join_rel(root, "/switch/seedswap/hosts", hosts_modern, sizeof(hosts_modern))) {
        scan_dir_for_npdm(root, hosts_modern, true, &fallback, 1u, &count);
    }
    if (count == 0u) {
        char hosts_legacy[512];
        if (join_rel(root, "/seedswap/hosts", hosts_legacy, sizeof(hosts_legacy))) {
            scan_dir_for_npdm(root, hosts_legacy, true, &fallback, 1u, &count);
        }
    }
    if (count > 0u) {
        safe_copy(out_fs_path, out_cap, fallback.fs_path);
        if (out_info) {
            *out_info = fallback.info;
        }
        return true;
    }
    return false;
}

size_t nro_scan_donor_candidates(
    const char *sd_root,
    const char *self_nro_path,
    NroDonorEntry *out_list,
    size_t max_items
) {
    if (!out_list || max_items == 0u) {
        return 0u;
    }
    char root[512];
    clean_sd_root(sd_root, root, sizeof(root));

    size_t count = 0u;
    char self_dir[512];
    extract_self_dir(self_nro_path, self_dir, sizeof(self_dir));
    if (self_dir[0] != '\0') {
        scan_dir_for_npdm(root, self_dir, false, out_list, max_items, &count);
    }

    char sw_fwd[512];
    if (join_rel(root, "/switch/sw2-nro-forwarder", sw_fwd, sizeof(sw_fwd))) {
        scan_dir_for_npdm(root, sw_fwd, false, out_list, max_items, &count);
    }

    char hosts_modern[512];
    if (join_rel(root, "/switch/seedswap/hosts", hosts_modern, sizeof(hosts_modern))) {
        scan_dir_for_npdm(root, hosts_modern, true, out_list, max_items, &count);
    }

    char hosts_legacy[512];
    if (join_rel(root, "/seedswap/hosts", hosts_legacy, sizeof(hosts_legacy))) {
        scan_dir_for_npdm(root, hosts_legacy, true, out_list, max_items, &count);
    }

    char sw_dir[512];
    if (join_rel(root, "/switch", sw_dir, sizeof(sw_dir))) {
        scan_dir_for_npdm(root, sw_dir, true, out_list, max_items, &count);
    }

    scan_dir_for_npdm(root, root, false, out_list, max_items, &count);
    return count;
}

bool nro_detect_stock_loader(const char *sd_root, char *out_fs_path, size_t out_cap) {
    if (!out_fs_path || out_cap == 0u) {
        return false;
    }
    out_fs_path[0] = '\0';

    char root[512];
    clean_sd_root(sd_root, root, sizeof(root));

    char path[512];
    if (!join_rel(root, "/kaihen/bin/game/main", path, sizeof(path)) || !path_is_file(path)) {
        return false;
    }

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return false;
    }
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
    bool rd_ok = fread(buf, 1u, sz, fp) == sz;
    fclose(fp);

    NspNsoInfo info;
    bool valid = rd_ok &&
                 nsp_inspect_nso(buf, sz, &info, NULL, 0) &&
                 (info.mode == NSO_MODE_STOCK_HBLOADER || info.mode == NSO_MODE_UNIVERSAL);
    free(buf);
    if (!valid) {
        return false;
    }

    safe_copy(out_fs_path, out_cap, path);
    return true;
}

static bool append_app_if_nro(
    NroAppList *list,
    const char *root,
    const char *fs_path,
    const char *self_norm_sd
) {
    if (!path_is_file(fs_path)) {
        return false;
    }

    const char *base = strrchr(fs_path, '/');
    base = base ? (base + 1) : fs_path;
    if (base[0] == '.' || !has_suffix_ci(base, ".nro")) {
        return false;
    }
    if (ascii_strcasecmp_eq(base, "sw2-nro-forwarder.nro")) {
        return false;
    }

    char disp[NSP_FWD_PATH_CAP];
    make_display_path_from_fs(root, fs_path, disp, sizeof(disp));

    char sd_norm[NSP_FWD_PATH_CAP];
    if (!nsp_normalize_sd_nro_path(disp, sd_norm, sizeof(sd_norm), NULL, 0) ||
        sd_norm[0] == '\0') {
        return false;
    }
    if (self_norm_sd && self_norm_sd[0] && ascii_strcasecmp_eq(sd_norm, self_norm_sd)) {
        return false;
    }

    for (size_t i = 0; i < list->count; i++) {
        if (ascii_strcasecmp_eq(list->items[i].sd_path, sd_norm)) {
            return true;
        }
    }

    NspNroMeta meta;
    if (!nsp_parse_nro_file(fs_path, disp, &meta, NULL, NULL, NULL, 0)) {
        return false;
    }

    if (list->count >= list->capacity) {
        size_t new_cap = list->capacity ? list->capacity * 2u : 16u;
        NroAppEntry *ni = (NroAppEntry *)realloc(list->items, new_cap * sizeof(NroAppEntry));
        if (!ni) {
            return false;
        }
        list->items = ni;
        list->capacity = new_cap;
    }

    NroAppEntry *ent = &list->items[list->count++];
    memset(ent, 0, sizeof(*ent));
    snprintf(ent->fs_path, sizeof(ent->fs_path), "%s", fs_path);
    snprintf(ent->sd_path, sizeof(ent->sd_path), "%s", sd_norm);
    snprintf(ent->display_path, sizeof(ent->display_path), "%s", disp);
    snprintf(ent->name, sizeof(ent->name), "%s", meta.name);
    snprintf(ent->author, sizeof(ent->author), "%s", meta.author);
    snprintf(ent->version, sizeof(ent->version), "%s", meta.version);
    ent->has_spaces = strchr(sd_norm, ' ') != NULL;
    ent->has_aset = meta.has_aset;
    ent->has_icon = meta.has_icon;
    ent->file_size = meta.file_size;
    return true;
}

static int cmp_nro_app(const void *a, const void *b) {
    const NroAppEntry *ea = (const NroAppEntry *)a;
    const NroAppEntry *eb = (const NroAppEntry *)b;
    bool a_hb = ascii_strcasecmp_eq(ea->sd_path, "sdmc:/hbmenu.nro");
    bool b_hb = ascii_strcasecmp_eq(eb->sd_path, "sdmc:/hbmenu.nro");
    if (a_hb != b_hb) {
        return a_hb ? -1 : 1;
    }
    int r = ascii_strcasecmp_cmp(ea->name, eb->name);
    if (r != 0) {
        return r;
    }
    return ascii_strcasecmp_cmp(ea->display_path, eb->display_path);
}

bool nro_scan_apps(
    const char *sd_root,
    const char *self_nro_path,
    NroAppList *out_list
) {
    if (!out_list) {
        return false;
    }
    nro_app_list_free(out_list);

    char root[512];
    clean_sd_root(sd_root, root, sizeof(root));

    char self_norm[NSP_FWD_PATH_CAP];
    self_norm[0] = '\0';
    if (self_nro_path && self_nro_path[0]) {
        nsp_normalize_sd_nro_path(self_nro_path, self_norm, sizeof(self_norm), NULL, 0);
    }

    char hb_path[512];
    join_rel(root, "/hbmenu.nro", hb_path, sizeof(hb_path));
    append_app_if_nro(out_list, root, hb_path, self_norm);

    char sw_dir[512];
    join_rel(root, "/switch", sw_dir, sizeof(sw_dir));
    DIR *dir = opendir(sw_dir);
    if (dir) {
        struct dirent *de;
        while ((de = readdir(dir)) != NULL && out_list->count < 256u) {
            if (de->d_name[0] == '.') {
                continue;
            }
            char entry_path[512];
            if (!join_dir_file(sw_dir, de->d_name, entry_path, sizeof(entry_path))) {
                continue;
            }
            if (path_is_dir(entry_path)) {
                DIR *sub = opendir(entry_path);
                if (sub) {
                    struct dirent *sde;
                    while ((sde = readdir(sub)) != NULL && out_list->count < 256u) {
                        if (sde->d_name[0] == '.') {
                            continue;
                        }
                        if (!has_suffix_ci(sde->d_name, ".nro")) {
                            continue;
                        }
                        char sub_path[512];
                        if (!join_dir_file(entry_path, sde->d_name, sub_path, sizeof(sub_path))) {
                            continue;
                        }
                        append_app_if_nro(out_list, root, sub_path, self_norm);
                    }
                    closedir(sub);
                }
            } else if (has_suffix_ci(de->d_name, ".nro")) {
                append_app_if_nro(out_list, root, entry_path, self_norm);
            }
        }
        closedir(dir);
    }

    if (out_list->count > 1u) {
        qsort(out_list->items, out_list->count, sizeof(NroAppEntry), cmp_nro_app);
    }
    return true;
}

void nro_app_list_free(NroAppList *list) {
    if (!list) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0u;
    list->capacity = 0u;
}
