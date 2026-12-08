/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include "nsp_core.h"

#include "lz4_min.h"
#include "sha256.h"
#include "stb_image.h"
#include "stb_image_write.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_NSO_DECOMP_BYTES (64u * 1024u * 1024u)
#define MAX_NRO_ICON_BYTES   (2u * 1024u * 1024u)

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void set_err(char *err, size_t cap, const char *fmt, ...) {
    if (!err || cap == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

static uint16_t rd16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint16_t rd16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static uint32_t rd32_le(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t rd64_le(const uint8_t *p) {
    return (uint64_t)p[0] |
           ((uint64_t)p[1] << 8) |
           ((uint64_t)p[2] << 16) |
           ((uint64_t)p[3] << 24) |
           ((uint64_t)p[4] << 32) |
           ((uint64_t)p[5] << 40) |
           ((uint64_t)p[6] << 48) |
           ((uint64_t)p[7] << 56);
}

static void wr16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

static void wr32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void wr64_le(uint8_t *p, uint64_t v) {
    for (unsigned i = 0; i < 8u; i++) {
        p[i] = (uint8_t)((v >> (i * 8u)) & 0xffu);
    }
}

static size_t align_up_sz(size_t v, size_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static uint64_t align_up_u64(uint64_t v, uint64_t a) {
    return (v + a - 1u) & ~(a - 1u);
}

static const uint8_t *find_bytes(
    const uint8_t *haystack,
    size_t haystack_len,
    const uint8_t *needle,
    size_t needle_len
) {
    if (!haystack || !needle || needle_len == 0u || haystack_len < needle_len) {
        return NULL;
    }
    size_t limit = haystack_len - needle_len + 1u;
    for (size_t i = 0; i < limit; i++) {
        if (haystack[i] == needle[0] && memcmp(haystack + i, needle, needle_len) == 0) {
            return haystack + i;
        }
    }
    return NULL;
}

static bool ascii_strncaseeq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] == '\0' || b[i] == '\0') {
            return false;
        }
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return false;
        }
    }
    return true;
}

static void format_hex16_lower(const uint8_t hash[16], char out[33]) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < 16u; i++) {
        out[i * 2u] = hex[(hash[i] >> 4) & 0x0Fu];
        out[i * 2u + 1u] = hex[hash[i] & 0x0Fu];
    }
    out[32] = '\0';
}

static uint64_t default_fallback_rng(void *ctx) {
    uint64_t *state = (uint64_t *)ctx;
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

static uint64_t rng_below_u64(uint64_t count, NspRngU64Fn rng_u64, void *rng_ctx) {
    if (count <= 1ULL) {
        return 0ULL;
    }
    uint64_t limit = UINT64_MAX - (UINT64_MAX % count);
    for (unsigned attempt = 0; attempt < 64u; attempt++) {
        uint64_t v = rng_u64(rng_ctx);
        if (v < limit) {
            return v % count;
        }
    }
    return rng_u64(rng_ctx) % count;
}

/* Safe UTF-8 trim & truncation matching build_nsp.py _first_nonempty_cstr + _truncate_utf8. */
static void utf8_copy_trimmed_capped(
    const uint8_t *buf,
    size_t buf_len,
    char *out,
    size_t out_cap,
    size_t max_bytes
) {
    if (!out || out_cap == 0u) {
        return;
    }
    out[0] = '\0';
    if (!buf || buf_len == 0u || max_bytes == 0u) {
        return;
    }

    size_t nul = 0u;
    while (nul < buf_len && buf[nul] != 0u) {
        nul++;
    }

    size_t start = 0u;
    while (start < nul && isspace(buf[start])) {
        start++;
    }
    size_t end = nul;
    while (end > start && isspace(buf[end - 1u])) {
        end--;
    }

    size_t avail = max_bytes < (out_cap - 1u) ? max_bytes : (out_cap - 1u);
    size_t len = end - start;
    if (len > avail) {
        len = avail;
        while (len > 0u && (buf[start + len] & 0xC0u) == 0x80u) {
            len--;
        }
        while (len > 0u && isspace(buf[start + len - 1u])) {
            len--;
        }
    }
    if (len > 0u) {
        memcpy(out, buf + start, len);
    }
    out[len] = '\0';
}

static bool read_small_file(
    const char *path,
    size_t min_bytes,
    size_t max_bytes,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
) {
    if (!path || !path[0] || !out_buf || !out_len) {
        set_err(err, err_cap, "Invalid file read arguments.");
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_err(err, err_cap, "Cannot open '%s': %s", path, strerror(errno));
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err, err_cap, "Failed to seek '%s'.", path);
        return false;
    }
    long fsz = ftell(fp);
    if (fsz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        set_err(err, err_cap, "Failed to read file size for '%s'.", path);
        return false;
    }
    size_t sz = (size_t)fsz;
    if (sz < min_bytes || sz > max_bytes) {
        fclose(fp);
        set_err(
            err,
            err_cap,
            "File '%s' size (%zu B) must be between %zu and %zu bytes.",
            path,
            sz,
            min_bytes,
            max_bytes
        );
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(sz > 0u ? sz : 1u);
    if (!buf) {
        fclose(fp);
        set_err(err, err_cap, "Out of memory reading '%s'.", path);
        return false;
    }
    if (sz > 0u && fread(buf, 1u, sz, fp) != sz) {
        free(buf);
        fclose(fp);
        set_err(err, err_cap, "Failed reading '%s'.", path);
        return false;
    }
    fclose(fp);
    *out_buf = buf;
    *out_len = sz;
    return true;
}

/* -------------------------------------------------------------------------- */
/* NPDM / Title ID / SD path                                                  */
/* -------------------------------------------------------------------------- */

bool nsp_inspect_npdm(
    const uint8_t *data,
    size_t len,
    NspNpdmInfo *out_info,
    char *err,
    size_t err_cap
) {
    if (!data || len < 0x80u || len > NSP_MAX_NPDM_SIZE) {
        set_err(
            err,
            err_cap,
            "main.npdm size (%zu B) must be between 0x80 and 0x4000 bytes.",
            len
        );
        return false;
    }
    if (memcmp(data, "META", 4) != 0) {
        set_err(err, err_cap, "main.npdm does not start with 'META'.");
        return false;
    }

    uint32_t aci_off = rd32_le(data + 0x70);
    uint32_t aci_size = rd32_le(data + 0x74);
    uint32_t acid_off = rd32_le(data + 0x78);
    uint32_t acid_size = rd32_le(data + 0x7C);

    if (aci_off < 0x80u || acid_off < 0x80u ||
        aci_size < 0x40u || acid_size < 0x340u ||
        aci_off > len || aci_size > len - aci_off ||
        acid_off > len || acid_size > len - acid_off) {
        set_err(err, err_cap, "main.npdm has invalid or out-of-bounds ACI0/ACID offsets.");
        return false;
    }
    if (memcmp(data + aci_off, "ACI0", 4) != 0) {
        set_err(err, err_cap, "main.npdm ACI0 section header is invalid.");
        return false;
    }
    if (memcmp(data + acid_off + 0x300u, "ACID", 4) != 0) {
        set_err(
            err,
            err_cap,
            "main.npdm does not contain a Switch 2 RSA-3072 ACID block at +0x300."
        );
        return false;
    }

    if (out_info) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->size = len;
        out_info->host_pid = rd64_le(data + aci_off + 0x10u);
        out_info->pid_min = rd64_le(data + acid_off + 0x310u);
        out_info->pid_max = rd64_le(data + acid_off + 0x318u);
        out_info->system_resource_size = rd32_le(data + 0x14u);
        out_info->stack_size = rd32_le(data + 0x1Cu);
        out_info->aci_off = aci_off;
        out_info->acid_off = acid_off;
        out_info->acid_size = acid_size;
    }
    return true;
}

