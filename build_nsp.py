#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Build an unencrypted Switch 2 (04...) custom .nsp compatible with SeedSwap v1.5.0."""

from __future__ import annotations

import argparse
import hashlib
import io
import math
import os
import secrets
import struct
import sys
from pathlib import Path
from typing import Iterable

try:
    from PIL import Image, ImageDraw
except ImportError as exc:  # pragma: no cover
    raise SystemExit(
        "Pillow is required (pip install Pillow) to convert or generate the 256x256 JPEG icon."
    ) from exc

PFS_BLOCK = 0x10000
IVFC_BLOCK = 0x4000
IVFC_LEVELS = 6
SDK_VERSION = 0x000C1100
MAX_ICON_BYTES = 0x20000
MAX_NPDM_SIZE = 0x4000
ROMFS_NONE = 0xFFFFFFFF

SW2_PID_MIN = 0x0400000000010000
SW2_PID_MAX = 0x04FFFFFFFFFFF000
SW2_PREF_MIN = 0x0400F00000000000
SW2_PREF_MAX = 0x0400FFFFFFFFF000

NCA_PROGRAM = 0
NCA_META = 1
NCA_CONTROL = 2

META_APPLICATION = 0x80
CONTENT_PROGRAM = 1
CONTENT_CONTROL = 3

FWD_MAGIC = b"SW2FWD01"
FWD_PATH_CAP = 512
FWD_ARGV_CAP = 2048
FWD_STRUCT_SIZE = 8 + FWD_PATH_CAP + FWD_ARGV_CAP + 8  # 2576 bytes
STOCK_MENU_PATH = b"sdmc:/hbmenu.nro\x00"


def align_up(value: int, alignment: int) -> int:
    return (value + alignment - 1) & ~(alignment - 1)


def sha256(data: bytes | bytearray | memoryview) -> bytes:
    return hashlib.sha256(data).digest()


def lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
    """Pure-Python raw LZ4 block decompressor for NSO0 compressed segments."""
    if expected_len == 0:
        return b""
    out = bytearray()
    i = 0
    n = len(src)
    while i < n:
        token = src[i]
        i += 1
        lit_len = token >> 4
        if lit_len == 15:
            while i < n:
                b = src[i]
                i += 1
                lit_len += b
                if b != 255:
                    break
        if i + lit_len > n:
            raise ValueError("Truncated LZ4 literal stream.")
        out.extend(src[i : i + lit_len])
        i += lit_len
        if i >= n:
            break
        if i + 2 > n:
            raise ValueError("Truncated LZ4 match offset.")
        offset = src[i] | (src[i + 1] << 8)
        i += 2
        if offset == 0 or offset > len(out):
            raise ValueError(f"Invalid LZ4 match offset {offset}.")
        match_len = (token & 0x0F) + 4
        if (token & 0x0F) == 15:
            while i < n:
                b = src[i]
                i += 1
                match_len += b
                if b != 255:
                    break
        for _ in range(match_len):
            out.append(out[-offset])
    if len(out) != expected_len:
        raise ValueError(
            f"LZ4 decompressed length mismatch: expected {expected_len}, got {len(out)}."
        )
    return bytes(out)


def parse_title_id(text: str) -> int:
    """Parse and validate a 16-hex-digit Switch 2 application Title ID."""
    cleaned = text.strip().lower()
    if cleaned.startswith("0x"):
        cleaned = cleaned[2:]
    if len(cleaned) != 16:
        raise ValueError(f"Title ID must be 16 hex digits (got {text!r}).")
    try:
        tid = int(cleaned, 16)
    except ValueError as exc:
        raise ValueError(f"Invalid hex Title ID {text!r}.") from exc
    if (tid >> 56) != 0x04:
        raise ValueError(
            f"Title ID 0x{tid:016x} must start with 04... for a Switch 2 title."
        )
    if (tid & 0xFFF) != 0:
        raise ValueError(
            f"Title ID 0x{tid:016x} must end with 000 (application base ID)."
        )
    if tid < SW2_PID_MIN:
        raise ValueError(
            f"Title ID 0x{tid:016x} must be >= 0x{SW2_PID_MIN:016x} (application range)."
        )
    return tid


def random_sw2_title_id(
    exclude_pid: int | None = None,
    pid_min: int = SW2_PID_MIN,
    pid_max: int = SW2_PID_MAX,
) -> str:
    """Return a random 16-hex-digit Switch 2 Title ID ending in 000 within [pid_min, pid_max]."""
    sw2_lo = align_up(max(pid_min, SW2_PID_MIN), 0x1000)
    sw2_hi = min(pid_max, SW2_PID_MAX) & ~0xFFF
    if sw2_lo > sw2_hi:
        raise ValueError(
            f"Donor ACID range [0x{pid_min:016x}..0x{pid_max:016x}] contains no Switch 2 IDs."
        )

    pref_lo = max(sw2_lo, SW2_PREF_MIN)
    pref_hi = min(sw2_hi, SW2_PREF_MAX)
    lo, hi = (pref_lo, pref_hi) if pref_lo <= pref_hi else (sw2_lo, sw2_hi)

    count = ((hi - lo) >> 12) + 1
    if count == 1 and lo == exclude_pid:
        lo, hi = sw2_lo, sw2_hi
        count = ((hi - lo) >> 12) + 1
        if count == 1 and lo == exclude_pid:
            raise ValueError("No non-colliding Switch 2 Title ID available in ACID range.")

    for _ in range(32):
        tid = lo + (secrets.randbelow(count) << 12)
        if tid != exclude_pid:
            return f"{tid:016x}"

    for candidate in (lo, min(lo + 0x1000, hi), hi):
        if candidate != exclude_pid:
            return f"{candidate:016x}"
    raise ValueError("Unable to select a unique Switch 2 Title ID.")


