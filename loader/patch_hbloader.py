#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Patch ouncebrew/ounce-hbloader switch2/clean_main.cpp for SW2FWD01 universal forwarding."""

from __future__ import annotations

import argparse
import sys
from pathlib import Path

CONFIG_STRUCT = """\
#ifndef __cplusplus
#error "Expected C++"
#endif

struct ForwarderConfig {
    char magic[8];
    char target_path[512];
    char target_argv[2048];
    u8 return_to_menu;
    u8 reserved[7];
};

extern "C" {
alignas(16) __attribute__((used)) ForwarderConfig g_forwarder_config = {
    {'S', 'W', '2', 'F', 'W', 'D', '0', '1'},
    "sdmc:/hbmenu.nro",
    "",
    0,
    {0},
};
}
"""

OLD_HEADER_ANCHOR = "#include <kaihen.h>\n\nnamespace {"
NEW_HEADER_ANCHOR = f"#include <kaihen.h>\n\n{CONFIG_STRUCT}\nnamespace {{"

OLD_LOOP_ANCHOR = """\
    HbloaderCycle cycle = {};
    HbloaderCyclePlatform platform = {
        &clean, mapImage, unloadImage, prepareConfig, enterImage,
    };

    for (;;) {
        const bool running_menu = cycle.next_path[0] == '\\0';
        const HbloaderCycleResult ran = hbloaderSwitch2Step(&cycle, &platform, MenuPath);
        if (ran.stage != HBLOADER_CYCLE_OK) {
            rc = ran.result ? ran.result : MAKERESULT(Module_Libnx, LibnxError_BadInput);
            break;
        }
        if (running_menu && cycle.next_path[0] == '\\0') {
            break;
        }
    }"""

NEW_LOOP_ANCHOR = """\
    HbloaderCycle cycle = {};
    HbloaderCyclePlatform platform = {
        &clean, mapImage, unloadImage, prepareConfig, enterImage,
    };

    asm volatile("" : "+m"(g_forwarder_config));
    char cfg_path[HBLOADER_NEXT_PATH_BYTES] = {};
    char cfg_argv[HBLOADER_ARGV_BYTES] = {};
    bool cfg_return_to_menu = true;
    if (std::memcmp(g_forwarder_config.magic, "SW2FWD01", 8) == 0 &&
        g_forwarder_config.target_path[0] != '\\0') {
        std::memcpy(cfg_path, g_forwarder_config.target_path, sizeof(cfg_path) - 1);
        std::memcpy(cfg_argv, g_forwarder_config.target_argv, sizeof(cfg_argv) - 1);
        cfg_return_to_menu = g_forwarder_config.return_to_menu != 0;
    } else {
        std::memcpy(cfg_path, MenuPath, sizeof(MenuPath));
    }

    const bool custom_target = std::strcmp(cfg_path, MenuPath) != 0;
    bool launching_custom = custom_target;
    if (custom_target) {
        char full_argv[HBLOADER_ARGV_BYTES] = {};
        const char* initial_argv = cfg_path;
        if (cfg_argv[0] != '\\0') {
            const size_t plen = std::strlen(cfg_path);
            const size_t alen = std::strlen(cfg_argv);
            if (cfg_argv[0] == '"' || std::strncmp(cfg_argv, cfg_path, plen) == 0) {
                initial_argv = cfg_argv;
            } else if (plen + 3 + alen < sizeof(full_argv)) {
                full_argv[0] = '"';
                std::memcpy(full_argv + 1, cfg_path, plen);
                full_argv[1 + plen] = '"';
                full_argv[2 + plen] = ' ';
                std::memcpy(full_argv + 3 + plen, cfg_argv, alen + 1);
                initial_argv = full_argv;
            } else {
                initial_argv = cfg_argv;
            }
        }
        if (hbloaderSwitch2Select(&cycle, cfg_path, initial_argv) != 0) {
            return MAKERESULT(Module_Libnx, LibnxError_BadInput);
        }
    }

    for (;;) {
        const bool running_menu = cycle.next_path[0] == '\\0';
        const HbloaderCycleResult ran = hbloaderSwitch2Step(&cycle, &platform, MenuPath);
        if (ran.stage != HBLOADER_CYCLE_OK) {
            rc = ran.result ? ran.result : MAKERESULT(Module_Libnx, LibnxError_BadInput);
            break;
        }
        if (launching_custom) {
            launching_custom = false;
            if (!cfg_return_to_menu && cycle.has_mapping && cycle.next_path[0] == '\\0') {
                break;
            }
            continue;
        }
        if (running_menu && cycle.next_path[0] == '\\0') {
            break;
        }
    }"""


def patch_clean_main(source_text: str) -> str:
    """Apply the SW2FWD01 universal forwarder patch to clean_main.cpp source text."""
    normalized = source_text.replace("\r\n", "\n")
    if "SW2FWD01" in normalized:
        return normalized
    if OLD_HEADER_ANCHOR not in normalized:
        raise ValueError("Expected '#include <kaihen.h> / namespace {' anchor not found.")
    if OLD_LOOP_ANCHOR not in normalized:
        raise ValueError("Expected runMenu() cycle loop anchor not found.")

    patched = normalized.replace(OLD_HEADER_ANCHOR, NEW_HEADER_ANCHOR, 1)
    patched = patched.replace(OLD_LOOP_ANCHOR, NEW_LOOP_ANCHOR, 1)
    return patched


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Patch ounce-hbloader switch2/clean_main.cpp for SW2FWD01 forwarding."
    )
    parser.add_argument("path", type=Path, help="Path to switch2/clean_main.cpp")
    args = parser.parse_args(argv)

    original = args.path.read_text(encoding="utf-8")
    updated = patch_clean_main(original)
    args.path.write_text(updated, encoding="utf-8", newline="\n")
    print(f"Patched {args.path} cleanly for SW2FWD01 universal forwarding.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