bool nsp_patch_npdm(
    const uint8_t *data,
    size_t len,
    uint64_t title_id,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
) {
    if (!out_buf || !out_len) {
        set_err(err, err_cap, "Invalid npdm output arguments.");
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    NspNpdmInfo info;
    if (!nsp_inspect_npdm(data, len, &info, err, err_cap)) {
        return false;
    }
    if (title_id == info.host_pid) {
        set_err(
            err,
            err_cap,
            "Title ID 0x%016llx collides with donor host's own Title ID.",
            (unsigned long long)title_id
        );
        return false;
    }
    if (title_id < info.pid_min || title_id > info.pid_max) {
        set_err(
            err,
            err_cap,
            "Title ID 0x%016llx is outside donor ACID range [0x%016llx .. 0x%016llx].",
            (unsigned long long)title_id,
            (unsigned long long)info.pid_min,
            (unsigned long long)info.pid_max
        );
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(len);
    if (!buf) {
        set_err(err, err_cap, "Out of memory patching main.npdm.");
        return false;
    }
    memcpy(buf, data, len);
    wr64_le(buf + info.aci_off + 0x10u, title_id);
    *out_buf = buf;
    *out_len = len;
    return true;
}

bool nsp_parse_title_id(const char *text, uint64_t *out_tid, char *err, size_t err_cap) {
    if (!text || !out_tid) {
        set_err(err, err_cap, "Title ID is empty.");
        return false;
    }
    const char *p = text;
    while (*p && isspace((unsigned char)*p)) {
        p++;
    }
    size_t len = strlen(p);
    while (len > 0u && isspace((unsigned char)p[len - 1u])) {
        len--;
    }
    if (len >= 2u && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
        len -= 2u;
    }
    if (len != 16u) {
        set_err(err, err_cap, "Title ID must be 16 hex digits.");
        return false;
    }

    uint64_t tid = 0;
    for (size_t i = 0; i < 16u; i++) {
        unsigned char c = (unsigned char)p[i];
        uint64_t nib = 0;
        if (c >= '0' && c <= '9') {
            nib = (uint64_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            nib = (uint64_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            nib = (uint64_t)(c - 'A' + 10);
        } else {
            set_err(err, err_cap, "Title ID contains invalid hex characters.");
            return false;
        }
        tid = (tid << 4) | nib;
    }

    if ((tid >> 56) != 0x04ULL) {
        set_err(
            err,
            err_cap,
            "Title ID 0x%016llx must start with 04... for a Switch 2 title.",
            (unsigned long long)tid
        );
        return false;
    }
    if ((tid & 0xFFFULL) != 0ULL) {
        set_err(
            err,
            err_cap,
            "Title ID 0x%016llx must end with 000 (application base ID).",
            (unsigned long long)tid
        );
        return false;
    }
    if (tid < NSP_SW2_PID_MIN) {
        set_err(
            err,
            err_cap,
            "Title ID 0x%016llx must be >= 0x0400000000010000 (application range).",
            (unsigned long long)tid
        );
        return false;
    }
    *out_tid = tid;
    return true;
}

bool nsp_random_title_id(
    const NspNpdmInfo *donor_opt,
    NspRngU64Fn rng_u64,
    void *rng_ctx,
    uint64_t *out_tid,
    char *out_hex_opt,
    size_t hex_cap,
    char *err,
    size_t err_cap
) {
    uint64_t pid_min = donor_opt ? donor_opt->pid_min : NSP_SW2_PID_MIN;
    uint64_t pid_max = donor_opt ? donor_opt->pid_max : NSP_SW2_PID_MAX;
    bool has_excl = donor_opt != NULL;
    uint64_t excl_pid = donor_opt ? donor_opt->host_pid : 0ULL;

    if (pid_min > NSP_SW2_PID_MAX || pid_max < NSP_SW2_PID_MIN || pid_min > pid_max) {
        set_err(
            err,
            err_cap,
            "Donor ACID range [0x%016llx..0x%016llx] contains no Switch 2 IDs.",
            (unsigned long long)pid_min,
            (unsigned long long)pid_max
        );
        return false;
    }

    uint64_t clamped_lo = pid_min < NSP_SW2_PID_MIN ? NSP_SW2_PID_MIN : pid_min;
    uint64_t clamped_hi = pid_max > NSP_SW2_PID_MAX ? NSP_SW2_PID_MAX : pid_max;
    uint64_t sw2_lo = align_up_u64(clamped_lo, 0x1000ULL);
    uint64_t sw2_hi = clamped_hi & ~0xFFFULL;
    if (sw2_lo > sw2_hi) {
        set_err(
            err,
            err_cap,
            "Donor ACID range [0x%016llx..0x%016llx] contains no Switch 2 IDs.",
            (unsigned long long)pid_min,
            (unsigned long long)pid_max
        );
        return false;
    }

    uint64_t pref_lo = sw2_lo > NSP_SW2_PREF_MIN ? sw2_lo : NSP_SW2_PREF_MIN;
    uint64_t pref_hi = sw2_hi < NSP_SW2_PREF_MAX ? sw2_hi : NSP_SW2_PREF_MAX;
    uint64_t lo = (pref_lo <= pref_hi) ? pref_lo : sw2_lo;
    uint64_t hi = (pref_lo <= pref_hi) ? pref_hi : sw2_hi;

    uint64_t count = ((hi - lo) >> 12) + 1ULL;
    if (count == 1ULL && has_excl && lo == excl_pid) {
        lo = sw2_lo;
        hi = sw2_hi;
        count = ((hi - lo) >> 12) + 1ULL;
        if (count == 1ULL && lo == excl_pid) {
            set_err(err, err_cap, "No non-colliding Switch 2 Title ID in ACID range.");
            return false;
        }
    }

    uint64_t fallback_seed = 0x5A17C0DE12345678ULL ^ (donor_opt ? donor_opt->host_pid : 0ULL);
    if (!rng_u64) {
        rng_u64 = default_fallback_rng;
        rng_ctx = &fallback_seed;
    }

    uint64_t chosen = 0ULL;
    bool found = false;
    for (unsigned attempt = 0; attempt < 32u; attempt++) {
        uint64_t idx = rng_below_u64(count, rng_u64, rng_ctx);
        uint64_t cand = lo + (idx << 12);
        if (!has_excl || cand != excl_pid) {
            chosen = cand;
            found = true;
            break;
        }
    }
    if (!found) {
        uint64_t cands[3] = {
            lo,
            (lo + 0x1000ULL <= hi) ? (lo + 0x1000ULL) : hi,
            hi
        };
        for (size_t i = 0; i < 3u; i++) {
            if (!has_excl || cands[i] != excl_pid) {
                chosen = cands[i];
                found = true;
                break;
            }
        }
    }
    if (!found) {
        set_err(err, err_cap, "Unable to select a unique Switch 2 Title ID.");
        return false;
    }

    if (out_tid) {
        *out_tid = chosen;
    }
    if (out_hex_opt && hex_cap > 0u) {
        snprintf(out_hex_opt, hex_cap, "%016llX", (unsigned long long)chosen);
    }
    return true;
}

bool nsp_normalize_sd_nro_path(
    const char *text,
    char *out_norm,
    size_t out_cap,
    char *err,
    size_t err_cap
) {
    if (!out_norm || out_cap == 0u) {
        set_err(err, err_cap, "Invalid normalized path buffer.");
        return false;
    }
    out_norm[0] = '\0';
    if (!text) {
        return true;
    }

    const char *s = text;
    while (*s && (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')) {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0u &&
           (s[len - 1u] == ' ' || s[len - 1u] == '\t' || s[len - 1u] == '\r' || s[len - 1u] == '\n')) {
        len--;
    }
    if (len == 0u) {
        return true;
    }

    char cleaned[NSP_FWD_PATH_CAP];
    if (len >= sizeof(cleaned)) {
        set_err(
            err,
            err_cap,
            "Target .nro path must be non-empty and under %u UTF-8 bytes.",
            NSP_FWD_PATH_CAP
        );
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20u) {
            set_err(err, err_cap, "Target .nro path contains invalid control characters.");
            return false;
        }
        cleaned[i] = (s[i] == '\\') ? '/' : s[i];
    }
    cleaned[len] = '\0';

    const char *rest = cleaned;
    if (ascii_strncaseeq(cleaned, "sdmc:", 5u)) {
        rest = cleaned + 5u;
    } else if (ascii_strncaseeq(cleaned, "sd:", 3u)) {
        rest = cleaned + 3u;
    }
    while (*rest == '/') {
        rest++;
    }
    if (*rest == '\0') {
        set_err(
            err,
            err_cap,
            "Target .nro path must be non-empty and under %u UTF-8 bytes.",
            NSP_FWD_PATH_CAP
        );
        return false;
    }

    int written = snprintf(out_norm, out_cap, "sdmc:/%s", rest);
    if (written < 0 || (size_t)written >= out_cap || (size_t)written >= NSP_FWD_PATH_CAP) {
        out_norm[0] = '\0';
        set_err(
            err,
            err_cap,
            "Target .nro path must be non-empty and under %u UTF-8 bytes.",
            NSP_FWD_PATH_CAP
        );
        return false;
    }
    return true;
}

/* -------------------------------------------------------------------------- */
/* NSO0 parsing, inspection, and patching                                     */
/* -------------------------------------------------------------------------- */

typedef struct {
    uint32_t flags;
    uint32_t t_foff;
    uint32_t t_size;
    uint32_t t_fsize;
    uint32_t r_foff;
    uint32_t r_size;
    uint32_t r_fsize;
    uint32_t d_foff;
    uint32_t d_size;
    uint32_t d_fsize;
    uint8_t *ro_raw;
    uint8_t *data_raw;
} NsoSegments;

static void nso_segments_free(NsoSegments *seg) {
    if (!seg) {
        return;
    }
    free(seg->ro_raw);
    free(seg->data_raw);
    memset(seg, 0, sizeof(*seg));
}

static bool nso_unpack_segments(
    const uint8_t *data,
    size_t len,
    NsoSegments *seg,
    char *err,
    size_t err_cap
) {
    memset(seg, 0, sizeof(*seg));
    if (!data || len < 0x100u || memcmp(data, "NSO0", 4) != 0) {
        set_err(
            err,
            err_cap,
            "Executable is not a valid NSO0 binary (missing 'NSO0' magic or truncated 0x100 header)."
        );
        return false;
    }

    seg->flags = rd32_le(data + 0x0Cu);
    seg->t_foff = rd32_le(data + 0x10u);
    seg->t_size = rd32_le(data + 0x18u);
    seg->r_foff = rd32_le(data + 0x20u);
    seg->r_size = rd32_le(data + 0x28u);
    seg->d_foff = rd32_le(data + 0x30u);
    seg->d_size = rd32_le(data + 0x38u);
    seg->t_fsize = rd32_le(data + 0x60u);
    seg->r_fsize = rd32_le(data + 0x64u);
    seg->d_fsize = rd32_le(data + 0x68u);

    const uint32_t foffs[3] = {seg->t_foff, seg->r_foff, seg->d_foff};
    const uint32_t fsizes[3] = {seg->t_fsize, seg->r_fsize, seg->d_fsize};
    const char *names[3] = {".text", ".rodata", ".data"};
    for (int i = 0; i < 3; i++) {
        if (fsizes[i] > 0u &&
            (foffs[i] < 0x100u || foffs[i] > len || fsizes[i] > len - foffs[i])) {
            set_err(err, err_cap, "NSO0 %s segment bounds exceed file length.", names[i]);
            return false;
        }
    }

    if (seg->r_size > MAX_NSO_DECOMP_BYTES || seg->d_size > MAX_NSO_DECOMP_BYTES) {
        set_err(err, err_cap, "NSO0 segment decompressed size exceeds limit.");
        return false;
    }

    if (seg->r_size > 0u || seg->r_fsize > 0u) {
        seg->ro_raw = (uint8_t *)malloc(seg->r_size > 0u ? seg->r_size : 1u);
        if (!seg->ro_raw) {
            nso_segments_free(seg);
            set_err(err, err_cap, "Out of memory unpacking NSO0 .rodata.");
            return false;
        }
        if (seg->flags & 0x02u) {
            if (!lz4_decompress_block(
                    data + seg->r_foff,
                    seg->r_fsize,
                    seg->ro_raw,
                    seg->r_size,
                    err,
                    err_cap
                )) {
                nso_segments_free(seg);
                return false;
            }
        } else {
            if (seg->r_fsize < seg->r_size) {
                nso_segments_free(seg);
                set_err(err, err_cap, "Truncated uncompressed NSO0 .rodata segment.");
                return false;
            }
            if (seg->r_size > 0u) {
                memcpy(seg->ro_raw, data + seg->r_foff, seg->r_size);
            }
        }
    }

    if (seg->d_size > 0u || seg->d_fsize > 0u) {
        seg->data_raw = (uint8_t *)malloc(seg->d_size > 0u ? seg->d_size : 1u);
        if (!seg->data_raw) {
            nso_segments_free(seg);
            set_err(err, err_cap, "Out of memory unpacking NSO0 .data.");
            return false;
        }
        if (seg->flags & 0x04u) {
            if (!lz4_decompress_block(
                    data + seg->d_foff,
                    seg->d_fsize,
                    seg->data_raw,
                    seg->d_size,
                    err,
                    err_cap
                )) {
                nso_segments_free(seg);
                return false;
            }
        } else {
            if (seg->d_fsize < seg->d_size) {
                nso_segments_free(seg);
                set_err(err, err_cap, "Truncated uncompressed NSO0 .data segment.");
                return false;
            }
            if (seg->d_size > 0u) {
                memcpy(seg->data_raw, data + seg->d_foff, seg->d_size);
            }
        }
    }

    return true;
}

static NsoForwarderMode classify_nso_segments(const NsoSegments *seg) {
    static const uint8_t fwd_magic[8] = {'S', 'W', '2', 'F', 'W', 'D', '0', '1'};
    static const char stock_menu[17] = "sdmc:/hbmenu.nro";

    const uint8_t *fwd = find_bytes(seg->data_raw, seg->d_size, fwd_magic, sizeof(fwd_magic));
    if (fwd && (size_t)(fwd - seg->data_raw) + NSP_FWD_STRUCT_SIZE <= seg->d_size) {
        return NSO_MODE_UNIVERSAL;
    }
    if (find_bytes(seg->ro_raw, seg->r_size, (const uint8_t *)stock_menu, sizeof(stock_menu))) {
        return NSO_MODE_STOCK_HBLOADER;
    }
    return NSO_MODE_UNSUPPORTED;
}

bool nsp_inspect_nso(
    const uint8_t *data,
    size_t len,
    NspNsoInfo *out_info,
    char *err,
    size_t err_cap
) {
    NsoSegments seg;
    if (!nso_unpack_segments(data, len, &seg, err, err_cap)) {
        return false;
    }
    NsoForwarderMode mode = classify_nso_segments(&seg);
    if (out_info) {
        out_info->size = len;
        out_info->mode = mode;
        out_info->flags = seg.flags;
        out_info->text_size = seg.t_size;
        out_info->ro_size = seg.r_size;
        out_info->data_size = seg.d_size;
    }
    nso_segments_free(&seg);
    return true;
}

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
) {
    if (!out_buf || !out_len) {
        set_err(err, err_cap, "Invalid NSO0 patch output arguments.");
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    NsoSegments seg;
    if (!nso_unpack_segments(nso_bytes, nso_len, &seg, err, err_cap)) {
        return false;
    }

    NsoForwarderMode mode = classify_nso_segments(&seg);
    if (mode == NSO_MODE_UNSUPPORTED) {
        nso_segments_free(&seg);
        set_err(
            err,
            err_cap,
            "Selected binary is not an ounce-hbloader forwarder (missing SW2FWD01 or sdmc:/hbmenu.nro)."
        );
        return false;
    }

    char norm[NSP_FWD_PATH_CAP];
    if (!nsp_normalize_sd_nro_path(nro_path ? nro_path : "", norm, sizeof(norm), err, err_cap)) {
        nso_segments_free(&seg);
        return false;
    }

    char argv_clean[NSP_FWD_ARGV_CAP];
    argv_clean[0] = '\0';
    if (nro_argv) {
        const char *a = nro_argv;
        while (*a && isspace((unsigned char)*a)) {
            a++;
        }
        size_t alen = strlen(a);
        while (alen > 0u && isspace((unsigned char)a[alen - 1u])) {
            alen--;
        }
        if (alen >= NSP_FWD_ARGV_CAP) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Arguments exceed %u UTF-8 bytes.", NSP_FWD_ARGV_CAP - 1u);
            return false;
        }
        if (alen > 0u) {
            memcpy(argv_clean, a, alen);
        }
        argv_clean[alen] = '\0';
    }

    if (norm[0] == '\0') {
        if (argv_clean[0] != '\0' || return_to_menu) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Arguments or return-to-menu require a Target .nro path.");
            return false;
        }
        uint8_t *copy = (uint8_t *)malloc(nso_len);
        if (!copy) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Out of memory copying NSO0.");
            return false;
        }
        memcpy(copy, nso_bytes, nso_len);
        nso_segments_free(&seg);
        *out_buf = copy;
        *out_len = nso_len;
        return true;
    }

    size_t norm_len = strlen(norm);
    size_t argv_len = strlen(argv_clean);

    if (mode == NSO_MODE_UNIVERSAL) {
        static const uint8_t fwd_magic[8] = {'S', 'W', '2', 'F', 'W', 'D', '0', '1'};
        const uint8_t *hit = find_bytes(seg.data_raw, seg.d_size, fwd_magic, sizeof(fwd_magic));
        size_t idx = (size_t)(hit - seg.data_raw);

        size_t t_end = (size_t)seg.t_foff + seg.t_fsize;
        size_t r_end = (size_t)seg.r_foff + seg.r_fsize;
        size_t min_d = 0x100u;
        if (t_end > min_d) {
            min_d = t_end;
        }
        if (r_end > min_d) {
            min_d = r_end;
        }
        if (seg.d_foff < min_d) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Unexpected NSO0 segment ordering (.data must be last).");
            return false;
        }

        size_t path_off = idx + 8u;
        size_t argv_off = path_off + NSP_FWD_PATH_CAP;
        size_t ret_off = argv_off + NSP_FWD_ARGV_CAP;
        memset(seg.data_raw + path_off, 0, NSP_FWD_PATH_CAP);
        memcpy(seg.data_raw + path_off, norm, norm_len);
        memset(seg.data_raw + argv_off, 0, NSP_FWD_ARGV_CAP);
        if (argv_len > 0u) {
            memcpy(seg.data_raw + argv_off, argv_clean, argv_len);
        }
        memset(seg.data_raw + ret_off, 0, 8u);
        seg.data_raw[ret_off] = return_to_menu ? 1u : 0u;

        size_t total_len = (size_t)seg.d_foff + seg.d_size;
        uint8_t *out = (uint8_t *)calloc(1u, total_len);
        if (!out) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Out of memory assembling patched universal NSO0.");
            return false;
        }
        memcpy(out, nso_bytes, 0x100u);
        uint32_t new_flags = seg.flags & ~0x04u;
        wr32_le(out + 0x0Cu, new_flags);
        wr32_le(out + 0x68u, seg.d_size);
        if (new_flags & 0x20u) {
            sha256_oneshot(seg.data_raw, seg.d_size, out + 0xE0u);
        }
        if (seg.t_fsize > 0u) {
            memcpy(out + seg.t_foff, nso_bytes + seg.t_foff, seg.t_fsize);
        }
        if (seg.r_fsize > 0u) {
            memcpy(out + seg.r_foff, nso_bytes + seg.r_foff, seg.r_fsize);
        }
        if (seg.d_size > 0u) {
            memcpy(out + seg.d_foff, seg.data_raw, seg.d_size);
        }

        nso_segments_free(&seg);
        *out_buf = out;
        *out_len = total_len;
        return true;
    }

    /* Stock ounce-hbloader patch fallback */
    if (strcmp(norm, "sdmc:/hbmenu.nro") == 0 && argv_len == 0u && !return_to_menu) {
        uint8_t *copy = (uint8_t *)malloc(nso_len);
        if (!copy) {
            nso_segments_free(&seg);
            set_err(err, err_cap, "Out of memory copying stock hbloader NSO0.");
            return false;
        }
        memcpy(copy, nso_bytes, nso_len);
        nso_segments_free(&seg);
        *out_buf = copy;
        *out_len = nso_len;
        return true;
    }
    if (argv_len > 0u || return_to_menu) {
        nso_segments_free(&seg);
        set_err(
            err,
            err_cap,
            "Custom arguments or return-to-menu require the universal loader_main."
        );
        return false;
    }
    if (norm_len > 16u) {
        nso_segments_free(&seg);
        set_err(
            err,
            err_cap,
            "Stock kaiHEN main only supports paths up to 16 chars ('%s' is %zu).",
            norm,
            norm_len
        );
        return false;
    }

    size_t t_end = (size_t)seg.t_foff + seg.t_fsize;
    if (seg.r_foff < (t_end > 0x100u ? t_end : 0x100u) || seg.d_foff < seg.r_foff) {
        nso_segments_free(&seg);
        set_err(err, err_cap, "Unexpected NSO0 segment ordering for stock .rodata patch.");
        return false;
    }

    static const char stock_menu[17] = "sdmc:/hbmenu.nro";
    uint8_t repl[17];
    memset(repl, 0, sizeof(repl));
    memcpy(repl, norm, norm_len);

    size_t cursor = 0u;
    while (cursor + sizeof(stock_menu) <= seg.r_size) {
        const uint8_t *hit = find_bytes(
            seg.ro_raw + cursor,
            seg.r_size - cursor,
            (const uint8_t *)stock_menu,
            sizeof(stock_menu)
        );
        if (!hit) {
            break;
        }
        size_t pos = (size_t)(hit - seg.ro_raw);
        memcpy(seg.ro_raw + pos, repl, sizeof(repl));
        cursor = pos + sizeof(repl);
    }

    size_t new_d_foff = (size_t)seg.r_foff + seg.r_size;
    size_t total_len = new_d_foff + seg.d_fsize;
    uint8_t *out = (uint8_t *)calloc(1u, total_len);
    if (!out) {
        nso_segments_free(&seg);
        set_err(err, err_cap, "Out of memory assembling patched stock NSO0.");
        return false;
    }
    memcpy(out, nso_bytes, 0x100u);
    uint32_t new_flags = seg.flags & ~0x02u;
    wr32_le(out + 0x0Cu, new_flags);
    wr32_le(out + 0x30u, (uint32_t)new_d_foff);
    wr32_le(out + 0x64u, seg.r_size);
    if (new_flags & 0x10u) {
        sha256_oneshot(seg.ro_raw, seg.r_size, out + 0xC0u);
    }
    if (seg.t_fsize > 0u) {
        memcpy(out + seg.t_foff, nso_bytes + seg.t_foff, seg.t_fsize);
    }
    if (seg.r_size > 0u) {
        memcpy(out + seg.r_foff, seg.ro_raw, seg.r_size);
    }
    if (seg.d_fsize > 0u) {
        memcpy(out + new_d_foff, nso_bytes + seg.d_foff, seg.d_fsize);
    }

    nso_segments_free(&seg);
    *out_buf = out;
    *out_len = total_len;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Fast seek-only NRO0 / ASET parser                                          */