def _parse_nso_segments(data: bytes) -> dict:
    """Parse an NSO0 header and decompress rodata/data segments when compressed."""
    if len(data) < 0x100 or data[:4] != b"NSO0":
        raise ValueError(
            "Executable is not a valid NSO0 binary (missing 'NSO0' magic or truncated 0x100 header)."
        )

    flags = struct.unpack_from("<I", data, 0x0C)[0]
    t_foff, t_moff, t_size = struct.unpack_from("<III", data, 0x10)
    r_foff, r_moff, r_size = struct.unpack_from("<III", data, 0x20)
    d_foff, d_moff, d_size = struct.unpack_from("<III", data, 0x30)
    t_fsize, r_fsize, d_fsize = struct.unpack_from("<III", data, 0x60)

    for seg_name, foff, fsize in (
        (".text", t_foff, t_fsize),
        (".rodata", r_foff, r_fsize),
        (".data", d_foff, d_fsize),
    ):
        if fsize > 0 and (foff < 0x100 or foff + fsize > len(data)):
            raise ValueError(f"NSO0 {seg_name} segment bounds exceed file length.")

    t_file = data[t_foff : t_foff + t_fsize]
    r_file = data[r_foff : r_foff + r_fsize]
    d_file = data[d_foff : d_foff + d_fsize]

    if r_size == 0 and r_fsize == 0:
        ro_raw = b""
    elif flags & 0x02:
        ro_raw = lz4_decompress_block(r_file, r_size)
    else:
        if len(r_file) < r_size:
            raise ValueError("Truncated uncompressed NSO0 .rodata segment.")
        ro_raw = r_file[:r_size]

    if d_size == 0 and d_fsize == 0:
        data_raw = b""
    elif flags & 0x04:
        data_raw = lz4_decompress_block(d_file, d_size)
    else:
        if len(d_file) < d_size:
            raise ValueError("Truncated uncompressed NSO0 .data segment.")
        data_raw = d_file[:d_size]

    return {
        "flags": flags,
        "t_foff": t_foff,
        "t_moff": t_moff,
        "t_size": t_size,
        "t_fsize": t_fsize,
        "t_file": t_file,
        "r_foff": r_foff,
        "r_moff": r_moff,
        "r_size": r_size,
        "r_fsize": r_fsize,
        "r_file": r_file,
        "ro_raw": ro_raw,
        "d_foff": d_foff,
        "d_moff": d_moff,
        "d_size": d_size,
        "d_fsize": d_fsize,
        "d_file": d_file,
        "data_raw": data_raw,
    }


def inspect_nso(data: bytes) -> dict:
    """Validate an NSO0 executable and classify forwarder capabilities."""
    seg = _parse_nso_segments(data)
    data_raw = seg["data_raw"]
    ro_raw = seg["ro_raw"]

    fwd_idx = data_raw.find(FWD_MAGIC)
    if fwd_idx != -1 and fwd_idx + FWD_STRUCT_SIZE <= len(data_raw):
        mode = "universal"
    elif STOCK_MENU_PATH in ro_raw:
        mode = "stock_hbloader"
    else:
        mode = "unsupported"

    return {
        "size": len(data),
        "mode": mode,
        "flags": seg["flags"],
        "text_size": seg["t_size"],
        "ro_size": seg["r_size"],
        "data_size": seg["d_size"],
    }


def normalize_sd_nro_path(text: str) -> str:
    """Normalize an SD card .nro path to 'sdmc:/...' format."""
    cleaned = text.strip().replace("\\", "/")
    if not cleaned:
        return ""
    if any(ord(ch) < 0x20 for ch in cleaned):
        raise ValueError("Target .nro path contains invalid control characters.")
    lower = cleaned.lower()
    if lower.startswith("sdmc:"):
        rest = cleaned[5:].lstrip("/")
    elif lower.startswith("sd:"):
        rest = cleaned[3:].lstrip("/")
    else:
        rest = cleaned.lstrip("/")
    norm = f"sdmc:/{rest}"
    if norm == "sdmc:/" or len(norm.encode("utf-8")) >= FWD_PATH_CAP:
        raise ValueError(
            f"Target .nro path must be non-empty and under {FWD_PATH_CAP} UTF-8 bytes."
        )
    return norm


