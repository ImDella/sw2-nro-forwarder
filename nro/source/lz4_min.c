/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#include "lz4_min.h"

#include <stdio.h>
#include <string.h>

static void set_err(char *err, size_t err_cap, const char *msg) {
    if (err && err_cap > 0) {
        snprintf(err, err_cap, "%s", msg);
    }
}

bool lz4_decompress_block(
    const uint8_t *src,
    size_t src_len,
    uint8_t *dst,
    size_t expected_len,
    char *err,
    size_t err_cap
) {
    if (expected_len == 0) {
        return true;
    }
    if (!src || !dst) {
        set_err(err, err_cap, "Invalid LZ4 buffer pointer.");
        return false;
    }

    size_t i = 0;
    size_t out_pos = 0;

    while (i < src_len) {
        uint8_t token = src[i++];
        size_t lit_len = (size_t)(token >> 4);
        if (lit_len == 15u) {
            while (i < src_len) {
                uint8_t b = src[i++];
                if (lit_len > expected_len) {
                    set_err(err, err_cap, "LZ4 literal length overflow.");
                    return false;
                }
                lit_len += b;
                if (b != 255u) {
                    break;
                }
            }
        }
        if (lit_len > src_len - i) {
            set_err(err, err_cap, "Truncated LZ4 literal stream.");
            return false;
        }
        if (lit_len > expected_len - out_pos) {
            set_err(err, err_cap, "LZ4 literal exceeds expected uncompressed size.");
            return false;
        }
        if (lit_len > 0) {
            memcpy(dst + out_pos, src + i, lit_len);
            i += lit_len;
            out_pos += lit_len;
        }

        if (i >= src_len) {
            break;
        }
        if (src_len - i < 2u) {
            set_err(err, err_cap, "Truncated LZ4 match offset.");
            return false;
        }
        size_t offset = (size_t)src[i] | ((size_t)src[i + 1u] << 8);
        i += 2u;
        if (offset == 0u || offset > out_pos) {
            set_err(err, err_cap, "Invalid LZ4 match offset.");
            return false;
        }

        size_t match_len = (size_t)(token & 0x0Fu) + 4u;
        if ((token & 0x0Fu) == 15u) {
            while (i < src_len) {
                uint8_t b = src[i++];
                if (match_len > expected_len) {
                    set_err(err, err_cap, "LZ4 match length overflow.");
                    return false;
                }
                match_len += b;
                if (b != 255u) {
                    break;
                }
            }
        }
        if (match_len > expected_len - out_pos) {
            set_err(err, err_cap, "LZ4 match exceeds expected uncompressed size.");
            return false;
        }

        for (size_t k = 0; k < match_len; k++) {
            dst[out_pos] = dst[out_pos - offset];
            out_pos++;
        }
    }

    if (out_pos != expected_len) {
        if (err && err_cap > 0) {
            snprintf(
                err,
                err_cap,
                "LZ4 decompressed length mismatch: expected %zu, got %zu.",
                expected_len,
                out_pos
            );
        }
        return false;
    }

    return true;
}