/* -------------------------------------------------------------------------- */

static void stem_from_path(const char *path, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) {
        return;
    }
    const char *base = path ? path : "";
    for (const char *p = base; *p; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    size_t len = strlen(base);
    if (len >= 4u && ascii_strncaseeq(base + len - 4u, ".nro", 4u)) {
        len -= 4u;
    }
    if (len == 0u) {
        snprintf(out, out_cap, "Custom App");
        return;
    }
    size_t take = len < (out_cap - 1u) ? len : (out_cap - 1u);
    memcpy(out, base, take);
    out[take] = '\0';
}

bool nsp_parse_nro_file(
    const char *fs_path,
    const char *display_path_opt,
    NspNroMeta *out_meta,
    uint8_t **out_icon_opt,
    size_t *out_icon_size_opt,
    char *err,
    size_t err_cap
) {
    if (out_icon_opt) {
        *out_icon_opt = NULL;
    }
    if (out_icon_size_opt) {
        *out_icon_size_opt = 0;
    }
    if (!fs_path || !fs_path[0] || !out_meta) {
        set_err(err, err_cap, "Invalid NRO path.");
        return false;
    }

    memset(out_meta, 0, sizeof(*out_meta));
    stem_from_path(display_path_opt ? display_path_opt : fs_path, out_meta->name, sizeof(out_meta->name));
    snprintf(out_meta->author, sizeof(out_meta->author), "Homebrew");
    snprintf(out_meta->version, sizeof(out_meta->version), "1.0.0");

    FILE *fp = fopen(fs_path, "rb");
    if (!fp) {
        set_err(err, err_cap, "Cannot open '%s': %s", fs_path, strerror(errno));
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        set_err(err, err_cap, "Failed to seek '%s'.", fs_path);
        return false;
    }
    long fsz = ftell(fp);
    if (fsz < 0x80 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        set_err(err, err_cap, "'%s' is too small to be an NRO0 file.", fs_path);
        return false;
    }
    uint64_t file_size = (uint64_t)fsz;
    out_meta->file_size = file_size;

    uint8_t hdr[0x80];
    if (fread(hdr, 1u, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        set_err(err, err_cap, "Failed reading NRO0 header from '%s'.", fs_path);
        return false;
    }
    if (memcmp(hdr + 0x10, "NRO0", 4) != 0) {
        fclose(fp);
        set_err(err, err_cap, "'%s' is not a valid NRO0 file (missing 'NRO0' magic).", fs_path);
        return false;
    }

    uint32_t nro_size = rd32_le(hdr + 0x18);
    if (nro_size < 0x80u || (uint64_t)nro_size > file_size) {
        fclose(fp);
        set_err(err, err_cap, "'%s' has an invalid NRO0 size field (%u).", fs_path, nro_size);
        return false;
    }
    out_meta->nro_size = (uint64_t)nro_size;

    if ((uint64_t)nro_size + 0x38ULL <= file_size && fseek(fp, (long)nro_size, SEEK_SET) == 0) {
        uint8_t aset[0x38];
        if (fread(aset, 1u, sizeof(aset), fp) == sizeof(aset) && memcmp(aset, "ASET", 4) == 0) {
            out_meta->has_aset = true;
            uint64_t icon_off = rd64_le(aset + 0x08u);
            uint64_t icon_size = rd64_le(aset + 0x10u);
            uint64_t nacp_off = rd64_le(aset + 0x18u);
            uint64_t nacp_size = rd64_le(aset + 0x20u);

            if (icon_size > 0ULL &&
                icon_off <= file_size - nro_size &&
                icon_size <= file_size - nro_size - icon_off) {
                out_meta->has_icon = true;
                if (out_icon_opt && out_icon_size_opt && icon_size <= MAX_NRO_ICON_BYTES) {
                    uint8_t *ibuf = (uint8_t *)malloc((size_t)icon_size);
                    if (ibuf) {
                        if (fseek(fp, (long)(nro_size + icon_off), SEEK_SET) == 0 &&
                            fread(ibuf, 1u, (size_t)icon_size, fp) == (size_t)icon_size) {
                            *out_icon_opt = ibuf;
                            *out_icon_size_opt = (size_t)icon_size;
                        } else {
                            free(ibuf);
                        }
                    }
                }
            }

            if (nacp_size >= 0x3070ULL &&
                nacp_off <= file_size - nro_size &&
                nacp_size <= file_size - nro_size - nacp_off) {
                uint8_t *nacp = (uint8_t *)malloc(0x3070u);
                if (nacp) {
                    if (fseek(fp, (long)(nro_size + nacp_off), SEEK_SET) == 0 &&
                        fread(nacp, 1u, 0x3070u, fp) == 0x3070u) {
                        for (size_t i = 0; i < 16u; i++) {
                            size_t base = i * 0x300u;
                            char tmp_name[512];
                            utf8_copy_trimmed_capped(nacp + base, 0x200u, tmp_name, sizeof(tmp_name), 0x1FFu);
                            if (tmp_name[0] != '\0') {
                                memcpy(out_meta->name, tmp_name, sizeof(out_meta->name));
                                break;
                            }
                        }
                        for (size_t i = 0; i < 16u; i++) {
                            size_t base = i * 0x300u;
                            char tmp_auth[256];
                            utf8_copy_trimmed_capped(nacp + base + 0x200u, 0x100u, tmp_auth, sizeof(tmp_auth), 0xFFu);
                            if (tmp_auth[0] != '\0') {
                                memcpy(out_meta->author, tmp_auth, sizeof(out_meta->author));
                                break;
                            }
                        }
                        {
                            char tmp_ver[16];
                            utf8_copy_trimmed_capped(nacp + 0x3060u, 0x10u, tmp_ver, sizeof(tmp_ver), 0x0Fu);
                            if (tmp_ver[0] != '\0') {
                                memcpy(out_meta->version, tmp_ver, sizeof(out_meta->version));
                            }
                        }
                    }
                    free(nacp);
                }
            }
        }
    }

    fclose(fp);
    return true;
}

/* -------------------------------------------------------------------------- */
/* Baseline JPEG validation, default icon synthesis, and icon conversion      */
/* -------------------------------------------------------------------------- */

bool nsp_validate_baseline_jpeg(
    const uint8_t *jpeg,
    size_t len,
    int *out_w_opt,
    int *out_h_opt,
    char *err,
    size_t err_cap
) {
    if (out_w_opt) {
        *out_w_opt = 0;
    }
    if (out_h_opt) {
        *out_h_opt = 0;
    }
    if (!jpeg || len < 4u) {
        set_err(err, err_cap, "Invalid JPEG header/trailer (missing SOI or EOI).");
        return false;
    }
    if (len > NSP_MAX_ICON_BYTES) {
        set_err(err, err_cap, "JPEG icon exceeds %u bytes (%zu B).", NSP_MAX_ICON_BYTES, len);
        return false;
    }
    if (jpeg[0] != 0xFFu || jpeg[1] != 0xD8u ||
        jpeg[len - 2u] != 0xFFu || jpeg[len - 1u] != 0xD9u) {
        set_err(err, err_cap, "Invalid JPEG header/trailer (missing SOI or EOI).");
        return false;
    }

    size_t pos = 2u;
    bool has_sof0 = false;
    int width = 0;
    int height = 0;

    while (pos < len) {
        if (jpeg[pos] != 0xFFu) {
            set_err(err, err_cap, "Malformed JPEG marker alignment before SOS.");
            return false;
        }
        while (pos < len && jpeg[pos] == 0xFFu) {
            pos++;
        }
        if (pos >= len) {
            break;
        }
        uint8_t marker = jpeg[pos++];
        if (marker == 0x00u || marker == 0x01u || marker == 0xD9u ||
            (marker >= 0xD0u && marker <= 0xD7u)) {
            if (marker == 0xD9u) {
                break;
            }
            continue;
        }
        if (marker == 0xC2u) {
            set_err(err, err_cap, "JPEG icon must be baseline (SOF0), not progressive (SOF2).");
            return false;
        }
        if (marker == 0xDAu) {
            break;
        }
        if (pos + 2u > len) {
            set_err(err, err_cap, "Truncated JPEG marker segment.");
            return false;
        }
        uint16_t seg_len = rd16_be(jpeg + pos);
        if (seg_len < 2u || pos + seg_len > len) {
            set_err(err, err_cap, "Invalid JPEG marker segment length.");
            return false;
        }
        if (marker == 0xC0u) {
            if (seg_len < 8u) {
                set_err(err, err_cap, "Truncated JPEG SOF0 segment.");
                return false;
            }
            uint8_t precision = jpeg[pos + 2u];
            height = (int)rd16_be(jpeg + pos + 3u);
            width = (int)rd16_be(jpeg + pos + 5u);
            uint8_t comp = jpeg[pos + 7u];
            if (precision != 8u || comp != 3u) {
                set_err(err, err_cap, "JPEG icon SOF0 must be 8-bit 3-component RGB.");
                return false;
            }
            has_sof0 = true;
        }
        pos += seg_len;
    }

    if (!has_sof0) {
        set_err(err, err_cap, "JPEG icon is missing a baseline SOF0 frame.");
        return false;
    }
    if (out_w_opt) {
        *out_w_opt = width;
    }
    if (out_h_opt) {
        *out_h_opt = height;
    }
    return true;
}

static float round_rect_sdf(float x, float y, float cx, float cy, float half, float rad) {
    float dx = fabsf(x - cx) - (half - rad);
    float dy = fabsf(y - cy) - (half - rad);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float inside = dx > dy ? dx : dy;
    if (inside > 0.0f) {
        inside = 0.0f;
    }
    return sqrtf(ox * ox + oy * oy) + inside - rad;
}

static void mix_rgb(uint8_t dst[3], uint8_t r, uint8_t g, uint8_t b, float alpha) {
    if (alpha <= 0.0f) {
        return;
    }
    if (alpha >= 1.0f) {
        dst[0] = r;
        dst[1] = g;
        dst[2] = b;
        return;
    }
    float inv = 1.0f - alpha;
    dst[0] = (uint8_t)(dst[0] * inv + r * alpha + 0.5f);
    dst[1] = (uint8_t)(dst[1] * inv + g * alpha + 0.5f);
    dst[2] = (uint8_t)(dst[2] * inv + b * alpha + 0.5f);
}

static float dist_point_seg(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax;
    float vy = by - ay;
    float wx = px - ax;
    float wy = py - ay;
    float len2 = vx * vx + vy * vy;
    float t = (len2 > 0.0f) ? ((wx * vx + wy * vy) / len2) : 0.0f;
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }
    float dx = px - (ax + t * vx);
    float dy = py - (ay + t * vy);
    return sqrtf(dx * dx + dy * dy);
}