def patch_nso_forwarder(
    nso_bytes: bytes,
    nro_path: str,
    nro_argv: str = "",
    return_to_menu: bool = False,
) -> bytes:
    """Patch a universal or stock ounce-hbloader NSO0 binary for a custom target .nro."""
    info = inspect_nso(nso_bytes)
    mode = info["mode"]
    if mode not in ("universal", "stock_hbloader"):
        raise ValueError(
            "Selected file is not a supported ounce-hbloader forwarder "
            "(missing SW2FWD01 or sdmc:/hbmenu.nro). Use loader_main or SD:/kaihen/bin/game/main."
        )

    norm = normalize_sd_nro_path(nro_path)
    argv_clean = nro_argv.strip()
    if not norm:
        if argv_clean or return_to_menu:
            raise ValueError("Arguments or return-to-menu require a Target .nro path.")
        return nso_bytes

    seg = _parse_nso_segments(nso_bytes)
    header = bytearray(nso_bytes[:0x100])
    flags = seg["flags"]

    if mode == "universal":
        data_raw = bytearray(seg["data_raw"])
        idx = data_raw.find(FWD_MAGIC)
        if idx == -1 or idx + FWD_STRUCT_SIZE > len(data_raw):
            raise ValueError("Universal loader SW2FWD01 block is missing or truncated.")

        norm_b = norm.encode("utf-8")
        argv_b = argv_clean.encode("utf-8")
        if len(norm_b) >= FWD_PATH_CAP:
            raise ValueError(f"Target .nro path exceeds {FWD_PATH_CAP - 1} UTF-8 bytes.")
        if len(argv_b) >= FWD_ARGV_CAP:
            raise ValueError(f"Arguments exceed {FWD_ARGV_CAP - 1} UTF-8 bytes.")

        # Ensure preceding segments do not overlap uncompressed .data
        t_end = seg["t_foff"] + seg["t_fsize"]
        r_end = seg["r_foff"] + seg["r_fsize"]
        if seg["d_foff"] < max(0x100, t_end, r_end):
            raise ValueError("Unexpected NSO0 segment ordering (.data must be last).")

        path_off = idx + 8
        argv_off = path_off + FWD_PATH_CAP
        ret_off = argv_off + FWD_ARGV_CAP
        data_raw[path_off : path_off + FWD_PATH_CAP] = b"\x00" * FWD_PATH_CAP
        data_raw[path_off : path_off + len(norm_b)] = norm_b
        data_raw[argv_off : argv_off + FWD_ARGV_CAP] = b"\x00" * FWD_ARGV_CAP
        data_raw[argv_off : argv_off + len(argv_b)] = argv_b
        data_raw[ret_off : ret_off + 8] = bytes([1 if return_to_menu else 0]) + b"\x00" * 7

        flags &= ~0x04  # .data stored uncompressed
        struct.pack_into("<I", header, 0x0C, flags)
        struct.pack_into("<I", header, 0x68, len(data_raw))
        if flags & 0x20:
            header[0xE0:0x100] = sha256(data_raw)

        out = bytearray(seg["d_foff"] + len(data_raw))
        out[0:0x100] = header
        out[seg["t_foff"] : t_end] = seg["t_file"]
        out[seg["r_foff"] : r_end] = seg["r_file"]
        out[seg["d_foff"] : seg["d_foff"] + len(data_raw)] = data_raw
        return bytes(out)

    if mode == "stock_hbloader":
        if norm == "sdmc:/hbmenu.nro" and not argv_clean and not return_to_menu:
            return nso_bytes
        if argv_clean or return_to_menu:
            raise ValueError(
                "Custom arguments or return-to-menu require the Universal Forwarder loader (loader_main)."
            )
        norm_b = norm.encode("utf-8")
        if len(norm_b) > 16:
            raise ValueError(
                f"Stock kaiHEN main only supports paths up to 16 chars ({norm!r} is {len(norm_b)}). "
                "Use the Universal Forwarder loader (loader_main) for longer SD paths."
            )

        t_end = seg["t_foff"] + seg["t_fsize"]
        if seg["r_foff"] < max(0x100, t_end) or seg["d_foff"] < seg["r_foff"]:
            raise ValueError("Unexpected NSO0 segment ordering for stock .rodata patch.")

        ro_raw = bytearray(seg["ro_raw"])
        replacement = norm_b + b"\x00" * (len(STOCK_MENU_PATH) - len(norm_b))
        ro_raw = bytearray(bytes(ro_raw).replace(STOCK_MENU_PATH, replacement))

        new_d_foff = seg["r_foff"] + len(ro_raw)
        flags &= ~0x02  # .rodata stored uncompressed
        struct.pack_into("<I", header, 0x0C, flags)
        struct.pack_into("<I", header, 0x30, new_d_foff)
        struct.pack_into("<I", header, 0x64, len(ro_raw))
        if flags & 0x10:
            header[0xC0:0xE0] = sha256(ro_raw)

        out = bytearray(new_d_foff + seg["d_fsize"])
        out[0:0x100] = header
        out[seg["t_foff"] : t_end] = seg["t_file"]
        out[seg["r_foff"] : seg["r_foff"] + len(ro_raw)] = ro_raw
        out[new_d_foff : new_d_foff + seg["d_fsize"]] = seg["d_file"]
        return bytes(out)

    raise ValueError(
        "Selected file is not a supported ounce-hbloader forwarder "
        "(missing SW2FWD01 or sdmc:/hbmenu.nro). Use loader_main or SD:/kaihen/bin/game/main."
    )


def suggest_sd_nro_paths(nro_path: Path) -> list[str]:
    """Suggest SD card paths matching SD cards, local switch/ folders, or FTP uploads."""
    resolved = nro_path.resolve()
    parts = list(resolved.parts)
    name = resolved.name
    stem = resolved.stem

    suggestions: list[str] = []
    if name.lower() == "hbmenu.nro":
        suggestions.append("/hbmenu.nro")
    else:
        sw_idx = None
        for idx in range(len(parts) - 1):
            if parts[idx].lower() == "switch":
                sw_idx = idx
        if sw_idx is not None:
            suggestions.append("/" + "/".join(parts[sw_idx:]))
        elif resolved.drive and resolved.drive[0].upper() != "C" and len(parts) > 1:
            suggestions.append("/" + "/".join(parts[1:]))

        suggestions.extend(
            [
                f"/switch/{stem}/{name}",
                f"/switch/{name}",
                f"/{name}",
            ]
        )

    deduped: list[str] = []
    for item in suggestions:
        if item not in deduped:
            deduped.append(item)
    return deduped


def _truncate_utf8(text: str, max_bytes: int) -> str:
    """Truncate text cleanly to at most max_bytes UTF-8 bytes."""
    raw = text.encode("utf-8")
    if len(raw) <= max_bytes:
        return text
    return raw[:max_bytes].decode("utf-8", errors="ignore").strip()


def _first_nonempty_cstr(buf: bytes) -> str:
    text = buf.split(b"\x00", 1)[0].decode("utf-8", errors="ignore").strip()
    return text


def parse_nro(nro_path: Path) -> dict:
    """Parse an NRO0 homebrew binary and extract ASET metadata & icon if present."""
    data = nro_path.read_bytes()
    if len(data) < 0x80 or data[0x10:0x14] != b"NRO0":
        raise ValueError(f"{nro_path.name} is not a valid NRO0 file (missing 'NRO0' magic).")

    nro_size = struct.unpack_from("<I", data, 0x18)[0]
    if nro_size < 0x80 or nro_size > len(data):
        raise ValueError(f"{nro_path.name} has an invalid NRO0 size field ({nro_size}).")

    name = nro_path.stem
    author = "Homebrew"
    version = "1.0.0"
    icon_bytes: bytes | None = None

    if nro_size + 0x38 <= len(data) and data[nro_size : nro_size + 4] == b"ASET":
        icon_off, icon_size, nacp_off, nacp_size = struct.unpack_from(
            "<QQQQ", data, nro_size + 8
        )
        if icon_size > 0 and nro_size + icon_off + icon_size <= len(data):
            icon_bytes = data[nro_size + icon_off : nro_size + icon_off + icon_size]
        if nacp_size >= 0x3070 and nro_size + nacp_off + nacp_size <= len(data):
            nacp = data[nro_size + nacp_off : nro_size + nacp_off + nacp_size]
            for i in range(16):
                base = i * 0x300
                cand_name = _first_nonempty_cstr(nacp[base : base + 0x200])
                if cand_name:
                    name = _truncate_utf8(cand_name, 0x1FF) or name
                    break
            for i in range(16):
                base = i * 0x300
                cand_auth = _first_nonempty_cstr(nacp[base + 0x200 : base + 0x300])
                if cand_auth:
                    author = _truncate_utf8(cand_auth, 0xFF) or author
                    break
            cand_ver = _first_nonempty_cstr(nacp[0x3060:0x3070])
            if cand_ver:
                version = _truncate_utf8(cand_ver, 0x0F) or version

    return {
        "name": name,
        "author": author,
        "version": version,
        "icon_bytes": icon_bytes,
        "suggested_paths": suggest_sd_nro_paths(nro_path),
    }


