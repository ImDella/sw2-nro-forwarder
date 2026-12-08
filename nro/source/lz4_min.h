/* SPDX-License-Identifier: GPL-2.0-only
 * Copyright (c) 2026 ImDella
 */
#ifndef SW2_LZ4_MIN_H
#define SW2_LZ4_MIN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool lz4_decompress_block(
    const uint8_t *src,
    size_t src_len,
    uint8_t *dst,
    size_t expected_len,
    char *err,
    size_t err_cap
);

#endif /* SW2_LZ4_MIN_H */