void nsp_render_default_icon_rgb(uint8_t *out_rgb_256) {
    if (!out_rgb_256) {
        return;
    }

    const double two_pi = 2.0 * M_PI;
    const float cx = 128.0f;
    const float cy = 96.25f;
    const float badge_half = 50.0f;
    const float badge_rad = 17.0f;
    const float cube_r = 29.5f;
    const float dx_c = cube_r * 0.8660254f;
    const float dy_c = cube_r * 0.5f;

    /* 2x2 supersampling at 512x512 virtual resolution -> crisp 256x256 output. */
    for (int y = 0; y < 256; y++) {
        for (int x = 0; x < 256; x++) {
            uint32_t acc_r = 0u, acc_g = 0u, acc_b = 0u;
            for (int sy = 0; sy < 2; sy++) {
                for (int sx = 0; sx < 2; sx++) {
                    float px = (float)x + (sx == 0 ? 0.25f : 0.75f);
                    float py = (float)y + (sy == 0 ? 0.25f : 0.75f);

                    float t = (px + py) / 510.0f;
                    uint8_t c[3] = {
                        (uint8_t)(20.0f + 11.0f * t + 0.5f),
                        (uint8_t)(24.0f + 19.0f * t + 0.5f),
                        (uint8_t)(36.0f + 32.0f * t + 0.5f)
                    };

                    static const float w_base[3] = {176.25f, 195.0f, 215.0f};
                    static const float w_amp[3]  = {9.5f, 8.0f, 6.5f};
                    static const float w_freq[3] = {1.35f, 1.65f, 1.25f};
                    static const float w_ph[3]   = {0.4f, 2.2f, 4.1f};
                    static const uint8_t w_col[3][3] = {
                        {42u, 74u, 138u},
                        {34u, 132u, 148u},
                        {72u, 198u, 214u}
                    };
                    for (int w = 0; w < 3; w++) {
                        float wy = w_base[w] +
                                   w_amp[w] * (float)sin(((double)px / 256.0) * two_pi * w_freq[w] + w_ph[w]);
                        float cov = (py - wy) + 0.5f;
                        if (cov > 0.0f) {
                            if (cov > 1.0f) {
                                cov = 1.0f;
                            }
                            mix_rgb(c, w_col[w][0], w_col[w][1], w_col[w][2], cov);
                        }
                    }

                    /* Center rounded dark tile + cyan rim */
                    float sdf = round_rect_sdf(px, py, cx, cy, badge_half, badge_rad);
                    if (sdf < 1.0f) {
                        float fill_cov = 0.5f - sdf;
                        if (fill_cov > 1.0f) {
                            fill_cov = 1.0f;
                        }
                        if (fill_cov > 0.0f) {
                            mix_rgb(c, 38u, 52u, 80u, fill_cov);
                        }
                        float rim = 1.2f - fabsf(sdf);
                        if (rim > 0.0f) {
                            if (rim > 1.0f) {
                                rim = 1.0f;
                            }
                            mix_rgb(c, 77u, 163u, 255u, rim);
                        }
                    }

                    /* Isometric 3-face cube inside badge (centered at cx, cy) */
                    float rx = px - cx;
                    float ry = py - cy;
                    float adx = fabsf(rx);
                    if (adx <= dx_c) {
                        /* Hexagon bounds: abs(ry) <= cube_r - abs(rx)*(dy_c/dx_c) */
                        float top_bound = -(cube_r - adx * (dy_c / dx_c));
                        float bot_bound = (cube_r - adx * (dy_c / dx_c));
                        if (ry >= top_bound - 0.5f && ry <= bot_bound + 0.5f) {
                            /* Top split is y = -abs(x)*(dy_c/dx_c); bottom split is x = 0. */
                            float slope_top = -adx * (dy_c / dx_c);
                            const uint8_t *face = NULL;
                            static const uint8_t col_top[3] = {240u, 246u, 255u};
                            static const uint8_t col_left[3] = {184u, 212u, 248u};
                            static const uint8_t col_right[3] = {111u, 182u, 255u};
                            if (ry < slope_top) {
                                face = col_top;
                            } else if (rx < 0.0f) {
                                face = col_left;
                            } else {
                                face = col_right;
                            }
                            float edge_top = ry - top_bound + 0.5f;
                            float edge_bot = bot_bound - ry + 0.5f;
                            float edge_x = (dx_c - adx) + 0.5f;
                            float cov = edge_top < edge_bot ? edge_top : edge_bot;
                            if (edge_x < cov) {
                                cov = edge_x;
                            }
                            if (cov > 1.0f) {
                                cov = 1.0f;
                            }
                            if (cov > 0.0f) {
                                mix_rgb(c, face[0], face[1], face[2], cov);
                            }

                            /* Crisp inner seam lines matching badge background */
                            float d1 = dist_point_seg(rx, ry, 0.0f, 0.0f, -dx_c, -dy_c);
                            float d2 = dist_point_seg(rx, ry, 0.0f, 0.0f, dx_c, -dy_c);
                            float d3 = dist_point_seg(rx, ry, 0.0f, 0.0f, 0.0f, cube_r);
                            float dmin = d1 < d2 ? d1 : d2;
                            if (d3 < dmin) {
                                dmin = d3;
                            }
                            float seam = 1.15f - dmin;
                            if (seam > 0.0f) {
                                if (seam > 1.0f) {
                                    seam = 1.0f;
                                }
                                mix_rgb(c, 38u, 52u, 80u, seam);
                            }
                        }
                    }

                    acc_r += c[0];
                    acc_g += c[1];
                    acc_b += c[2];
                }
            }

            size_t idx = ((size_t)y * 256u + (size_t)x) * 3u;
            out_rgb_256[idx + 0u] = (uint8_t)(acc_r >> 2);
            out_rgb_256[idx + 1u] = (uint8_t)(acc_g >> 2);
            out_rgb_256[idx + 2u] = (uint8_t)(acc_b >> 2);
        }
    }
}

static bool decode_and_resize_icon_rgb(
    const uint8_t *icon_bytes_opt,
    size_t icon_size,
    uint8_t **out_rgb_256,
    char *err,
    size_t err_cap
) {
    uint8_t *rgb = (uint8_t *)malloc(NSP_ICON_RGB_BYTES);
    if (!rgb) {
        set_err(err, err_cap, "Out of memory allocating icon buffer.");
        return false;
    }

    if (!icon_bytes_opt || icon_size == 0u) {
        nsp_render_default_icon_rgb(rgb);
        *out_rgb_256 = rgb;
        return true;
    }

    int w = 0, h = 0, comp = 0;
    stbi_uc *decoded = stbi_load_from_memory(icon_bytes_opt, (int)icon_size, &w, &h, &comp, 4);
    if (!decoded || w <= 0 || h <= 0) {
        free(rgb);
        set_err(err, err_cap, "Failed to decode embedded/custom icon image.");
        return false;
    }

    /* Composite alpha onto #12161E (18, 22, 30) in-place so sampling is exact RGB. */
    size_t total_px = (size_t)w * (size_t)h;
    for (size_t i = 0; i < total_px; i++) {
        uint8_t *p = decoded + i * 4u;
        uint32_t a = p[3];
        if (a < 255u) {
            uint32_t inv = 255u - a;
            p[0] = (uint8_t)((p[0] * a + 18u * inv + 127u) / 255u);
            p[1] = (uint8_t)((p[1] * a + 22u * inv + 127u) / 255u);
            p[2] = (uint8_t)((p[2] * a + 30u * inv + 127u) / 255u);
            p[3] = 255u;
        }
    }

    int side = w < h ? w : h;
    int crop_x = (w - side) / 2;
    int crop_y = (h - side) / 2;

    if (side == 256) {
        for (int dy = 0; dy < 256; dy++) {
            const uint8_t *row = decoded + (((size_t)(crop_y + dy) * (size_t)w) + (size_t)crop_x) * 4u;
            uint8_t *dst = rgb + (size_t)dy * 256u * 3u;
            for (int dx = 0; dx < 256; dx++) {
                dst[dx * 3 + 0] = row[dx * 4 + 0];
                dst[dx * 3 + 1] = row[dx * 4 + 1];
                dst[dx * 3 + 2] = row[dx * 4 + 2];
            }
        }
    } else {
        /* 2x2 subpixel bilinear sampling for clean up- and down-scaling. */
        float scale = (float)side / 256.0f;
        for (int dy = 0; dy < 256; dy++) {
            for (int dx = 0; dx < 256; dx++) {
                float acc[3] = {0.0f, 0.0f, 0.0f};
                for (int sy = 0; sy < 2; sy++) {
                    for (int sx = 0; sx < 2; sx++) {
                        float u = (float)crop_x + (((float)dx + (sx == 0 ? 0.25f : 0.75f)) * scale) - 0.5f;
                        float v = (float)crop_y + (((float)dy + (sy == 0 ? 0.25f : 0.75f)) * scale) - 0.5f;
                        if (u < 0.0f) {
                            u = 0.0f;
                        } else if (u > (float)(w - 1)) {
                            u = (float)(w - 1);
                        }
                        if (v < 0.0f) {
                            v = 0.0f;
                        } else if (v > (float)(h - 1)) {
                            v = (float)(h - 1);
                        }
                        int x0 = (int)u;
                        int y0 = (int)v;
                        int x1 = (x0 + 1 < w) ? (x0 + 1) : x0;
                        int y1 = (y0 + 1 < h) ? (y0 + 1) : y0;
                        float fx = u - (float)x0;
                        float fy = v - (float)y0;
                        const uint8_t *p00 = decoded + ((size_t)y0 * (size_t)w + (size_t)x0) * 4u;
                        const uint8_t *p10 = decoded + ((size_t)y0 * (size_t)w + (size_t)x1) * 4u;
                        const uint8_t *p01 = decoded + ((size_t)y1 * (size_t)w + (size_t)x0) * 4u;
                        const uint8_t *p11 = decoded + ((size_t)y1 * (size_t)w + (size_t)x1) * 4u;
                        for (int ch = 0; ch < 3; ch++) {
                            float top = p00[ch] * (1.0f - fx) + p10[ch] * fx;
                            float bot = p01[ch] * (1.0f - fx) + p11[ch] * fx;
                            acc[ch] += top * (1.0f - fy) + bot * fy;
                        }
                    }
                }
                size_t dst_i = ((size_t)dy * 256u + (size_t)dx) * 3u;
                rgb[dst_i + 0u] = (uint8_t)(acc[0] * 0.25f + 0.5f);
                rgb[dst_i + 1u] = (uint8_t)(acc[1] * 0.25f + 0.5f);
                rgb[dst_i + 2u] = (uint8_t)(acc[2] * 0.25f + 0.5f);
            }
        }
    }

    stbi_image_free(decoded);
    *out_rgb_256 = rgb;
    return true;
}

bool nsp_render_icon_preview_rgba(
    const uint8_t *icon_bytes_opt,
    size_t icon_size,
    uint8_t *out_rgba_256,
    char *err,
    size_t err_cap
) {
    if (!out_rgba_256) {
        set_err(err, err_cap, "Invalid preview icon buffer.");
        return false;
    }
    uint8_t *rgb = NULL;
    if (!decode_and_resize_icon_rgb(icon_bytes_opt, icon_size, &rgb, err, err_cap)) {
        return false;
    }
    for (size_t i = 0; i < (size_t)NSP_ICON_SIZE * NSP_ICON_SIZE; i++) {
        out_rgba_256[i * 4u + 0u] = rgb[i * 3u + 0u];
        out_rgba_256[i * 4u + 1u] = rgb[i * 3u + 1u];
        out_rgba_256[i * 4u + 2u] = rgb[i * 3u + 2u];
        out_rgba_256[i * 4u + 3u] = 255u;
    }
    free(rgb);
    return true;
}

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool oom;
} DynBuf;

static void stbi_append_fn(void *ctx, void *chunk, int size) {
    DynBuf *b = (DynBuf *)ctx;
    if (!b || b->oom || size <= 0) {
        return;
    }
    size_t add = (size_t)size;
    if (b->len + add > b->cap) {
        size_t new_cap = b->cap ? b->cap * 2u : 32768u;
        while (new_cap < b->len + add) {
            new_cap *= 2u;
        }
        uint8_t *nb = (uint8_t *)realloc(b->data, new_cap);
        if (!nb) {
            b->oom = true;
            return;
        }
        b->data = nb;
        b->cap = new_cap;
    }
    memcpy(b->data + b->len, chunk, add);
    b->len += add;
}

static void trim_ascii_slice(const char *s, const char **out_ptr, size_t *out_len) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') {
        s++;
    }
    size_t len = strlen(s);
    while (len > 0u &&
           (s[len - 1u] == ' ' || s[len - 1u] == '\t' ||
            s[len - 1u] == '\r' || s[len - 1u] == '\n')) {
        len--;
    }
    *out_ptr = s;
    *out_len = len;
}

bool nsp_prepare_icon_jpeg(
    const uint8_t *icon_bytes_opt,
    size_t icon_size,
    uint8_t **out_jpeg,
    size_t *out_jpeg_len,
    char *err,
    size_t err_cap
) {
    if (!out_jpeg || !out_jpeg_len) {
        set_err(err, err_cap, "Invalid JPEG output pointers.");
        return false;
    }
    *out_jpeg = NULL;
    *out_jpeg_len = 0;

    uint8_t *rgb = NULL;
    if (!decode_and_resize_icon_rgb(icon_bytes_opt, icon_size, &rgb, err, err_cap)) {
        return false;
    }

    static const int qualities[5] = {90, 85, 80, 70, 60};
    for (int qi = 0; qi < 5; qi++) {
        DynBuf db = {NULL, 0u, 0u, false};
        int ok = stbi_write_jpg_to_func(stbi_append_fn, &db, 256, 256, 3, rgb, qualities[qi]);
        if (ok && !db.oom && db.len > 0u && db.len <= NSP_MAX_ICON_BYTES) {
            int w = 0, h = 0;
            if (nsp_validate_baseline_jpeg(db.data, db.len, &w, &h, err, err_cap) &&
                w == 256 && h == 256) {
                free(rgb);
                *out_jpeg = db.data;
                *out_jpeg_len = db.len;
                return true;
            }
        }
        free(db.data);
    }

    free(rgb);
    set_err(err, err_cap, "Could not compress JPEG icon under 128 KiB even at quality=60.");
    return false;
}