def romfs_name_hash(parent: int, name: bytes) -> int:
    """RomFS entry hash matching SeedSwap nup.c:505-512."""
    v = (parent ^ 123456789) & 0xFFFFFFFF
    for b in name:
        v = (((v >> 5) | (v << 27)) & 0xFFFFFFFF) ^ b
    return v


def romfs_hash_count(entries: int) -> int:
    """RomFS bucket count matching SeedSwap nup.c:514-520."""
    if entries < 3:
        return 3
    if entries < 19:
        return entries | 1
    c = entries
    while any(c % p == 0 for p in (2, 3, 5, 7, 11, 13, 17)):
        c += 1
    return c


def build_pfs0(entries: Iterable[tuple[str, bytes]]) -> bytes:
    """Build a PFS0 archive sorted ASCII-ascending by entry name (matching stage.c)."""
    encoded = sorted(
        ((name, name.encode("utf-8"), payload) for name, payload in entries),
        key=lambda item: item[1],
    )
    n = len(encoded)
    strtab = b"".join(name_bytes + b"\x00" for _, name_bytes, _ in encoded)
    names_size = len(strtab)
    header_size = 16 + 0x18 * n + names_size

    out = bytearray(header_size + sum(len(p) for _, _, p in encoded))
    out[0:4] = b"PFS0"
    struct.pack_into("<III", out, 4, n, names_size, 0)

    name_at = 0
    data_at = 0
    payload_cursor = header_size
    for idx, (_, name_bytes, payload) in enumerate(encoded):
        struct.pack_into("<QQII", out, 16 + 0x18 * idx, data_at, len(payload), name_at, 0)
        name_at += len(name_bytes) + 1
        out[payload_cursor : payload_cursor + len(payload)] = payload
        payload_cursor += len(payload)
        data_at += len(payload)

    out[16 + 0x18 * n : header_size] = strtab
    return bytes(out)


def build_small_romfs(entries: Iterable[tuple[str, bytes]]) -> bytes:
    """Build a flat-root RomFS image matching SeedSwap nupkg.c:233-274."""
    items = [(name.encode("utf-8"), payload) for name, payload in entries]
    n = len(items)
    hd = romfs_hash_count(1)
    hf = romfs_hash_count(n)

    fmeta = sum(align_up(0x20 + len(name_b), 4) for name_b, _ in items)
    data_size = 0
    for _, payload in items:
        data_size = align_up(data_size, 0x10) + len(payload)

    dh_at = 0x50
    dm_at = dh_at + 4 * hd
    fh_at = dm_at + 0x18
    fm_at = fh_at + 4 * hf
    data_at = align_up(fm_at + fmeta, 0x10)

    img = bytearray(data_at + data_size)
    struct.pack_into(
        "<10Q",
        img,
        0,
        0x50,
        dh_at,
        4 * hd,
        dm_at,
        0x18,
        fh_at,
        4 * hf,
        fm_at,
        fmeta,
        data_at,
    )

    img[dh_at : dh_at + 4 * hd] = b"\xff" * (4 * hd)
    img[fh_at : fh_at + 4 * hf] = b"\xff" * (4 * hf)

    root_bucket = romfs_name_hash(0, b"") % hd
    struct.pack_into("<I", img, dh_at + 4 * root_bucket, 0)
    struct.pack_into(
        "<6I",
        img,
        dm_at,
        0,
        ROMFS_NONE,
        ROMFS_NONE,
        0 if n else ROMFS_NONE,
        ROMFS_NONE,
        0,
    )

    meta = 0
    off = 0
    for i, (name_b, payload) in enumerate(items):
        name_len = len(name_b)
        next_meta = meta + align_up(0x20 + name_len, 4)
        off = align_up(off, 0x10)

        bucket_idx = romfs_name_hash(0, name_b) % hf
        prev_bucket = struct.unpack_from("<I", img, fh_at + 4 * bucket_idx)[0]
        struct.pack_into("<I", img, fh_at + 4 * bucket_idx, meta)

        rec_at = fm_at + meta
        struct.pack_into(
            "<IIQQII",
            img,
            rec_at,
            0,
            next_meta if i + 1 < n else ROMFS_NONE,
            off,
            len(payload),
            prev_bucket,
            name_len,
        )
        img[rec_at + 0x20 : rec_at + 0x20 + name_len] = name_b
        img[data_at + off : data_at + off + len(payload)] = payload
        off += len(payload)
        meta = next_meta

    return bytes(img)


def make_pfs_section(pfs_bytes: bytes) -> tuple[bytes, bytes]:
    """Create a plain PFS0 NCA section + 0x200 FS header (nupkg.c:120-143)."""
    size = len(pfs_bytes)
    blocks = (size + PFS_BLOCK - 1) // PFS_BLOCK
    table_size = 32 * blocks
    body_at = align_up(table_size, 0x200)
    total_size = align_up(body_at + size, 0x200)

    payload = bytearray(total_size)
    for b in range(blocks):
        chunk = pfs_bytes[b * PFS_BLOCK : min((b + 1) * PFS_BLOCK, size)]
        payload[32 * b : 32 * (b + 1)] = sha256(chunk)
    payload[body_at : body_at + size] = pfs_bytes

    fs = bytearray(0x200)
    fs[0] = 2
    fs[2] = 1  # PFS0
    fs[3] = 2  # SHA-256 block table
    fs[4] = 1  # plain (not encrypted)
    fs[0x08:0x28] = sha256(payload[:table_size])
    struct.pack_into("<II", fs, 0x28, PFS_BLOCK, 2)
    struct.pack_into("<QQQ", fs, 0x38, table_size, body_at, size)
    return bytes(fs), bytes(payload)


