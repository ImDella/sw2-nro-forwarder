#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Generate a C array and header from a binary file."""

from __future__ import annotations

import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 5:
        print(
            "Usage: embed_bin.py <input_bin> <out_c> <out_h> <symbol_name>",
            file=sys.stderr,
        )
        return 2

    in_path = Path(sys.argv[1])
    out_c = Path(sys.argv[2])
    out_h = Path(sys.argv[3])
    sym = sys.argv[4]

    if not sym.isidentifier():
        print(f"Invalid C identifier: {sym!r}", file=sys.stderr)
        return 2

    data = in_path.read_bytes()
    out_c.parent.mkdir(parents=True, exist_ok=True)
    out_h.parent.mkdir(parents=True, exist_ok=True)

    guard = f"EMBED_{sym.upper()}_H"
    out_h.write_text(
        f"#ifndef {guard}\n"
        f"#define {guard}\n\n"
        f"#include <stddef.h>\n"
        f"#include <stdint.h>\n\n"
        f"extern const uint8_t {sym}[];\n"
        f"extern const size_t {sym}_size;\n\n"
        f"#endif /* {guard} */\n",
        encoding="utf-8",
    )

    lines = [
        f'#include "{out_h.name}"',
        "",
        f"const size_t {sym}_size = {len(data)}u;",
        "",
        f"const uint8_t {sym}[] = {{",
    ]
    for off in range(0, len(data), 16):
        chunk = data[off : off + 16]
        hex_bytes = ", ".join(f"0x{b:02x}" for b in chunk)
        lines.append(f"    {hex_bytes},")
    if not data:
        lines.append("    0x00")
    lines.append("};")
    lines.append("")

    out_c.write_text("\n".join(lines), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