/* -------------------------------------------------------------------------- */
/* NACP / CNMT / PFS0 / RomFS / IVFC / NCA3                                   */
/* -------------------------------------------------------------------------- */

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
) {
    if (!out_nacp || !out_len || !name || !author || !version_str) {
        set_err(err, err_cap, "Invalid NACP arguments.");
        return false;
    }
    *out_nacp = NULL;
    *out_len = 0;

    const char *name_ptr = NULL;
    const char *auth_ptr = NULL;
    const char *ver_ptr = NULL;
    size_t name_len = 0u;
    size_t auth_len = 0u;
    size_t ver_len = 0u;
    trim_ascii_slice(name, &name_ptr, &name_len);
    trim_ascii_slice(author, &auth_ptr, &auth_len);
    trim_ascii_slice(version_str, &ver_ptr, &ver_len);

    if (name_len == 0u || name_len > 0x1FFu) {
        set_err(err, err_cap, "Title name must be 1..511 UTF-8 bytes.");
        return false;
    }
    if (auth_len == 0u || auth_len > 0xFFu) {
        set_err(err, err_cap, "Publisher must be non-empty and <= 255 UTF-8 bytes.");
        return false;
    }
    if (ver_len == 0u || ver_len > 0x0Fu) {
        set_err(err, err_cap, "Version string must be 1..15 UTF-8 bytes.");
        return false;
    }

    uint8_t *nacp = (uint8_t *)calloc(1u, 0x4000u);
    if (!nacp) {
        set_err(err, err_cap, "Out of memory allocating control.nacp.");
        return false;
    }

    for (size_t i = 0; i < 16u; i++) {
        size_t base = 0x300u * i;
        memcpy(nacp + base, name_ptr, name_len);
        memcpy(nacp + base + 0x200u, auth_ptr, auth_len);
    }

    nacp[0x3025u] = no_user_select ? 0u : 1u;
    wr32_le(nacp + 0x302Cu, 1u); /* SupportedLanguageFlag: American English */
    nacp[0x3035u] = 2u;          /* VideoCapture: On */
    wr64_le(nacp + 0x3038u, title_id);
    memcpy(nacp + 0x3060u, ver_ptr, ver_len);
    wr64_le(nacp + 0x3070u, title_id + 0x1000ULL);
    wr64_le(nacp + 0x3078u, title_id);

    if (no_user_select) {
        wr64_le(nacp + 0x3168u, 0x400000ULL);
        wr64_le(nacp + 0x3170u, 0x100000ULL);
        wr64_le(nacp + 0x3178u, 0x100000ULL);
    } else {
        wr64_le(nacp + 0x3080u, 0x100000ULL);
        wr64_le(nacp + 0x3088u, 0x100000ULL);
        wr64_le(nacp + 0x3168u, 0x400000ULL);
    }

    nacp[0x3214u] = 3u;
    nacp[0x3217u] = 1u;

    *out_nacp = nacp;
    *out_len = 0x4000u;
    return true;
}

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
) {
    if (!out_cnmt || !out_len || !prog_sha || !ctrl_sha) {
        set_err(err, err_cap, "Invalid CNMT arguments.");
        return false;
    }
    size_t sz = 0xC0u;
    uint8_t *cnmt = (uint8_t *)calloc(1u, sz);
    if (!cnmt) {
        set_err(err, err_cap, "Out of memory allocating CNMT.");
        return false;
    }

    wr64_le(cnmt + 0x00u, title_id);
    wr32_le(cnmt + 0x08u, 0u);
    cnmt[0x0Cu] = 0x80u; /* META_APPLICATION */
    wr16_le(cnmt + 0x0Eu, 0x10u);
    wr16_le(cnmt + 0x10u, 2u);
    wr64_le(cnmt + 0x20u, title_id | 0x800ULL);

    const uint8_t *shas[2] = {prog_sha, ctrl_sha};
    const uint64_t sizes[2] = {prog_size, ctrl_size};
    const uint8_t ctypes[2] = {1u, 3u}; /* CONTENT_PROGRAM, CONTENT_CONTROL */
    for (size_t i = 0; i < 2u; i++) {
        size_t at = 0x30u + 0x38u * i;
        memcpy(cnmt + at, shas[i], 32u);
        memcpy(cnmt + at + 0x20u, shas[i], 16u);
        wr32_le(cnmt + at + 0x30u, (uint32_t)(sizes[i] & 0xFFFFFFFFULL));
        cnmt[at + 0x34u] = (uint8_t)((sizes[i] >> 32) & 0xFFu);
        cnmt[at + 0x35u] = (uint8_t)((sizes[i] >> 40) & 0xFFu);
        cnmt[at + 0x36u] = ctypes[i];
    }

    *out_cnmt = cnmt;
    *out_len = sz;
    return true;
}

static int cmp_pfs0_entries(const void *a, const void *b) {
    const NspMemEntry *ea = *(const NspMemEntry *const *)a;
    const NspMemEntry *eb = *(const NspMemEntry *const *)b;
    const unsigned char *sa = (const unsigned char *)ea->name;
    const unsigned char *sb = (const unsigned char *)eb->name;
    while (*sa && *sa == *sb) {
        sa++;
        sb++;
    }
    return (int)*sa - (int)*sb;
}