def make_ivfc_section(romfs_bytes: bytes) -> tuple[bytes, bytes]:
    """Create a plain IVFC (RomFS) NCA section + 0x200 FS header (nupkg.c:146-179)."""
    lsize = [0] * IVFC_LEVELS
    lsize[IVFC_LEVELS - 1] = len(romfs_bytes)
    for i in range(IVFC_LEVELS - 2, -1, -1):
        lsize[i] = 32 * ((lsize[i + 1] + IVFC_BLOCK - 1) // IVFC_BLOCK)

    loff = [0] * IVFC_LEVELS
    at = 0
    for i in range(IVFC_LEVELS):
        loff[i] = at
        at = align_up(at + lsize[i], IVFC_BLOCK)

    data = bytearray(at)
    data[loff[IVFC_LEVELS - 1] : loff[IVFC_LEVELS - 1] + len(romfs_bytes)] = romfs_bytes

    for i in range(IVFC_LEVELS - 1, 0, -1):
        for o in range(0, lsize[i], IVFC_BLOCK):
            block = data[loff[i] + o : loff[i] + o + IVFC_BLOCK]
            digest = sha256(block)
            dest = loff[i - 1] + (o // IVFC_BLOCK) * 32
            data[dest : dest + 32] = digest

    fs = bytearray(0x200)
    fs[0] = 2
    fs[2] = 0  # RomFS
    fs[3] = 3  # IVFC hash tree
    fs[4] = 1  # plain (not encrypted)
    fs[0x08:0x0C] = b"IVFC"
    struct.pack_into("<III", fs, 0x0C, 0x20000, 0x20, IVFC_LEVELS + 1)
    for i in range(IVFC_LEVELS):
        struct.pack_into("<QQI", fs, 0x18 + 0x18 * i, loff[i], lsize[i], 14)
    fs[0xC8:0xE8] = sha256(data[0:IVFC_BLOCK])
    return bytes(fs), bytes(data)


def build_nca(
    nca_type: int, title_id: int, sections: list[tuple[bytes, bytes]]
) -> tuple[str, bytes, bytes]:
    """Assemble a plain NCA3 file matching SeedSwap nupkg.c:202-226."""
    header = bytearray(0xC00)
    at = 0xC00
    for i, (fs_hdr, payload) in enumerate(sections):
        if len(fs_hdr) != 0x200:
            raise ValueError("FS header must be 0x200 bytes.")
        if len(payload) % 0x200 != 0:
            raise ValueError("NCA section payload must be 0x200-aligned.")
        start_block = at // 0x200
        at += len(payload)
        end_block = at // 0x200
        struct.pack_into("<II", header, 0x240 + 16 * i, start_block, end_block)
        header[0x400 + 0x200 * i : 0x400 + 0x200 * (i + 1)] = fs_hdr
        header[0x280 + 0x20 * i : 0x280 + 0x20 * (i + 1)] = sha256(fs_hdr)

    header[0x200:0x204] = b"NCA3"
    header[0x205] = nca_type
    header[0x206] = 1  # key_generation_old = 1 (matches nupkg.c:215)
    struct.pack_into("<QQ", header, 0x208, at, title_id)
    struct.pack_into("<I", header, 0x21C, SDK_VERSION)

    nca_bytes = bytes(header) + b"".join(payload for _, payload in sections)
    digest = sha256(nca_bytes)
    ext = ".cnmt.nca" if nca_type == NCA_META else ".nca"
    filename = digest[:16].hex() + ext
    return filename, digest, nca_bytes


def inspect_npdm(npdm_bytes: bytes) -> dict:
    """Validate a Switch 2 RSA-3072 main.npdm and return donor metadata."""
    if not (0x80 <= len(npdm_bytes) <= MAX_NPDM_SIZE):
        raise ValueError(
            f"main.npdm size ({len(npdm_bytes)} B) must be between 0x80 and 0x4000 bytes."
        )
    if npdm_bytes[0:4] != b"META":
        raise ValueError("main.npdm does not start with 'META'.")

    aci_off, aci_size, acid_off, acid_size = struct.unpack_from("<IIII", npdm_bytes, 0x70)
    if (
        aci_off < 0x80
        or acid_off < 0x80
        or aci_size < 0x40
        or acid_size < 0x340
        or aci_off + aci_size > len(npdm_bytes)
        or acid_off + acid_size > len(npdm_bytes)
    ):
        raise ValueError("main.npdm has invalid or out-of-bounds ACI0/ACID offsets.")

    if npdm_bytes[aci_off : aci_off + 4] != b"ACI0":
        raise ValueError("main.npdm ACI0 section header is invalid.")
    if npdm_bytes[acid_off + 0x300 : acid_off + 0x304] != b"ACID":
        raise ValueError(
            "main.npdm does not contain a Switch 2 RSA-3072 ACID block at +0x300."
        )

    orig_pid = struct.unpack_from("<Q", npdm_bytes, aci_off + 0x10)[0]
    pid_min, pid_max = struct.unpack_from("<QQ", npdm_bytes, acid_off + 0x310)
    sys_res = struct.unpack_from("<I", npdm_bytes, 0x14)[0]
    stack = struct.unpack_from("<I", npdm_bytes, 0x1C)[0]
    return {
        "size": len(npdm_bytes),
        "host_pid": orig_pid,
        "pid_min": pid_min,
        "pid_max": pid_max,
        "stack_size": stack,
        "system_resource_size": sys_res,
        "aci_off": aci_off,
        "acid_off": acid_off,
        "acid_size": acid_size,
    }


def patch_npdm(npdm_bytes: bytes, title_id: int) -> bytes:
    """Validate a Switch 2 host main.npdm and update only ACI0's program_id."""
    info = inspect_npdm(npdm_bytes)
    if title_id == info["host_pid"]:
        raise ValueError(
            f"Title ID 0x{title_id:016x} collides with the donor host's own Title ID. "
            "Pick a different Title ID."
        )
    if not (info["pid_min"] <= title_id <= info["pid_max"]):
        raise ValueError(
            f"Title ID 0x{title_id:016x} is outside the donor ACID allowed range "
            f"[0x{info['pid_min']:016x} .. 0x{info['pid_max']:016x}]."
        )

    patched = bytearray(npdm_bytes)
    struct.pack_into("<Q", patched, info["aci_off"] + 0x10, title_id)
    return bytes(patched)


def validate_baseline_jpeg(jpeg_bytes: bytes) -> None:
    """Verify SOI, EOI, baseline SOF0, no progressive SOF2, and max size."""
    if len(jpeg_bytes) > MAX_ICON_BYTES:
        raise ValueError(
            f"JPEG icon exceeds {MAX_ICON_BYTES} bytes ({len(jpeg_bytes)} B)."
        )
    if not jpeg_bytes.startswith(b"\xff\xd8") or not jpeg_bytes.endswith(b"\xff\xd9"):
        raise ValueError("Invalid JPEG header/trailer (missing SOI or EOI).")

    pos = 2
    n = len(jpeg_bytes)
    has_sof0 = False
    while pos < n:
        if jpeg_bytes[pos] != 0xFF:
            raise ValueError("Malformed JPEG marker alignment before SOS.")
        while pos < n and jpeg_bytes[pos] == 0xFF:
            pos += 1
        if pos >= n:
            break
        marker = jpeg_bytes[pos]
        pos += 1
        if marker in (0x00, 0x01, 0xD9) or (0xD0 <= marker <= 0xD7):
            if marker == 0xD9:
                break
            continue
        if marker == 0xC0:
            has_sof0 = True
        elif marker == 0xC2:
            raise ValueError("JPEG icon must be baseline (SOF0), not progressive (SOF2).")
        if marker == 0xDA:
            break
        if pos + 2 > n:
            raise ValueError("Truncated JPEG marker segment.")
        seg_len = struct.unpack_from(">H", jpeg_bytes, pos)[0]
        if seg_len < 2 or pos + seg_len > n:
            raise ValueError("Invalid JPEG marker segment length.")
        pos += seg_len

    if not has_sof0:
        raise ValueError("JPEG icon is missing a baseline SOF0 frame.")


def _encode_baseline_jpeg(img: Image.Image) -> bytes:
    """Encode a 256x256 RGB image to baseline non-progressive JPEG <= 128 KiB."""
    rgb = img.convert("RGB")
    if rgb.size != (256, 256):
        rgb = rgb.resize((256, 256), Image.Resampling.LANCZOS)

    for quality in (90, 85, 80, 70, 60):
        buf = io.BytesIO()
        rgb.save(buf, format="JPEG", quality=quality, progressive=False, optimize=False)
        data = buf.getvalue()
        if len(data) <= MAX_ICON_BYTES:
            validate_baseline_jpeg(data)
            return data

    raise ValueError("Could not compress JPEG icon under 128 KiB even at quality=60.")


def _generate_default_icon_image() -> Image.Image:
    """Render a sleek supersampled (1024->256) generic Switch 2 custom NSP icon."""
    size = 1024
    grad_small = Image.new("RGB", (256, 256))
    c0, c1 = (20, 24, 36), (31, 43, 68)
    grad_pixels = [
        (
            int(c0[0] + (c1[0] - c0[0]) * ((x + y) / 510.0)),
            int(c0[1] + (c1[1] - c0[1]) * ((x + y) / 510.0)),
            int(c0[2] + (c1[2] - c0[2]) * ((x + y) / 510.0)),
        )
        for y in range(256)
        for x in range(256)
    ]
    grad_small.putdata(grad_pixels)
    img = grad_small.resize((size, size), Image.Resampling.BILINEAR)
    draw = ImageDraw.Draw(img)

    waves = [
        (705, 38, 1.35, 0.4, (42, 74, 138)),
        (780, 32, 1.65, 2.2, (34, 132, 148)),
        (860, 26, 1.25, 4.1, (72, 198, 214)),
    ]
    for base_y, amp, freq, phase, color in waves:
        pts = [
            (
                x,
                base_y + amp * math.sin((x / size) * 2.0 * math.pi * freq + phase),
            )
            for x in range(0, size + 1, 8)
        ]
        pts.extend([(size, size), (0, size)])
        draw.polygon(pts, fill=color)

    cx, cy = 512, 385
    badge_r = 200
    badge_bg = (38, 52, 80)
    badge_rim = (77, 163, 255)
    draw.rounded_rectangle(
        [(cx - badge_r, cy - badge_r), (cx + badge_r, cy + badge_r)],
        radius=68,
        fill=badge_bg,
        outline=badge_rim,
        width=6,
    )

    r = 118
    dx = int(round(r * math.cos(math.pi / 6.0)))
    dy = r // 2
    center = (cx, cy)
    top = (cx, cy - r)
    upper_right = (cx + dx, cy - dy)
    upper_left = (cx - dx, cy - dy)
    lower_right = (cx + dx, cy + dy)
    lower_left = (cx - dx, cy + dy)
    bottom = (cx, cy + r)

    draw.polygon([top, upper_right, center, upper_left], fill=(240, 246, 255))
    draw.polygon([upper_left, center, bottom, lower_left], fill=(184, 212, 248))
    draw.polygon([center, upper_right, lower_right, bottom], fill=(111, 182, 255))

    for end_pt in (upper_left, upper_right, bottom):
        draw.line([center, end_pt], fill=badge_bg, width=6)

    return img.resize((256, 256), Image.Resampling.LANCZOS)


def _crop_and_resize_icon(raw: Image.Image) -> Image.Image:
    if raw.mode in ("RGBA", "LA") or ("transparency" in raw.info):
        rgba = raw.convert("RGBA")
        bg = Image.new("RGBA", rgba.size, (18, 22, 30, 255))
        img = Image.alpha_composite(bg, rgba).convert("RGB")
    else:
        img = raw.convert("RGB")

    w, h = img.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    cropped = img.crop((left, top, left + side, top + side))
    return cropped.resize((256, 256), Image.Resampling.LANCZOS)


def render_icon_preview(
    icon_path: Path | None = None,
    icon_bytes: bytes | None = None,
) -> Image.Image:
    """Return the exact 256x256 RGB PIL Image encoded into the Control NCA."""
    if icon_path is not None:
        with Image.open(icon_path) as raw:
            return _crop_and_resize_icon(raw)
    if icon_bytes is not None:
        with Image.open(io.BytesIO(icon_bytes)) as raw:
            return _crop_and_resize_icon(raw)
    return _generate_default_icon_image()


def generate_default_icon() -> bytes:
    """Generate the default 256x256 baseline JPEG icon."""
    return _encode_baseline_jpeg(_generate_default_icon_image())


def prepare_icon(
    icon_path: Path | None = None,
    icon_bytes: bytes | None = None,
) -> bytes:
    """Load and center-crop/resize an icon to a 256x256 baseline JPEG, or build default."""
    return _encode_baseline_jpeg(
        render_icon_preview(icon_path=icon_path, icon_bytes=icon_bytes)
    )


def build_nacp(
    title_id: int,
    name: str,
    author: str,
    version_str: str,
    no_user_select: bool,
) -> bytes:
    """Build a 0x4000-byte control.nacp matching SeedSwap home.c/nupkg.c expectations."""
    name_b = name.strip().encode("utf-8")
    author_b = author.strip().encode("utf-8")
    ver_b = version_str.strip().encode("utf-8")
    if not name_b or len(name_b) > 0x1FF:
        raise ValueError("Title name must be 1..511 UTF-8 bytes.")
    if not author_b or len(author_b) > 0xFF:
        raise ValueError("Publisher must be non-empty and <= 255 UTF-8 bytes.")
    if not ver_b or len(ver_b) > 0x0F:
        raise ValueError("Version string must be 1..15 UTF-8 bytes.")

    nacp = bytearray(0x4000)
    for i in range(16):
        base = 0x300 * i
        nacp[base : base + len(name_b)] = name_b
        nacp[base + 0x200 : base + 0x200 + len(author_b)] = author_b

    nacp[0x3025] = 0 if no_user_select else 1
    struct.pack_into("<I", nacp, 0x302C, 1)  # SupportedLanguageFlag: American English
    nacp[0x3035] = 2  # VideoCapture: On
    struct.pack_into("<Q", nacp, 0x3038, title_id)
    nacp[0x3060 : 0x3060 + len(ver_b)] = ver_b
    struct.pack_into("<Q", nacp, 0x3070, title_id + 0x1000)
    struct.pack_into("<Q", nacp, 0x3078, title_id)

    if no_user_select:
        struct.pack_into("<Q", nacp, 0x3168, 0x400000)
        struct.pack_into("<Q", nacp, 0x3170, 0x100000)
        struct.pack_into("<Q", nacp, 0x3178, 0x100000)
    else:
        struct.pack_into("<Q", nacp, 0x3080, 0x100000)
        struct.pack_into("<Q", nacp, 0x3088, 0x100000)
        struct.pack_into("<Q", nacp, 0x3168, 0x400000)

    nacp[0x3214] = 3
    nacp[0x3217] = 1
    return bytes(nacp)


def build_cnmt(
    title_id: int,
    prog_sha: bytes,
    prog_size: int,
    ctrl_sha: bytes,
    ctrl_size: int,
) -> bytes:
    """Build Application_<tid>.cnmt (0xC0 bytes) referencing Program & Control NCAs."""
    cnmt = bytearray(0x20 + 0x10 + 2 * 0x38 + 0x20)
    struct.pack_into("<QI", cnmt, 0x00, title_id, 0)
    cnmt[0x0C] = META_APPLICATION
    struct.pack_into("<HH", cnmt, 0x0E, 0x10, 2)
    struct.pack_into("<Q", cnmt, 0x20, title_id | 0x800)

    records = [
        (prog_sha, prog_size, CONTENT_PROGRAM),
        (ctrl_sha, ctrl_size, CONTENT_CONTROL),
    ]
    for i, (digest, size, ctype) in enumerate(records):
        at = 0x30 + 0x38 * i
        cnmt[at : at + 32] = digest
        cnmt[at + 0x20 : at + 0x30] = digest[:16]
        struct.pack_into("<I", cnmt, at + 0x30, size & 0xFFFFFFFF)
        cnmt[at + 0x34] = (size >> 32) & 0xFF
        cnmt[at + 0x35] = (size >> 40) & 0xFF
        cnmt[at + 0x36] = ctype

    return bytes(cnmt)


def build_custom_nsp(
    main_path: Path,
    npdm_path: Path,
    out_path: Path,
    *,
    name: str = "Custom App",
    author: str = "Homebrew",
    version_str: str = "1.0.0",
    title_id_str: str = "0400F00000000000",
    icon_path: Path | None = None,
    icon_bytes: bytes | None = None,
    nro_path: str = "",
    nro_argv: str = "",
    return_to_menu: bool = False,
    no_user_select: bool = False,
    verify: bool = True,
) -> Path:
    """Build and optionally verify a plain Switch 2 custom .nsp."""
    title_id = parse_title_id(title_id_str)

    raw_main = main_path.read_bytes()
    nso_info = inspect_nso(raw_main)
    if nso_info["mode"] not in ("universal", "stock_hbloader"):
        raise ValueError(
            "Selected file is not a supported ounce-hbloader forwarder "
            "(missing SW2FWD01 or sdmc:/hbmenu.nro). Use loader_main or SD:/kaihen/bin/game/main."
        )
    main_bytes = patch_nso_forwarder(
        raw_main,
        nro_path=nro_path,
        nro_argv=nro_argv,
        return_to_menu=return_to_menu,
    )

    patched_npdm = patch_npdm(npdm_path.read_bytes(), title_id)
    icon_jpeg = prepare_icon(icon_path=icon_path, icon_bytes=icon_bytes)
    nacp_bytes = build_nacp(title_id, name, author, version_str, no_user_select)

    # 1. Program NCA
    exefs_pfs = build_pfs0([("main", main_bytes), ("main.npdm", patched_npdm)])
    prog_romfs = build_small_romfs([("custom_nsp.txt", b"Switch 2 custom NSP forwarder\n")])
    prog_name, prog_sha, prog_nca = build_nca(
        NCA_PROGRAM,
        title_id,
        [make_pfs_section(exefs_pfs), make_ivfc_section(prog_romfs)],
    )

    # 2. Control NCA
    ctrl_romfs = build_small_romfs(
        [("control.nacp", nacp_bytes), ("icon_AmericanEnglish.dat", icon_jpeg)]
    )
    ctrl_name, ctrl_sha, ctrl_nca = build_nca(
        NCA_CONTROL,
        title_id,
        [make_ivfc_section(ctrl_romfs)],
    )

    # 3. Meta NCA
    cnmt_bytes = build_cnmt(
        title_id, prog_sha, len(prog_nca), ctrl_sha, len(ctrl_nca)
    )
    meta_pfs = build_pfs0([(f"Application_{title_id:016x}.cnmt", cnmt_bytes)])
    meta_name, _, meta_nca = build_nca(
        NCA_META,
        title_id,
        [make_pfs_section(meta_pfs)],
    )

    # Outer NSP
    nsp_bytes = build_pfs0(
        [(prog_name, prog_nca), (ctrl_name, ctrl_nca), (meta_name, meta_nca)]
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix(out_path.suffix + ".tmp")
    try:
        tmp_path.write_bytes(nsp_bytes)
        os.replace(tmp_path, out_path)
    except Exception:
        tmp_path.unlink(missing_ok=True)
        raise

    if verify:
        from verify_nsp import verify_nsp

        verify_nsp(out_path)

    return out_path


build_forwarder_nsp = build_custom_nsp


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Build an unencrypted Switch 2 (04...) homebrew .nro forwarder .nsp for SeedSwap v1.5.0+."
    )
    parser.add_argument(
        "--main",
        required=True,
        type=Path,
        help=(
            "Path to the Switch 2 forwarder loader "
            "(universal loader_main or SD:/kaihen/bin/game/main)."
        ),
    )
    parser.add_argument(
        "--npdm",
        required=True,
        type=Path,
        help="Path to Switch 2 donor host main.npdm (e.g. SD:/switch/seedswap/hosts/<04...>/main.npdm).",
    )
    parser.add_argument(
        "--from-nro",
        default=None,
        type=Path,
        help="Optional .nro file to auto-fill Name, Publisher, Version, Icon, and default SD path.",
    )
    parser.add_argument(
        "--nro-path",
        default="",
        help="SD card target .nro path (e.g. /switch/sphaira/sphaira.nro) for forwarder loaders.",
    )
    parser.add_argument(
        "--nro-argv",
        default="",
        help="Optional command-line arguments passed to the target .nro (universal loader only).",
    )
    parser.add_argument(
        "--return-to-menu",
        action="store_true",
        help="Return to sdmc:/hbmenu.nro when the forwarded .nro exits (universal loader only).",
    )
    parser.add_argument(
        "--out",
        default=Path("custom_sw2.nsp"),
        type=Path,
        help="Output .nsp path (default: custom_sw2.nsp).",
    )
    parser.add_argument(
        "--name",
        default=None,
        help="Title name shown on Switch 2 HOME (default: from --from-nro or 'Custom App').",
    )
    parser.add_argument(
        "--author",
        default=None,
        help="Publisher string in control.nacp (default: from --from-nro or 'Homebrew').",
    )
    parser.add_argument(
        "--version-str",
        default=None,
        help="Display version string in control.nacp (default: from --from-nro or '1.0.0').",
    )
    parser.add_argument(
        "--title-id",
        default="0400F00000000000",
        help="16-hex-digit Switch 2 Title ID ending in 000 (default: 0400F00000000000).",
    )
    parser.add_argument(
        "--icon",
        default=None,
        type=Path,
        help="Optional icon image (PNG/JPG/WEBP). Overrides any icon extracted via --from-nro.",
    )
    parser.add_argument(
        "--no-user-select",
        action="store_true",
        help="Skip user selection prompt on launch and use CacheStorage instead of account save.",
    )
    parser.add_argument(
        "--no-verify",
        action="store_true",
        help="Skip automatic post-build verification.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    name = args.name
    author = args.author
    version_str = args.version_str
    nro_path = args.nro_path
    icon_bytes: bytes | None = None

    try:
        if args.from_nro is not None:
            nro_info = parse_nro(args.from_nro)
            if name is None:
                name = nro_info["name"]
            if author is None:
                author = nro_info["author"]
            if version_str is None:
                version_str = nro_info["version"]
            if not nro_path and nro_info["suggested_paths"]:
                nro_path = nro_info["suggested_paths"][0]
            if args.icon is None:
                icon_bytes = nro_info["icon_bytes"]

        name = name if name is not None else "Custom App"
        author = author if author is not None else "Homebrew"
        version_str = version_str if version_str is not None else "1.0.0"

        out = build_custom_nsp(
            main_path=args.main,
            npdm_path=args.npdm,
            out_path=args.out,
            name=name,
            author=author,
            version_str=version_str,
            title_id_str=args.title_id,
            icon_path=args.icon,
            icon_bytes=icon_bytes,
            nro_path=nro_path,
            nro_argv=args.nro_argv,
            return_to_menu=args.return_to_menu,
            no_user_select=args.no_user_select,
            verify=not args.no_verify,
        )
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 1

    print(
        f"OK: built {out} ({out.stat().st_size} bytes) "
        f"[Title ID {args.title_id.lower()}, Name {name!r}]"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