bool nsp_build_pfs0(
    const NspMemEntry *entries,
    size_t count,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
) {
    if (!out_buf || !out_len || (count > 0u && !entries) || count > 64u) {
        set_err(err, err_cap, "Invalid PFS0 build arguments.");
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    const NspMemEntry *sorted[64];
    size_t str_size = 0u;
    size_t payload_total = 0u;
    for (size_t i = 0; i < count; i++) {
        if (!entries[i].name) {
            set_err(err, err_cap, "PFS0 entry has NULL filename.");
            return false;
        }
        sorted[i] = &entries[i];
        str_size += strlen(entries[i].name) + 1u;
        payload_total += entries[i].size;
    }
    if (count > 1u) {
        qsort(sorted, count, sizeof(sorted[0]), cmp_pfs0_entries);
    }

    size_t header_size = 16u + 0x18u * count + str_size;
    size_t total_size = header_size + payload_total;
    uint8_t *out = (uint8_t *)calloc(1u, total_size);
    if (!out) {
        set_err(err, err_cap, "Out of memory allocating PFS0 (%zu B).", total_size);
        return false;
    }

    memcpy(out, "PFS0", 4u);
    wr32_le(out + 4u, (uint32_t)count);
    wr32_le(out + 8u, (uint32_t)str_size);
    wr32_le(out + 12u, 0u);

    size_t name_at = 0u;
    size_t data_at = 0u;
    size_t strtab_base = 16u + 0x18u * count;
    size_t payload_cursor = header_size;

    for (size_t i = 0; i < count; i++) {
        const NspMemEntry *e = sorted[i];
        size_t nlen = strlen(e->name);
        uint8_t *ent = out + 16u + 0x18u * i;
        wr64_le(ent + 0x00u, (uint64_t)data_at);
        wr64_le(ent + 0x08u, (uint64_t)e->size);
        wr32_le(ent + 0x10u, (uint32_t)name_at);
        wr32_le(ent + 0x14u, 0u);

        memcpy(out + strtab_base + name_at, e->name, nlen + 1u);
        name_at += nlen + 1u;

        if (e->size > 0u && e->data) {
            memcpy(out + payload_cursor, e->data, e->size);
        }
        payload_cursor += e->size;
        data_at += e->size;
    }

    *out_buf = out;
    *out_len = total_size;
    return true;
}

static uint32_t romfs_name_hash(uint32_t parent, const uint8_t *name, size_t len) {
    uint32_t v = parent ^ 123456789u;
    for (size_t i = 0; i < len; i++) {
        v = ((v >> 5) | (v << 27)) ^ (uint32_t)name[i];
    }
    return v;
}

static size_t romfs_hash_count(size_t entries) {
    if (entries < 3u) {
        return 3u;
    }
    if (entries < 19u) {
        return entries | 1u;
    }
    size_t c = entries;
    static const size_t primes[7] = {2u, 3u, 5u, 7u, 11u, 13u, 17u};
    for (;;) {
        bool div = false;
        for (size_t p = 0; p < 7u; p++) {
            if (c % primes[p] == 0u) {
                div = true;
                break;
            }
        }
        if (!div) {
            return c;
        }
        c++;
    }
}

bool nsp_build_small_romfs(
    const NspMemEntry *entries,
    size_t count,
    uint8_t **out_buf,
    size_t *out_len,
    char *err,
    size_t err_cap
) {
    if (!out_buf || !out_len || (count > 0u && !entries)) {
        set_err(err, err_cap, "Invalid RomFS build arguments.");
        return false;
    }
    *out_buf = NULL;
    *out_len = 0;

    size_t hd = romfs_hash_count(1u);
    size_t hf = romfs_hash_count(count);

    size_t fmeta = 0u;
    size_t data_size = 0u;
    for (size_t i = 0; i < count; i++) {
        size_t nlen = strlen(entries[i].name);
        fmeta += align_up_sz(0x20u + nlen, 4u);
        data_size = align_up_sz(data_size, 0x10u) + entries[i].size;
    }

    size_t dh_at = 0x50u;
    size_t dm_at = dh_at + 4u * hd;
    size_t fh_at = dm_at + 0x18u;
    size_t fm_at = fh_at + 4u * hf;
    size_t data_at = align_up_sz(fm_at + fmeta, 0x10u);
    size_t total = data_at + data_size;

    uint8_t *img = (uint8_t *)calloc(1u, total);
    if (!img) {
        set_err(err, err_cap, "Out of memory allocating RomFS (%zu B).", total);
        return false;
    }

    wr64_le(img + 0x00u, 0x50ULL);
    wr64_le(img + 0x08u, (uint64_t)dh_at);
    wr64_le(img + 0x10u, (uint64_t)(4u * hd));
    wr64_le(img + 0x18u, (uint64_t)dm_at);
    wr64_le(img + 0x20u, 0x18ULL);
    wr64_le(img + 0x28u, (uint64_t)fh_at);
    wr64_le(img + 0x30u, (uint64_t)(4u * hf));
    wr64_le(img + 0x38u, (uint64_t)fm_at);
    wr64_le(img + 0x40u, (uint64_t)fmeta);
    wr64_le(img + 0x48u, (uint64_t)data_at);

    memset(img + dh_at, 0xFF, 4u * hd);
    memset(img + fh_at, 0xFF, 4u * hf);

    uint32_t root_bucket = romfs_name_hash(0u, (const uint8_t *)"", 0u) % (uint32_t)hd;
    wr32_le(img + dh_at + 4u * root_bucket, 0u);
    wr32_le(img + dm_at + 0x00u, 0u);
    wr32_le(img + dm_at + 0x04u, NSP_ROMFS_NONE);
    wr32_le(img + dm_at + 0x08u, NSP_ROMFS_NONE);
    wr32_le(img + dm_at + 0x0Cu, count > 0u ? 0u : NSP_ROMFS_NONE);
    wr32_le(img + dm_at + 0x10u, NSP_ROMFS_NONE);
    wr32_le(img + dm_at + 0x14u, 0u);

    size_t meta = 0u;
    size_t off = 0u;
    for (size_t i = 0; i < count; i++) {
        size_t nlen = strlen(entries[i].name);
        size_t next_meta = meta + align_up_sz(0x20u + nlen, 4u);
        off = align_up_sz(off, 0x10u);

        uint32_t bucket_idx = romfs_name_hash(0u, (const uint8_t *)entries[i].name, nlen) % (uint32_t)hf;
        uint32_t prev_bucket = rd32_le(img + fh_at + 4u * bucket_idx);
        wr32_le(img + fh_at + 4u * bucket_idx, (uint32_t)meta);

        uint8_t *rec = img + fm_at + meta;
        wr32_le(rec + 0x00u, 0u);
        wr32_le(rec + 0x04u, (i + 1u < count) ? (uint32_t)next_meta : NSP_ROMFS_NONE);
        wr64_le(rec + 0x08u, (uint64_t)off);
        wr64_le(rec + 0x10u, (uint64_t)entries[i].size);
        wr32_le(rec + 0x18u, prev_bucket);
        wr32_le(rec + 0x1Cu, (uint32_t)nlen);
        memcpy(rec + 0x20u, entries[i].name, nlen);

        if (entries[i].size > 0u && entries[i].data) {
            memcpy(img + data_at + off, entries[i].data, entries[i].size);
        }
        off += entries[i].size;
        meta = next_meta;
    }

    *out_buf = img;
    *out_len = total;
    return true;
}

bool nsp_make_pfs_section(
    const uint8_t *pfs_bytes,
    size_t pfs_len,
    uint8_t out_fs_hdr[0x200],
    uint8_t **out_payload,
    size_t *out_payload_len,
    char *err,
    size_t err_cap
) {
    if (!pfs_bytes || !out_fs_hdr || !out_payload || !out_payload_len) {
        set_err(err, err_cap, "Invalid PFS section arguments.");
        return false;
    }
    size_t blocks = (pfs_len + NSP_PFS_BLOCK - 1u) / NSP_PFS_BLOCK;
    size_t table_size = 32u * blocks;
    size_t body_at = align_up_sz(table_size, 0x200u);
    size_t total_size = align_up_sz(body_at + pfs_len, 0x200u);

    uint8_t *payload = (uint8_t *)calloc(1u, total_size);
    if (!payload) {
        set_err(err, err_cap, "Out of memory allocating PFS section (%zu B).", total_size);
        return false;
    }

    for (size_t b = 0; b < blocks; b++) {
        size_t start = b * NSP_PFS_BLOCK;
        size_t end = start + NSP_PFS_BLOCK;
        if (end > pfs_len) {
            end = pfs_len;
        }
        sha256_oneshot(pfs_bytes + start, end - start, payload + 32u * b);
    }
    memcpy(payload + body_at, pfs_bytes, pfs_len);

    memset(out_fs_hdr, 0, 0x200u);
    out_fs_hdr[0] = 2u;
    out_fs_hdr[2] = 1u; /* PFS0 */
    out_fs_hdr[3] = 2u; /* SHA-256 block table */
    out_fs_hdr[4] = 1u; /* plain */
    sha256_oneshot(payload, table_size, out_fs_hdr + 0x08u);
    wr32_le(out_fs_hdr + 0x28u, NSP_PFS_BLOCK);
    wr32_le(out_fs_hdr + 0x2Cu, 2u);
    wr64_le(out_fs_hdr + 0x30u, 0ULL);
    wr64_le(out_fs_hdr + 0x38u, (uint64_t)table_size);
    wr64_le(out_fs_hdr + 0x40u, (uint64_t)body_at);
    wr64_le(out_fs_hdr + 0x48u, (uint64_t)pfs_len);

    *out_payload = payload;
    *out_payload_len = total_size;
    return true;
}

bool nsp_make_ivfc_section(
    const uint8_t *romfs_bytes,
    size_t romfs_len,
    uint8_t out_fs_hdr[0x200],
    uint8_t **out_payload,
    size_t *out_payload_len,
    char *err,
    size_t err_cap
) {
    if (!romfs_bytes || !out_fs_hdr || !out_payload || !out_payload_len) {
        set_err(err, err_cap, "Invalid IVFC section arguments.");
        return false;
    }

    size_t lsize[NSP_IVFC_LEVELS];
    size_t loff[NSP_IVFC_LEVELS];
    lsize[NSP_IVFC_LEVELS - 1u] = romfs_len;
    for (int i = (int)NSP_IVFC_LEVELS - 2; i >= 0; i--) {
        lsize[i] = 32u * ((lsize[i + 1] + NSP_IVFC_BLOCK - 1u) / NSP_IVFC_BLOCK);
    }

    size_t at = 0u;
    for (size_t i = 0; i < NSP_IVFC_LEVELS; i++) {
        loff[i] = at;
        at = align_up_sz(at + lsize[i], NSP_IVFC_BLOCK);
    }

    uint8_t *data = (uint8_t *)calloc(1u, at);
    if (!data) {
        set_err(err, err_cap, "Out of memory allocating IVFC section (%zu B).", at);
        return false;
    }
    memcpy(data + loff[NSP_IVFC_LEVELS - 1u], romfs_bytes, romfs_len);

    for (int i = (int)NSP_IVFC_LEVELS - 1; i > 0; i--) {
        for (size_t o = 0; o < lsize[i]; o += NSP_IVFC_BLOCK) {
            uint8_t digest[32];
            sha256_oneshot(data + loff[i] + o, NSP_IVFC_BLOCK, digest);
            size_t dest = loff[i - 1] + (o / NSP_IVFC_BLOCK) * 32u;
            memcpy(data + dest, digest, 32u);
        }
    }

    memset(out_fs_hdr, 0, 0x200u);
    out_fs_hdr[0] = 2u;
    out_fs_hdr[2] = 0u; /* RomFS */
    out_fs_hdr[3] = 3u; /* IVFC hash tree */
    out_fs_hdr[4] = 1u; /* plain */
    memcpy(out_fs_hdr + 0x08u, "IVFC", 4u);
    wr32_le(out_fs_hdr + 0x0Cu, 0x20000u);
    wr32_le(out_fs_hdr + 0x10u, 0x20u);
    wr32_le(out_fs_hdr + 0x14u, NSP_IVFC_LEVELS + 1u);
    for (size_t i = 0; i < NSP_IVFC_LEVELS; i++) {
        size_t off = 0x18u + 0x18u * i;
        wr64_le(out_fs_hdr + off + 0x00u, (uint64_t)loff[i]);
        wr64_le(out_fs_hdr + off + 0x08u, (uint64_t)lsize[i]);
        wr32_le(out_fs_hdr + off + 0x10u, 14u);
    }
    sha256_oneshot(data, NSP_IVFC_BLOCK, out_fs_hdr + 0xC8u);

    *out_payload = data;
    *out_payload_len = at;
    return true;
}

typedef struct {
    const uint8_t *fs_hdr;
    const uint8_t *payload;
    size_t payload_len;
} NcaSectionInput;

static bool build_nca_internal(
    uint8_t nca_type,
    uint64_t title_id,
    const NcaSectionInput *sections,
    size_t sec_count,
    char out_filename[48],
    uint8_t out_digest[32],
    uint8_t **out_nca,
    size_t *out_len,
    char *err,
    size_t err_cap
) {
    if (sec_count == 0u || sec_count > 4u) {
        set_err(err, err_cap, "Invalid NCA section count (%zu).", sec_count);
        return false;
    }

    size_t total = 0xC00u;
    for (size_t i = 0; i < sec_count; i++) {
        if ((sections[i].payload_len % 0x200u) != 0u) {
            set_err(err, err_cap, "NCA section payload must be 0x200-aligned.");
            return false;
        }
        total += sections[i].payload_len;
    }

    uint8_t *nca = (uint8_t *)calloc(1u, total);
    if (!nca) {
        set_err(err, err_cap, "Out of memory allocating NCA (%zu B).", total);
        return false;
    }

    size_t at = 0xC00u;
    for (size_t i = 0; i < sec_count; i++) {
        uint32_t start_blk = (uint32_t)(at / 0x200u);
        memcpy(nca + at, sections[i].payload, sections[i].payload_len);
        at += sections[i].payload_len;
        uint32_t end_blk = (uint32_t)(at / 0x200u);

        wr32_le(nca + 0x240u + 16u * i + 0u, start_blk);
        wr32_le(nca + 0x240u + 16u * i + 4u, end_blk);
        memcpy(nca + 0x400u + 0x200u * i, sections[i].fs_hdr, 0x200u);
        sha256_oneshot(sections[i].fs_hdr, 0x200u, nca + 0x280u + 0x20u * i);
    }

    memcpy(nca + 0x200u, "NCA3", 4u);
    nca[0x205u] = nca_type;
    nca[0x206u] = 1u; /* key_generation_old = 1 */
    wr64_le(nca + 0x208u, (uint64_t)total);
    wr64_le(nca + 0x210u, title_id);
    wr32_le(nca + 0x21Cu, NSP_SDK_VERSION);

    sha256_oneshot(nca, total, out_digest);
    char hex_prefix[33];
    format_hex16_lower(out_digest, hex_prefix);
    snprintf(out_filename, 48u, "%s%s", hex_prefix, (nca_type == 1u) ? ".cnmt.nca" : ".nca");

    *out_nca = nca;
    *out_len = total;
    return true;
}

/* -------------------------------------------------------------------------- */
/* Independent in-memory NSP verifier (matching verify_nsp.py)                */
/* -------------------------------------------------------------------------- */

typedef struct {
    char name[64];
    const uint8_t *data;
    size_t size;
} Pfs0ViewEntry;

static bool parse_pfs0_view(
    const uint8_t *buf,
    size_t len,
    Pfs0ViewEntry *out_entries,
    size_t max_entries,
    size_t *out_count,
    char *err,
    size_t err_cap
) {
    if (!buf || len < 16u || memcmp(buf, "PFS0", 4) != 0) {
        set_err(err, err_cap, "Invalid PFS0 magic or truncated header.");
        return false;
    }
    uint32_t count = rd32_le(buf + 4u);
    uint32_t str_size = rd32_le(buf + 8u);
    if (count > max_entries) {
        set_err(err, err_cap, "PFS0 contains unexpected entry count (%u).", count);
        return false;
    }
    size_t str_off = 16u + 24u * (size_t)count;
    if (str_size > len || str_off > len - str_size) {
        set_err(err, err_cap, "Truncated PFS0 header/string table.");
        return false;
    }
    size_t data_base = str_off + str_size;
    const uint8_t *strtab = buf + str_off;

    for (size_t i = 0; i < count; i++) {
        const uint8_t *ent = buf + 16u + 24u * i;
        uint64_t off = rd64_le(ent + 0x00u);
        uint64_t sz = rd64_le(ent + 0x08u);
        uint32_t name_off = rd32_le(ent + 0x10u);
        if (name_off >= str_size) {
            set_err(err, err_cap, "PFS0 entry %zu name_off out of bounds.", i);
            return false;
        }
        size_t nul = name_off;
        while (nul < str_size && strtab[nul] != 0u) {
            nul++;
        }
        if (nul >= str_size) {
            set_err(err, err_cap, "PFS0 entry %zu name not NUL-terminated.", i);
            return false;
        }
        size_t nlen = nul - name_off;
        if (nlen == 0u || nlen >= sizeof(out_entries[i].name)) {
            set_err(err, err_cap, "PFS0 entry %zu filename length invalid.", i);
            return false;
        }
        if (off > len - data_base || sz > (len - data_base) - off) {
            set_err(err, err_cap, "PFS0 entry payload out of bounds.");
            return false;
        }
        memcpy(out_entries[i].name, strtab + name_off, nlen + 1u);
        for (size_t j = 0; j < i; j++) {
            if (strcmp(out_entries[j].name, out_entries[i].name) == 0) {
                set_err(err, err_cap, "Duplicate PFS0 entry '%s'.", out_entries[i].name);
                return false;
            }
        }
        out_entries[i].data = buf + data_base + off;
        out_entries[i].size = (size_t)sz;
    }

    *out_count = count;
    return true;
}

static const Pfs0ViewEntry *find_pfs0_entry(
    const Pfs0ViewEntry *entries,
    size_t count,
    const char *name
) {
    for (size_t i = 0; i < count; i++) {
        if (strcmp(entries[i].name, name) == 0) {
            return &entries[i];
        }
    }
    return NULL;
}

static bool verify_pfs_section_view(
    const uint8_t *fs_hdr,
    const uint8_t *sec_data,
    size_t sec_len,
    const uint8_t **out_pfs,
    size_t *out_pfs_len,
    char *err,
    size_t err_cap
) {
    if (fs_hdr[0] != 2u || fs_hdr[2] != 1u || fs_hdr[3] != 2u || fs_hdr[4] != 1u) {
        set_err(err, err_cap, "Invalid PFS0 FS header metadata bytes.");
        return false;
    }
    uint32_t block_size = rd32_le(fs_hdr + 0x28u);
    uint32_t layers = rd32_le(fs_hdr + 0x2Cu);
    if (layers != 2u || block_size != NSP_PFS_BLOCK) {
        set_err(err, err_cap, "Unexpected PFS hash parameters.");
        return false;
    }
    uint64_t ht_off = rd64_le(fs_hdr + 0x30u);
    uint64_t ht_size = rd64_le(fs_hdr + 0x38u);
    uint64_t pfs_off = rd64_le(fs_hdr + 0x40u);
    uint64_t pfs_size = rd64_le(fs_hdr + 0x48u);
    if (ht_off > sec_len || ht_size > sec_len - ht_off ||
        ht_off + ht_size > pfs_off ||
        pfs_off > sec_len || pfs_size > sec_len - pfs_off) {
        set_err(err, err_cap, "PFS section offsets out of bounds.");
        return false;
    }

    size_t blocks = ((size_t)pfs_size + block_size - 1u) / block_size;
    if (ht_size != (uint64_t)(32u * blocks)) {
        set_err(err, err_cap, "PFS hash table size mismatch.");
        return false;
    }
    uint8_t digest[32];
    sha256_oneshot(sec_data + ht_off, (size_t)ht_size, digest);
    if (memcmp(digest, fs_hdr + 0x08u, 32u) != 0) {
        set_err(err, err_cap, "PFS section master hash mismatch.");
        return false;
    }

    const uint8_t *pfs = sec_data + pfs_off;
    for (size_t b = 0; b < blocks; b++) {
        size_t chunk_start = b * block_size;
        size_t chunk_len = ((size_t)pfs_size - chunk_start < block_size)
                               ? ((size_t)pfs_size - chunk_start)
                               : block_size;
        sha256_oneshot(pfs + chunk_start, chunk_len, digest);
        if (memcmp(digest, sec_data + ht_off + 32u * b, 32u) != 0) {
            set_err(err, err_cap, "PFS0 block %zu SHA-256 mismatch.", b);
            return false;
        }
    }

    *out_pfs = pfs;
    *out_pfs_len = (size_t)pfs_size;
    return true;
}

static bool verify_ivfc_section_view(
    const uint8_t *fs_hdr,
    const uint8_t *sec_data,
    size_t sec_len,
    const uint8_t **out_romfs,
    size_t *out_romfs_len,
    char *err,
    size_t err_cap
) {
    if (fs_hdr[0] != 2u || fs_hdr[2] != 0u || fs_hdr[3] != 3u || fs_hdr[4] != 1u ||
        memcmp(fs_hdr + 0x08u, "IVFC", 4) != 0) {
        set_err(err, err_cap, "Invalid IVFC FS header.");
        return false;
    }
    if (rd32_le(fs_hdr + 0x0Cu) != 0x20000u ||
        rd32_le(fs_hdr + 0x10u) != 0x20u ||
        rd32_le(fs_hdr + 0x14u) != NSP_IVFC_LEVELS + 1u) {
        set_err(err, err_cap, "Invalid IVFC version/level count.");
        return false;
    }

    uint64_t loff[NSP_IVFC_LEVELS];
    uint64_t lsize[NSP_IVFC_LEVELS];
    for (size_t i = 0; i < NSP_IVFC_LEVELS; i++) {
        size_t off = 0x18u + 0x18u * i;
        loff[i] = rd64_le(fs_hdr + off + 0x00u);
        lsize[i] = rd64_le(fs_hdr + off + 0x08u);
        uint32_t log2_bs = rd32_le(fs_hdr + off + 0x10u);
        if (log2_bs != 14u || loff[i] > sec_len || lsize[i] > sec_len - loff[i]) {
            set_err(err, err_cap, "IVFC level %zu invalid or out of bounds.", i);
            return false;
        }
    }
    if (loff[0] != 0ULL || sec_len < NSP_IVFC_BLOCK) {
        set_err(err, err_cap, "Invalid IVFC level 0 layout.");
        return false;
    }
    uint8_t digest[32];
    sha256_oneshot(sec_data, NSP_IVFC_BLOCK, digest);
    if (memcmp(digest, fs_hdr + 0xC8u, 32u) != 0) {
        set_err(err, err_cap, "IVFC master hash mismatch.");
        return false;
    }

    for (int i = (int)NSP_IVFC_LEVELS - 1; i > 0; i--) {
        size_t num_blocks = ((size_t)lsize[i] + NSP_IVFC_BLOCK - 1u) / NSP_IVFC_BLOCK;
        if (lsize[i - 1] != (uint64_t)(num_blocks * 32u)) {
            set_err(err, err_cap, "IVFC level %d size mismatch.", i - 1);
            return false;
        }
        if (num_blocks * NSP_IVFC_BLOCK > sec_len - loff[i]) {
            set_err(err, err_cap, "IVFC level %d block padding out of bounds.", i);
            return false;
        }
        for (size_t b = 0; b < num_blocks; b++) {
            sha256_oneshot(
                sec_data + loff[i] + b * NSP_IVFC_BLOCK,
                NSP_IVFC_BLOCK,
                digest
            );
            if (memcmp(digest, sec_data + loff[i - 1] + b * 32u, 32u) != 0) {
                set_err(err, err_cap, "IVFC level %d block %zu SHA-256 mismatch.", i, b);
                return false;
            }
        }
    }

    *out_romfs = sec_data + loff[NSP_IVFC_LEVELS - 1u];
    *out_romfs_len = (size_t)lsize[NSP_IVFC_LEVELS - 1u];
    return true;
}

static bool lookup_romfs_view(
    const uint8_t *romfs,
    size_t len,
    Pfs0ViewEntry *out_files,
    size_t max_files,
    size_t *out_count,
    char *err,
    size_t err_cap
) {
    if (!romfs || len < 0x50u) {
        set_err(err, err_cap, "Truncated RomFS header.");
        return false;
    }
    uint64_t hdr_len = rd64_le(romfs + 0x00u);
    uint64_t dh_at = rd64_le(romfs + 0x08u);
    uint64_t dh_len = rd64_le(romfs + 0x10u);
    uint64_t dm_at = rd64_le(romfs + 0x18u);
    uint64_t dm_len = rd64_le(romfs + 0x20u);
    uint64_t fh_at = rd64_le(romfs + 0x28u);
    uint64_t fh_len = rd64_le(romfs + 0x30u);
    uint64_t fm_at = rd64_le(romfs + 0x38u);
    uint64_t fm_len = rd64_le(romfs + 0x40u);
    uint64_t data_at = rd64_le(romfs + 0x48u);

    if (hdr_len != 0x50ULL ||
        dh_at > len || dh_len > len - dh_at ||
        dm_at > len || dm_len > len - dm_at || dm_len < 0x18ULL ||
        fh_at > len || fh_len > len - fh_at ||
        fm_at > len || fm_len > len - fm_at ||
        data_at > len ||
        dh_len < 4ULL || (dh_len % 4ULL) != 0ULL ||
        fh_len < 4ULL || (fh_len % 4ULL) != 0ULL) {
        set_err(err, err_cap, "RomFS header tables invalid or out of bounds.");
        return false;
    }

    uint32_t hd = (uint32_t)(dh_len / 4ULL);
    uint32_t root_b = rd32_le(romfs + dh_at + 4u * (romfs_name_hash(0u, (const uint8_t *)"", 0u) % hd));
    if (root_b != 0u) {
        set_err(err, err_cap, "RomFS root directory missing from dir hash bucket.");
        return false;
    }
    if (rd32_le(romfs + dm_at + 0x00u) != 0u || rd32_le(romfs + dm_at + 0x14u) != 0u) {
        set_err(err, err_cap, "Invalid RomFS root directory metadata.");
        return false;
    }

    uint32_t hf = (uint32_t)(fh_len / 4ULL);
    uint32_t cur = rd32_le(romfs + dm_at + 0x0Cu);
    size_t count = 0u;
    size_t iter_guard = 0u;

    while (cur != NSP_ROMFS_NONE) {
        if (count >= max_files || iter_guard++ > max_files) {
            set_err(err, err_cap, "RomFS file list exceeded verification limit.");
            return false;
        }
        if ((uint64_t)cur + 0x20ULL > fm_len) {
            set_err(err, err_cap, "RomFS file metadata offset out of bounds.");
            return false;
        }
        const uint8_t *rec = romfs + fm_at + cur;
        uint32_t f_parent = rd32_le(rec + 0x00u);
        uint32_t next_sib = rd32_le(rec + 0x04u);
        uint64_t f_off = rd64_le(rec + 0x08u);
        uint64_t f_sz = rd64_le(rec + 0x10u);
        uint32_t nlen = rd32_le(rec + 0x1Cu);
        if (f_parent != 0u || nlen == 0u || nlen >= sizeof(out_files[count].name) ||
            (uint64_t)cur + 0x20ULL + nlen > fm_len ||
            f_off > len - data_at || f_sz > (len - data_at) - f_off) {
            set_err(err, err_cap, "RomFS file entry invalid or out of bounds.");
            return false;
        }
        const uint8_t *name_b = rec + 0x20u;
        uint32_t bucket = romfs_name_hash(0u, name_b, nlen) % hf;
        uint32_t probe = rd32_le(romfs + fh_at + 4u * bucket);
        bool reached = false;
        size_t hguard = 0u;
        while (probe != NSP_ROMFS_NONE && hguard++ <= max_files) {
            if (probe == cur) {
                reached = true;
                break;
            }
            if ((uint64_t)probe + 0x20ULL > fm_len) {
                break;
            }
            probe = rd32_le(romfs + fm_at + probe + 24u);
        }
        if (!reached) {
            set_err(err, err_cap, "RomFS file unreachable from hash bucket.");
            return false;
        }

        memcpy(out_files[count].name, name_b, nlen);
        out_files[count].name[nlen] = '\0';
        out_files[count].data = romfs + data_at + f_off;
        out_files[count].size = (size_t)f_sz;
        count++;
        cur = next_sib;
    }

    *out_count = count;
    return true;
}

static bool verify_nso_buffer(const uint8_t *nso, size_t len, char *err, size_t err_cap) {
    if (!nso || len < 0x100u || memcmp(nso, "NSO0", 4) != 0) {
        set_err(err, err_cap, "ExeFS 'main' is not a valid NSO0 binary.");
        return false;
    }
    uint32_t flags = rd32_le(nso + 0x0Cu);
    static const uint32_t hdr_offs[3] = {0x10u, 0x20u, 0x30u};
    static const uint32_t fsize_offs[3] = {0x60u, 0x64u, 0x68u};
    static const uint32_t hash_offs[3] = {0xA0u, 0xC0u, 0xE0u};
    static const uint32_t comp_bits[3] = {1u, 2u, 4u};
    static const uint32_t hash_bits[3] = {8u, 16u, 32u};
    static const char *names[3] = {".text", ".rodata", ".data"};

    for (int i = 0; i < 3; i++) {
        uint32_t foff = rd32_le(nso + hdr_offs[i]);
        uint32_t size = rd32_le(nso + hdr_offs[i] + 8u);
        uint32_t fsize = rd32_le(nso + fsize_offs[i]);
        if (size == 0u && fsize == 0u) {
            continue;
        }
        if (foff < 0x100u || foff > len || fsize > len - foff || size > MAX_NSO_DECOMP_BYTES) {
            set_err(err, err_cap, "NSO0 %s segment out of bounds.", names[i]);
            return false;
        }
        if (flags & hash_bits[i]) {
            uint8_t digest[32];
            if (flags & comp_bits[i]) {
                uint8_t *tmp = (uint8_t *)malloc(size > 0u ? size : 1u);
                if (!tmp) {
                    set_err(err, err_cap, "Out of memory verifying NSO0 %s.", names[i]);
                    return false;
                }
                if (!lz4_decompress_block(nso + foff, fsize, tmp, size, err, err_cap)) {
                    free(tmp);
                    return false;
                }
                sha256_oneshot(tmp, size, digest);
                free(tmp);
            } else {
                if (fsize < size) {
                    set_err(err, err_cap, "NSO0 %s uncompressed segment too short.", names[i]);
                    return false;
                }
                sha256_oneshot(nso + foff, size, digest);
            }
            if (memcmp(digest, nso + hash_offs[i], 32u) != 0) {
                set_err(err, err_cap, "NSO0 %s SHA-256 mismatch.", names[i]);
                return false;
            }
        }
    }
    return true;
}

typedef struct {
    uint8_t type;
    uint64_t program_id;
    uint8_t sha256[32];
    size_t size;
    const uint8_t *sec_hdr[4];
    const uint8_t *sec_data[4];
    size_t sec_len[4];
    size_t sec_count;
} NcaViewInfo;

static bool verify_nca_entry(
    const char *name,
    const uint8_t *data,
    size_t len,
    NcaViewInfo *out,
    char *err,
    size_t err_cap
) {
    if (len < 0xC00u || memcmp(data + 0x200u, "NCA3", 4) != 0) {
        set_err(err, err_cap, "%s: invalid plain NCA3 header.", name);
        return false;
    }
    sha256_oneshot(data, len, out->sha256);
    char hex_prefix[33];
    format_hex16_lower(out->sha256, hex_prefix);
    if (strncmp(name, hex_prefix, 32u) != 0) {
        set_err(err, err_cap, "%s: filename does not match NCA SHA-256.", name);
        return false;
    }

    out->type = data[0x205u];
    uint64_t nca_size = rd64_le(data + 0x208u);
    out->program_id = rd64_le(data + 0x210u);
    if (nca_size != (uint64_t)len) {
        set_err(err, err_cap, "%s: header size mismatch.", name);
        return false;
    }
    if ((out->program_id >> 56) != 0x04ULL ||
        (out->program_id & 0xFFFULL) != 0ULL ||
        out->program_id < NSP_SW2_PID_MIN) {
        set_err(err, err_cap, "%s: invalid Switch 2 ID.", name);
        return false;
    }
    for (size_t i = 0; i < 16u; i++) {
        if (data[0x230u + i] != 0u) {
            set_err(err, err_cap, "%s: rights_id must be zero.", name);
            return false;
        }
    }

    out->size = len;
    out->sec_count = 0u;
    for (size_t i = 0; i < 4u; i++) {
        uint32_t s_blk = rd32_le(data + 0x240u + 16u * i);
        uint32_t e_blk = rd32_le(data + 0x240u + 16u * i + 4u);
        if (s_blk == 0u) {
            continue;
        }
        uint64_t start = (uint64_t)s_blk * 0x200ULL;
        uint64_t end = (uint64_t)e_blk * 0x200ULL;
        if (start < 0xC00ULL || start >= end || end > (uint64_t)len) {
            set_err(err, err_cap, "%s: section %zu range invalid.", name, i);
            return false;
        }
        const uint8_t *fs_hdr = data + 0x400u + 0x200u * i;
        uint8_t fs_sha[32];
        sha256_oneshot(fs_hdr, 0x200u, fs_sha);
        if (memcmp(fs_sha, data + 0x280u + 0x20u * i, 32u) != 0 || fs_hdr[4] != 1u) {
            set_err(err, err_cap, "%s: section %zu FS header invalid.", name, i);
            return false;
        }
        size_t idx = out->sec_count++;
        out->sec_hdr[idx] = fs_hdr;
        out->sec_data[idx] = data + start;
        out->sec_len[idx] = (size_t)(end - start);
    }
    return true;
}

bool nsp_verify_buffer(
    const uint8_t *nsp_bytes,
    size_t nsp_len,
    char *err,
    size_t err_cap
) {
    Pfs0ViewEntry outer[8];
    size_t outer_n = 0u;
    if (!parse_pfs0_view(nsp_bytes, nsp_len, outer, 8u, &outer_n, err, err_cap)) {
        return false;
    }
    if (outer_n != 3u) {
        set_err(err, err_cap, "Expected 3 NCA entries in NSP, got %zu.", outer_n);
        return false;
    }

    NcaViewInfo ncas[3];
    bool seen[3] = {false, false, false};
    NcaViewInfo *by_type[3] = {NULL, NULL, NULL};

    for (size_t i = 0; i < 3u; i++) {
        if (!verify_nca_entry(outer[i].name, outer[i].data, outer[i].size, &ncas[i], err, err_cap)) {
            return false;
        }
        uint8_t t = ncas[i].type;
        if (t > 2u) {
            set_err(err, err_cap, "Unexpected NCA content type %u.", t);
            return false;
        }
        size_t nlen = strlen(outer[i].name);
        bool is_cnmt = nlen > 9u && strcmp(outer[i].name + nlen - 9u, ".cnmt.nca") == 0;
        bool is_nca = nlen > 4u && strcmp(outer[i].name + nlen - 4u, ".nca") == 0;
        if (t == 1u && !is_cnmt) {
            set_err(err, err_cap, "Meta NCA must end with .cnmt.nca.");
            return false;
        }
        if (t != 1u && (!is_nca || is_cnmt)) {
            set_err(err, err_cap, "Program/Control NCA filename must end with .nca.");
            return false;
        }
        if (seen[t]) {
            set_err(err, err_cap, "Duplicate NCA type %u.", t);
            return false;
        }
        seen[t] = true;
        by_type[t] = &ncas[i];
    }

    if (!seen[0] || !seen[1] || !seen[2]) {
        set_err(err, err_cap, "Missing required Program/Control/Meta NCA.");
        return false;
    }
    uint64_t tid = by_type[0]->program_id;
    if (by_type[1]->program_id != tid || by_type[2]->program_id != tid) {
        set_err(err, err_cap, "Program IDs differ across NCAs.");
        return false;
    }

    /* Program NCA (0) */
    NcaViewInfo *prog = by_type[0];
    if (prog->sec_count != 2u) {
        set_err(err, err_cap, "Program NCA must have 2 sections.");
        return false;
    }
    const uint8_t *exefs_raw = NULL;
    size_t exefs_len = 0u;
    if (!verify_pfs_section_view(
            prog->sec_hdr[0], prog->sec_data[0], prog->sec_len[0],
            &exefs_raw, &exefs_len, err, err_cap)) {
        return false;
    }
    Pfs0ViewEntry exefs_files[8];
    size_t exefs_n = 0u;
    if (!parse_pfs0_view(exefs_raw, exefs_len, exefs_files, 8u, &exefs_n, err, err_cap)) {
        return false;
    }
    const Pfs0ViewEntry *e_main = find_pfs0_entry(exefs_files, exefs_n, "main");
    const Pfs0ViewEntry *e_npdm = find_pfs0_entry(exefs_files, exefs_n, "main.npdm");
    if (!e_main || !e_npdm) {
        set_err(err, err_cap, "ExeFS missing main or main.npdm.");
        return false;
    }
    if (!verify_nso_buffer(e_main->data, e_main->size, err, err_cap)) {
        return false;
    }
    NspNpdmInfo npdm_info;
    if (!nsp_inspect_npdm(e_npdm->data, e_npdm->size, &npdm_info, err, err_cap)) {
        return false;
    }
    if (npdm_info.host_pid != tid || tid < npdm_info.pid_min || tid > npdm_info.pid_max) {
        set_err(err, err_cap, "Patched main.npdm program_id verification failed.");
        return false;
    }

    const uint8_t *prog_romfs = NULL;
    size_t prog_romfs_len = 0u;
    if (!verify_ivfc_section_view(
            prog->sec_hdr[1], prog->sec_data[1], prog->sec_len[1],
            &prog_romfs, &prog_romfs_len, err, err_cap)) {
        return false;
    }
    Pfs0ViewEntry prog_files[8];
    size_t prog_fn = 0u;
    if (!lookup_romfs_view(prog_romfs, prog_romfs_len, prog_files, 8u, &prog_fn, err, err_cap) ||
        prog_fn == 0u) {
        if (prog_fn == 0u) {
            set_err(err, err_cap, "Program RomFS should contain at least one file.");
        }
        return false;
    }

    /* Control NCA (2) */
    NcaViewInfo *ctrl = by_type[2];
    if (ctrl->sec_count != 1u) {
        set_err(err, err_cap, "Control NCA must have 1 IVFC section.");
        return false;
    }
    const uint8_t *ctrl_romfs = NULL;
    size_t ctrl_romfs_len = 0u;
    if (!verify_ivfc_section_view(
            ctrl->sec_hdr[0], ctrl->sec_data[0], ctrl->sec_len[0],
            &ctrl_romfs, &ctrl_romfs_len, err, err_cap)) {
        return false;
    }
    Pfs0ViewEntry ctrl_files[8];
    size_t ctrl_fn = 0u;
    if (!lookup_romfs_view(ctrl_romfs, ctrl_romfs_len, ctrl_files, 8u, &ctrl_fn, err, err_cap)) {
        return false;
    }
    const Pfs0ViewEntry *e_nacp = find_pfs0_entry(ctrl_files, ctrl_fn, "control.nacp");
    const Pfs0ViewEntry *e_icon = find_pfs0_entry(ctrl_files, ctrl_fn, "icon_AmericanEnglish.dat");
    if (!e_nacp || !e_icon) {
        set_err(err, err_cap, "Control RomFS missing control.nacp or icon.");
        return false;
    }
    if (e_nacp->size != 0x4000u ||
        e_nacp->data[0] == 0u ||
        e_nacp->data[0x200u] == 0u ||
        e_nacp->data[0x3035u] != 2u ||
        rd64_le(e_nacp->data + 0x3078u) != tid) {
        set_err(err, err_cap, "Verified control.nacp metadata invalid.");
        return false;
    }
    if (rd64_le(e_nacp->data + 0x3080u) == 0ULL &&
        rd64_le(e_nacp->data + 0x3088u) == 0ULL &&
        rd64_le(e_nacp->data + 0x3170u) == 0ULL) {
        set_err(err, err_cap, "Verified control.nacp has zero save/cache sizes.");
        return false;
    }
    int iw = 0, ih = 0;
    if (!nsp_validate_baseline_jpeg(e_icon->data, e_icon->size, &iw, &ih, err, err_cap) ||
        iw != 256 || ih != 256) {
        if (iw != 256 || ih != 256) {
            set_err(err, err_cap, "Verified icon JPEG dimensions must be 256x256.");
        }
        return false;
    }

    /* Meta NCA (1) */
    NcaViewInfo *meta = by_type[1];
    if (meta->sec_count != 1u) {
        set_err(err, err_cap, "Meta NCA must have 1 PFS0 section.");
        return false;
    }
    const uint8_t *meta_pfs_raw = NULL;
    size_t meta_pfs_len = 0u;
    if (!verify_pfs_section_view(
            meta->sec_hdr[0], meta->sec_data[0], meta->sec_len[0],
            &meta_pfs_raw, &meta_pfs_len, err, err_cap)) {
        return false;
    }
    Pfs0ViewEntry meta_files[4];
    size_t meta_n = 0u;
    if (!parse_pfs0_view(meta_pfs_raw, meta_pfs_len, meta_files, 4u, &meta_n, err, err_cap)) {
        return false;
    }
    char cnmt_name[48];
    snprintf(cnmt_name, sizeof(cnmt_name), "Application_%016llx.cnmt", (unsigned long long)tid);
    const Pfs0ViewEntry *e_cnmt = find_pfs0_entry(meta_files, meta_n, cnmt_name);
    if (!e_cnmt || e_cnmt->size < 0xA0u) {
        set_err(err, err_cap, "Meta PFS0 missing or truncated CNMT.");
        return false;
    }
    const uint8_t *cnmt = e_cnmt->data;
    if (rd64_le(cnmt + 0x00u) != tid || cnmt[0x0Cu] != 0x80u ||
        rd16_le(cnmt + 0x0Eu) != 0x10u || rd16_le(cnmt + 0x10u) != 2u) {
        set_err(err, err_cap, "CNMT header fields invalid.");
        return false;
    }
    bool saw_prog = false, saw_ctrl = false;
    for (size_t i = 0; i < 2u; i++) {
        size_t at = 0x30u + 0x38u * i;
        uint8_t r_ctype = cnmt[at + 0x36u];
        uint64_t r_sz = (uint64_t)rd32_le(cnmt + at + 0x30u) |
                        ((uint64_t)cnmt[at + 0x34u] << 32) |
                        ((uint64_t)cnmt[at + 0x35u] << 40);
        const NcaViewInfo *target = (r_ctype == 1u) ? prog : ((r_ctype == 3u) ? ctrl : NULL);
        if (!target ||
            memcmp(cnmt + at, target->sha256, 32u) != 0 ||
            memcmp(cnmt + at + 0x20u, target->sha256, 16u) != 0 ||
            r_sz != target->size) {
            set_err(err, err_cap, "CNMT content record mismatch.");
            return false;
        }
        if (r_ctype == 1u) {
            saw_prog = true;
        } else if (r_ctype == 3u) {
            saw_ctrl = true;
        }
    }
    if (!saw_prog || !saw_ctrl) {
        set_err(err, err_cap, "CNMT missing Program or Control record.");
        return false;
    }

    return true;
}

/* -------------------------------------------------------------------------- */
/* End-to-end builder + atomic file write                                     */
/* -------------------------------------------------------------------------- */

static void report_progress(const NspBuildConfig *cfg, int pct, const char *stage) {
    if (cfg && cfg->progress_cb) {
        cfg->progress_cb(cfg->progress_ctx, pct, stage);
    }
}

bool nsp_build_to_file(
    const NspBuildConfig *cfg,
    size_t *out_written_opt,
    char *err,
    size_t err_cap
) {
    if (out_written_opt) {
        *out_written_opt = 0u;
    }
    if (!cfg || !cfg->loader_bytes || cfg->loader_size == 0u ||
        !cfg->npdm_path || !cfg->out_path || !cfg->title_id_hex) {
        set_err(err, err_cap, "Missing required NSP build configuration.");
        return false;
    }

    bool ok = false;
    uint64_t title_id = 0ULL;

    uint8_t *main_bytes = NULL;
    size_t main_len = 0u;
    uint8_t *raw_npdm = NULL;
    size_t raw_npdm_len = 0u;
    uint8_t *patched_npdm = NULL;
    size_t patched_npdm_len = 0u;
    uint8_t *icon_jpeg = NULL;
    size_t icon_jpeg_len = 0u;
    uint8_t *nacp = NULL;
    size_t nacp_len = 0u;

    uint8_t *exefs_pfs = NULL;
    size_t exefs_pfs_len = 0u;
    uint8_t *prog_romfs = NULL;
    size_t prog_romfs_len = 0u;
    uint8_t *prog_pfs_sec = NULL;
    size_t prog_pfs_sec_len = 0u;
    uint8_t *prog_ivfc_sec = NULL;
    size_t prog_ivfc_sec_len = 0u;
    uint8_t *prog_nca = NULL;
    size_t prog_nca_len = 0u;

    uint8_t *ctrl_romfs = NULL;
    size_t ctrl_romfs_len = 0u;
    uint8_t *ctrl_ivfc_sec = NULL;
    size_t ctrl_ivfc_sec_len = 0u;
    uint8_t *ctrl_nca = NULL;
    size_t ctrl_nca_len = 0u;

    uint8_t *cnmt = NULL;
    size_t cnmt_len = 0u;
    uint8_t *meta_pfs = NULL;
    size_t meta_pfs_len = 0u;
    uint8_t *meta_pfs_sec = NULL;
    size_t meta_pfs_sec_len = 0u;
    uint8_t *meta_nca = NULL;
    size_t meta_nca_len = 0u;

    uint8_t *nsp_bytes = NULL;
    size_t nsp_len = 0u;

    if (!nsp_parse_title_id(cfg->title_id_hex, &title_id, err, err_cap)) {
        goto cleanup;
    }

    report_progress(cfg, 15, "Patching loader & donor main.npdm...");
    if (!nsp_patch_nso_forwarder(
            cfg->loader_bytes,
            cfg->loader_size,
            cfg->nro_path ? cfg->nro_path : "",
            cfg->nro_argv ? cfg->nro_argv : "",
            cfg->return_to_menu,
            &main_bytes,
            &main_len,
            err,
            err_cap)) {
        goto cleanup;
    }

    if (!read_small_file(
            cfg->npdm_path, 0x80u, NSP_MAX_NPDM_SIZE,
            &raw_npdm, &raw_npdm_len, err, err_cap)) {
        goto cleanup;
    }
    if (!nsp_patch_npdm(
            raw_npdm, raw_npdm_len, title_id,
            &patched_npdm, &patched_npdm_len, err, err_cap)) {
        goto cleanup;
    }

    report_progress(cfg, 35, "Preparing 256x256 icon & control.nacp...");
    if (!nsp_prepare_icon_jpeg(
            cfg->icon_bytes, cfg->icon_size,
            &icon_jpeg, &icon_jpeg_len, err, err_cap)) {
        goto cleanup;
    }
    if (!nsp_build_nacp(
            title_id,
            cfg->name ? cfg->name : "Custom App",
            cfg->author ? cfg->author : "Homebrew",
            cfg->version ? cfg->version : "1.0.0",
            cfg->no_user_select,
            &nacp,
            &nacp_len,
            err,
            err_cap)) {
        goto cleanup;
    }

    report_progress(cfg, 55, "Building Program & Control NCAs...");
    const NspMemEntry exefs_entries[2] = {
        {"main", main_bytes, main_len},
        {"main.npdm", patched_npdm, patched_npdm_len}
    };
    if (!nsp_build_pfs0(exefs_entries, 2u, &exefs_pfs, &exefs_pfs_len, err, err_cap)) {
        goto cleanup;
    }

    static const uint8_t marker_txt[] = "Switch 2 custom NSP forwarder\n";
    const NspMemEntry prog_romfs_entries[1] = {
        {"custom_nsp.txt", marker_txt, sizeof(marker_txt) - 1u}
    };
    if (!nsp_build_small_romfs(prog_romfs_entries, 1u, &prog_romfs, &prog_romfs_len, err, err_cap)) {
        goto cleanup;
    }

    uint8_t prog_hdr_exefs[0x200];
    uint8_t prog_hdr_romfs[0x200];
    if (!nsp_make_pfs_section(exefs_pfs, exefs_pfs_len, prog_hdr_exefs, &prog_pfs_sec, &prog_pfs_sec_len, err, err_cap) ||
        !nsp_make_ivfc_section(prog_romfs, prog_romfs_len, prog_hdr_romfs, &prog_ivfc_sec, &prog_ivfc_sec_len, err, err_cap)) {
        goto cleanup;
    }

    const NcaSectionInput prog_secs[2] = {
        {prog_hdr_exefs, prog_pfs_sec, prog_pfs_sec_len},
        {prog_hdr_romfs, prog_ivfc_sec, prog_ivfc_sec_len}
    };
    char prog_name[48];
    uint8_t prog_sha[32];
    if (!build_nca_internal(0u, title_id, prog_secs, 2u, prog_name, prog_sha, &prog_nca, &prog_nca_len, err, err_cap)) {
        goto cleanup;
    }

    const NspMemEntry ctrl_romfs_entries[2] = {
        {"control.nacp", nacp, nacp_len},
        {"icon_AmericanEnglish.dat", icon_jpeg, icon_jpeg_len}
    };
    if (!nsp_build_small_romfs(ctrl_romfs_entries, 2u, &ctrl_romfs, &ctrl_romfs_len, err, err_cap)) {
        goto cleanup;
    }
    uint8_t ctrl_hdr[0x200];
    if (!nsp_make_ivfc_section(ctrl_romfs, ctrl_romfs_len, ctrl_hdr, &ctrl_ivfc_sec, &ctrl_ivfc_sec_len, err, err_cap)) {
        goto cleanup;
    }
    const NcaSectionInput ctrl_secs[1] = {
        {ctrl_hdr, ctrl_ivfc_sec, ctrl_ivfc_sec_len}
    };
    char ctrl_name[48];
    uint8_t ctrl_sha[32];
    if (!build_nca_internal(2u, title_id, ctrl_secs, 1u, ctrl_name, ctrl_sha, &ctrl_nca, &ctrl_nca_len, err, err_cap)) {
        goto cleanup;
    }

    report_progress(cfg, 75, "Building Meta NCA & outer NSP...");
    if (!nsp_build_cnmt(title_id, prog_sha, (uint64_t)prog_nca_len, ctrl_sha, (uint64_t)ctrl_nca_len, &cnmt, &cnmt_len, err, err_cap)) {
        goto cleanup;
    }
    char cnmt_name[48];
    snprintf(cnmt_name, sizeof(cnmt_name), "Application_%016llx.cnmt", (unsigned long long)title_id);
    const NspMemEntry meta_entries[1] = {
        {cnmt_name, cnmt, cnmt_len}
    };
    if (!nsp_build_pfs0(meta_entries, 1u, &meta_pfs, &meta_pfs_len, err, err_cap)) {
        goto cleanup;
    }
    uint8_t meta_hdr[0x200];
    if (!nsp_make_pfs_section(meta_pfs, meta_pfs_len, meta_hdr, &meta_pfs_sec, &meta_pfs_sec_len, err, err_cap)) {
        goto cleanup;
    }
    const NcaSectionInput meta_secs[1] = {
        {meta_hdr, meta_pfs_sec, meta_pfs_sec_len}
    };
    char meta_name[48];
    uint8_t meta_sha[32];
    if (!build_nca_internal(1u, title_id, meta_secs, 1u, meta_name, meta_sha, &meta_nca, &meta_nca_len, err, err_cap)) {
        goto cleanup;
    }

    const NspMemEntry outer_entries[3] = {
        {prog_name, prog_nca, prog_nca_len},
        {ctrl_name, ctrl_nca, ctrl_nca_len},
        {meta_name, meta_nca, meta_nca_len}
    };
    if (!nsp_build_pfs0(outer_entries, 3u, &nsp_bytes, &nsp_len, err, err_cap)) {
        goto cleanup;
    }

    if (cfg->verify) {
        report_progress(cfg, 90, "Verifying SHA-256, IVFC & NSO0...");
        if (!nsp_verify_buffer(nsp_bytes, nsp_len, err, err_cap)) {
            goto cleanup;
        }
    }

    report_progress(cfg, 98, "Writing NSP to SD card...");
    size_t out_len = strlen(cfg->out_path);
    char *tmp_path = (char *)malloc(out_len + 8u);
    if (!tmp_path) {
        set_err(err, err_cap, "Out of memory creating temp path.");
        goto cleanup;
    }
    snprintf(tmp_path, out_len + 8u, "%s.tmp", cfg->out_path);

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) {
        set_err(err, err_cap, "Cannot create '%s': %s", tmp_path, strerror(errno));
        free(tmp_path);
        goto cleanup;
    }
    size_t nw = fwrite(nsp_bytes, 1u, nsp_len, fp);
    int ferr = ferror(fp);
    int fflush_rc = fflush(fp);
    int fclose_rc = fclose(fp);
    if (nw != nsp_len || ferr != 0 || fflush_rc != 0 || fclose_rc != 0) {
        remove(tmp_path);
        free(tmp_path);
        set_err(err, err_cap, "Failed writing '%s' to storage.", cfg->out_path);
        goto cleanup;
    }

    remove(cfg->out_path);
    if (rename(tmp_path, cfg->out_path) != 0) {
        int rerr = errno;
        remove(tmp_path);
        free(tmp_path);
        set_err(err, err_cap, "Failed replacing '%s': %s", cfg->out_path, strerror(rerr));
        goto cleanup;
    }
    free(tmp_path);

    if (out_written_opt) {
        *out_written_opt = nsp_len;
    }
    report_progress(cfg, 100, "Done!");
    ok = true;

cleanup:
    free(nsp_bytes);
    free(meta_nca);
    free(meta_pfs_sec);
    free(meta_pfs);
    free(cnmt);
    free(ctrl_nca);
    free(ctrl_ivfc_sec);
    free(ctrl_romfs);
    free(prog_nca);
    free(prog_ivfc_sec);
    free(prog_pfs_sec);
    free(prog_romfs);
    free(exefs_pfs);
    free(nacp);
    free(icon_jpeg);
    free(patched_npdm);
    free(raw_npdm);
    free(main_bytes);
    return ok;
}
