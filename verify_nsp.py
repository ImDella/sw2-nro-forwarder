#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Independent verifier for Switch 2 plain .nsp forwarders (matching SeedSwap v1.5.0)."""

from __future__ import annotations

import argparse
import hashlib
import struct
import sys
from pathlib import Path

PFS_BLOCK = 0x10000
IVFC_BLOCK = 0x4000
IVFC_LEVELS = 6
MAX_ICON_BYTES = 0x20000
ROMFS_NONE = 0xFFFFFFFF
SW2_PID_MIN = 0x0400000000010000

NCA_PROGRAM = 0
NCA_META = 1
NCA_CONTROL = 2

META_APPLICATION = 0x80
CONTENT_PROGRAM = 1
CONTENT_CONTROL = 3


class VerificationError(AssertionError):
    """Raised when an NSP fails structural, hash, or SeedSwap compatibility checks."""


def _require(cond: bool, msg: str) -> None:
    if not cond:
        raise VerificationError(msg)


def _sha256(data: bytes | bytearray | memoryview) -> bytes:
    return hashlib.sha256(data).digest()


def _lz4_decompress_block(src: bytes, expected_len: int) -> bytes:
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
        _require(i + lit_len <= n, "NSO0 LZ4 literal out of bounds.")
        out.extend(src[i : i + lit_len])
        i += lit_len
        if i >= n:
            break
        _require(i + 2 <= n, "NSO0 LZ4 match offset truncated.")
        offset = src[i] | (src[i + 1] << 8)
        i += 2
        _require(0 < offset <= len(out), f"NSO0 LZ4 bad offset {offset}.")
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
    _require(len(out) == expected_len, f"NSO0 LZ4 size mismatch: {len(out)} != {expected_len}.")
    return bytes(out)


def _verify_nso(nso: bytes) -> None:
    _require(len(nso) >= 0x100 and nso[:4] == b"NSO0", "ExeFS 'main' is not a valid NSO0 binary.")
    flags = struct.unpack_from("<I", nso, 0x0C)[0]
    segs = [
        (".text", 0x10, 0x60, 0xA0, 1, 8),
        (".rodata", 0x20, 0x64, 0xC0, 2, 16),
        (".data", 0x30, 0x68, 0xE0, 4, 32),
    ]
    for name, hdr_off, fsize_off, hash_off, comp_bit, hash_bit in segs:
        foff, _moff, size = struct.unpack_from("<III", nso, hdr_off)
        fsize = struct.unpack_from("<I", nso, fsize_off)[0]
        if size == 0 and fsize == 0:
            continue
        _require(0x100 <= foff and foff + fsize <= len(nso), f"NSO0 {name} segment out of bounds.")
        if flags & hash_bit:
            raw = nso[foff : foff + fsize]
            if flags & comp_bit:
                seg_data = _lz4_decompress_block(raw, size)
            else:
                _require(fsize >= size, f"NSO0 {name} uncompressed segment too short.")
                seg_data = raw[:size]
            _require(_sha256(seg_data) == nso[hash_off : hash_off + 32], f"NSO0 {name} SHA-256 mismatch.")


def _romfs_name_hash(parent: int, name: bytes) -> int:
    v = (parent ^ 123456789) & 0xFFFFFFFF
    for b in name:
        v = (((v >> 5) | (v << 27)) & 0xFFFFFFFF) ^ b
    return v


def parse_pfs0(data: bytes) -> dict[str, bytes]:
    """Parse a raw PFS0 buffer into {filename: payload_bytes}."""
    _require(len(data) >= 16 and data[:4] == b"PFS0", "Invalid PFS0 magic or truncated header.")
    count, str_size, _reserved = struct.unpack_from("<III", data, 4)
    str_off = 16 + 24 * count
    data_base = str_off + str_size
    _require(data_base <= len(data), "Truncated PFS0 header/string table.")
    strtab = data[str_off:data_base]

    files: dict[str, bytes] = {}
    for i in range(count):
        off, size, name_off, _pad = struct.unpack_from("<QQII", data, 16 + 24 * i)
        _require(name_off < str_size, f"PFS0 entry {i} name_off out of bounds.")
        nul = strtab.find(b"\x00", name_off)
        _require(nul != -1, f"PFS0 entry {i} name not NUL-terminated.")
        name = strtab[name_off:nul].decode("utf-8")
        _require(data_base + off + size <= len(data), f"PFS0 entry {name!r} out of bounds.")
        _require(name not in files, f"Duplicate PFS0 entry {name!r}.")
        files[name] = data[data_base + off : data_base + off + size]
    return files


def verify_pfs_section(fs_hdr: bytes, sec_data: bytes) -> bytes:
    """Verify PFS0 block hash table & master hash and return the inner PFS0 bytes."""
    _require(fs_hdr[0] == 2, f"PFS section version expected 2, got {fs_hdr[0]}.")
    _require(fs_hdr[2] == 1, f"PFS section fs_type expected 1, got {fs_hdr[2]}.")
    _require(fs_hdr[3] == 2, f"PFS section hash_type expected 2, got {fs_hdr[3]}.")
    _require(fs_hdr[4] == 1, f"PFS section encryption expected 1 (plain), got {fs_hdr[4]}.")

    master_hash = fs_hdr[0x08:0x28]
    block_size, layers = struct.unpack_from("<II", fs_hdr, 0x28)
    _require(layers == 2 and block_size == PFS_BLOCK, f"Unexpected PFS hash params: bs={block_size}, layers={layers}.")
    ht_off, ht_size, pfs_off, pfs_size = struct.unpack_from("<QQQQ", fs_hdr, 0x30)
    _require(ht_off + ht_size <= pfs_off, "PFS hash table overlaps PFS0 body.")
    _require(pfs_off + pfs_size <= len(sec_data), "PFS0 body exceeds NCA section.")

    blocks = (pfs_size + block_size - 1) // block_size
    _require(ht_size == 32 * blocks, f"PFS hash table size mismatch: {ht_size} != {32 * blocks}.")
    ht_bytes = sec_data[ht_off : ht_off + ht_size]
    _require(_sha256(ht_bytes) == master_hash, "PFS section master hash mismatch.")

    pfs_bytes = sec_data[pfs_off : pfs_off + pfs_size]
    for b in range(blocks):
        chunk = pfs_bytes[b * block_size : min((b + 1) * block_size, pfs_size)]
        expected = ht_bytes[32 * b : 32 * (b + 1)]
        _require(_sha256(chunk) == expected, f"PFS0 block {b} SHA-256 mismatch.")
    return pfs_bytes


def verify_ivfc_section(fs_hdr: bytes, sec_data: bytes) -> bytes:
    """Verify 6-level IVFC hash tree & master hash and return the inner RomFS bytes."""
    _require(fs_hdr[0] == 2, f"IVFC section version expected 2, got {fs_hdr[0]}.")
    _require(fs_hdr[2] == 0, f"IVFC section fs_type expected 0 (RomFS), got {fs_hdr[2]}.")
    _require(fs_hdr[3] == 3, f"IVFC section hash_type expected 3, got {fs_hdr[3]}.")
    _require(fs_hdr[4] == 1, f"IVFC section encryption expected 1 (plain), got {fs_hdr[4]}.")
    _require(fs_hdr[0x08:0x0C] == b"IVFC", "Missing IVFC magic.")

    magic_ver, master_size, max_levels = struct.unpack_from("<III", fs_hdr, 0x0C)
    _require(magic_ver == 0x20000 and master_size == 0x20 and max_levels == IVFC_LEVELS + 1, "Invalid IVFC header params.")

    levels: list[tuple[int, int]] = []
    for i in range(IVFC_LEVELS):
        loff, lsize, log2 = struct.unpack_from("<QQI", fs_hdr, 0x18 + 0x18 * i)
        _require(log2 == 14, f"IVFC level {i} block_size_log2 expected 14, got {log2}.")
        _require(loff + lsize <= len(sec_data), f"IVFC level {i} exceeds section size.")
        levels.append((loff, lsize))

    master_hash = fs_hdr[0xC8:0xE8]
    _require(levels[0][0] == 0 and IVFC_BLOCK <= len(sec_data), "Invalid IVFC level 0 layout.")
    _require(_sha256(sec_data[0:IVFC_BLOCK]) == master_hash, "IVFC master hash mismatch.")

    for i in range(IVFC_LEVELS - 1, 0, -1):
        parent_off, parent_size = levels[i - 1]
        cur_off, cur_size = levels[i]
        num_blocks = (cur_size + IVFC_BLOCK - 1) // IVFC_BLOCK
        _require(parent_size == num_blocks * 32, f"IVFC level {i-1} size mismatch.")
        for b in range(num_blocks):
            blk = sec_data[cur_off + b * IVFC_BLOCK : cur_off + (b + 1) * IVFC_BLOCK]
            _require(len(blk) == IVFC_BLOCK, f"IVFC level {i} block {b} truncated.")
            expected = sec_data[parent_off + b * 32 : parent_off + (b + 1) * 32]
            _require(_sha256(blk) == expected, f"IVFC level {i} block {b} SHA-256 mismatch.")

    data_off, data_size = levels[IVFC_LEVELS - 1]
    return sec_data[data_off : data_off + data_size]


def lookup_romfs_files(romfs: bytes) -> dict[str, bytes]:
    """Traverse root directory and verify RomFS hash-table lookups for all entries."""
    _require(len(romfs) >= 0x50, "Truncated RomFS header.")
    hdr = struct.unpack_from("<10Q", romfs, 0)
    (
        hdr_len,
        dh_at,
        dh_len,
        dm_at,
        dm_len,
        fh_at,
        fh_len,
        fm_at,
        fm_len,
        data_at,
    ) = hdr
    _require(hdr_len == 0x50, f"Unexpected RomFS header size {hdr_len:#x}.")
    _require(
        dh_at + dh_len <= len(romfs)
        and dm_at + dm_len <= len(romfs)
        and fh_at + fh_len <= len(romfs)
        and fm_at + fm_len <= len(romfs)
        and data_at <= len(romfs),
        "RomFS tables out of bounds.",
    )
    _require(dh_len >= 4 and dh_len % 4 == 0, "Invalid RomFS dir hash bucket table.")
    _require(fh_len >= 4 and fh_len % 4 == 0, "Invalid RomFS file hash bucket table.")

    hd = dh_len // 4
    root_bucket = struct.unpack_from("<I", romfs, dh_at + 4 * (_romfs_name_hash(0, b"") % hd))[0]
    _require(root_bucket == 0, f"Root directory not found in dir hash bucket (got {root_bucket:#x}).")

    parent, _sib, _child_dir, first_file, _next_hash, name_len = struct.unpack_from("<6I", romfs, dm_at)
    _require(parent == 0 and name_len == 0, "Invalid RomFS root directory entry.")

    hf = fh_len // 4
    files: dict[str, bytes] = {}
    cur = first_file
    while cur != ROMFS_NONE:
        _require(cur + 0x20 <= fm_len, "RomFS file metadata offset out of bounds.")
        f_parent, next_sib, off, sz, _next_hash, nlen = struct.unpack_from("<IIQQII", romfs, fm_at + cur)
        _require(f_parent == 0, "Non-root RomFS parent in flat layout.")
        _require(cur + 0x20 + nlen <= fm_len, "RomFS filename out of bounds.")
        name_b = romfs[fm_at + cur + 0x20 : fm_at + cur + 0x20 + nlen]
        _require(data_at + off + sz <= len(romfs), "RomFS file data out of bounds.")

        bucket = _romfs_name_hash(0, name_b) % hf
        probe = struct.unpack_from("<I", romfs, fh_at + 4 * bucket)[0]
        reached = False
        while probe != ROMFS_NONE:
            if probe == cur:
                reached = True
                break
            probe = struct.unpack_from("<I", romfs, fm_at + probe + 24)[0]
        _require(reached, f"RomFS file {name_b!r} unreachable from hash bucket {bucket}.")

        name = name_b.decode("utf-8")
        files[name] = romfs[data_at + off : data_at + off + sz]
        cur = next_sib

    return files


def verify_baseline_jpeg(jpeg_bytes: bytes) -> tuple[int, int]:
    """Verify baseline non-progressive 256x256 JPEG <= 128 KiB and return (width, height)."""
    _require(len(jpeg_bytes) <= MAX_ICON_BYTES, f"Icon JPEG too large: {len(jpeg_bytes)} B.")
    _require(
        jpeg_bytes.startswith(b"\xff\xd8") and jpeg_bytes.endswith(b"\xff\xd9"),
        "Icon JPEG missing SOI/EOI markers.",
    )
    pos = 2
    n = len(jpeg_bytes)
    dims: tuple[int, int] | None = None
    while pos < n:
        _require(jpeg_bytes[pos] == 0xFF, "Malformed JPEG marker alignment.")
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
        if marker == 0xDA:
            break
        _require(pos + 2 <= n, "Truncated JPEG segment.")
        seg_len = struct.unpack_from(">H", jpeg_bytes, pos)[0]
        _require(seg_len >= 2 and pos + seg_len <= n, "Invalid JPEG segment length.")
        if marker == 0xC2:
            raise VerificationError("Icon JPEG uses progressive encoding (SOF2), must be baseline (SOF0).")
        if marker == 0xC0:
            _require(seg_len >= 9, "Truncated SOF0 segment.")
            precision, height, width, components = struct.unpack_from(">BHHB", jpeg_bytes, pos + 2)
            _require(precision == 8 and components == 3, f"Icon JPEG must be 8-bit RGB, got bits={precision}, comp={components}.")
            dims = (width, height)
        pos += seg_len

    _require(dims == (256, 256), f"Icon JPEG must be 256x256 baseline SOF0, got {dims}.")
    return dims


def _verify_npdm(npdm: bytes, expected_title_id: int) -> None:
    _require(0x80 <= len(npdm) <= 0x4000, f"Unexpected main.npdm size: {len(npdm):#x}.")
    _require(npdm[:4] == b"META", "main.npdm missing 'META' magic.")
    aci_off, aci_size, acid_off, acid_size = struct.unpack_from("<IIII", npdm, 0x70)
    _require(
        aci_off >= 0x80
        and acid_off >= 0x80
        and aci_size >= 0x40
        and acid_size >= 0x340
        and aci_off + aci_size <= len(npdm)
        and acid_off + acid_size <= len(npdm),
        "main.npdm ACI0/ACID bounds invalid.",
    )
    _require(npdm[aci_off : aci_off + 4] == b"ACI0", "Missing ACI0 magic in main.npdm.")
    _require(npdm[acid_off + 0x300 : acid_off + 0x304] == b"ACID", "Missing Switch 2 RSA-3072 ACID magic at +0x300.")
    pid = struct.unpack_from("<Q", npdm, aci_off + 0x10)[0]
    _require(pid == expected_title_id, f"ACI0 program_id 0x{pid:016x} != 0x{expected_title_id:016x}.")
    pid_min, pid_max = struct.unpack_from("<QQ", npdm, acid_off + 0x310)
    _require(
        pid_min <= pid <= pid_max,
        f"ACI0 program_id 0x{pid:016x} outside ACID range [0x{pid_min:016x}..0x{pid_max:016x}].",
    )


def _verify_nacp(nacp: bytes, title_id: int) -> None:
    _require(len(nacp) == 0x4000, f"control.nacp expected 0x4000 bytes, got {len(nacp):#x}.")
    name = nacp[0x000:0x200].split(b"\x00", 1)[0].decode("utf-8")
    author = nacp[0x200:0x300].split(b"\x00", 1)[0].decode("utf-8")
    _require(bool(name), "control.nacp American English name is empty.")
    _require(bool(author), "control.nacp publisher is empty (SeedSwap would rewrite spaces).")
    _require(nacp[0x3035] == 2, f"control.nacp VideoCapture expected 2, got {nacp[0x3035]}.")

    save_user, save_journal = struct.unpack_from("<QQ", nacp, 0x3080)
    save_dev = struct.unpack_from("<Q", nacp, 0x3090)[0]
    save_max = struct.unpack_from("<Q", nacp, 0x3148)[0]
    cache_size = struct.unpack_from("<Q", nacp, 0x3170)[0]
    _require(
        any(v > 0 for v in (save_user, save_journal, save_dev, save_max, cache_size)),
        "control.nacp has all save/cache sizes zero (SeedSwap control_fix would inject 256 MiB user save).",
    )
    owner_id = struct.unpack_from("<Q", nacp, 0x3078)[0]
    _require(owner_id == title_id, f"SaveDataOwnerId 0x{owner_id:016x} != 0x{title_id:016x}.")


def _verify_nca(name: str, data: bytes) -> dict:
    _require(len(data) >= 0xC00, f"{name}: NCA smaller than 0xC00 header.")
    _require(data[0x200:0x204] == b"NCA3", f"{name}: not a plain NCA3 header.")
    digest = _sha256(data)
    _require(
        name.startswith(digest[:16].hex()),
        f"{name}: filename prefix does not match NCA SHA-256 ({digest[:16].hex()}).",
    )
    nca_type = data[0x205]
    nca_size, program_id = struct.unpack_from("<QQ", data, 0x208)
    _require(nca_size == len(data), f"{name}: header size {nca_size} != actual {len(data)}.")
    _require(
        (program_id >> 56) == 0x04 and (program_id & 0xFFF) == 0 and program_id >= SW2_PID_MIN,
        f"{name}: invalid Switch 2 ID 0x{program_id:016x}.",
    )
    _require(data[0x230:0x240] == b"\x00" * 16, f"{name}: plain NCA must have zeroed rights_id.")

    sections: list[tuple[bytes, bytes]] = []
    for i in range(4):
        s_blk, e_blk = struct.unpack_from("<II", data, 0x240 + 16 * i)
        if s_blk == 0:
            continue
        start = s_blk * 0x200
        end = e_blk * 0x200
        _require(0xC00 <= start < end <= len(data), f"{name}: section {i} range [{start:#x},{end:#x}) invalid.")
        fs_hdr = data[0x400 + 0x200 * i : 0x400 + 0x200 * (i + 1)]
        expected_fs_sha = data[0x280 + 0x20 * i : 0x280 + 0x20 * (i + 1)]
        _require(_sha256(fs_hdr) == expected_fs_sha, f"{name}: section {i} FS header SHA-256 mismatch.")
        _require(fs_hdr[4] == 1, f"{name}: section {i} encryption byte expected 1, got {fs_hdr[4]}.")
        sections.append((fs_hdr, data[start:end]))

    return {
        "name": name,
        "type": nca_type,
        "program_id": program_id,
        "sha256": digest,
        "size": nca_size,
        "sections": sections,
    }


def verify_nsp(nsp_path: Path) -> dict:
    """Verify every structural and cryptographic invariant of a generated Switch 2 custom NSP."""
    raw = nsp_path.read_bytes()
    outer = parse_pfs0(raw)
    _require(len(outer) == 3, f"Expected 3 NCA entries in NSP, got {len(outer)}: {list(outer)}.")

    by_type: dict[int, dict] = {}
    for entry_name, entry_data in outer.items():
        info = _verify_nca(entry_name, entry_data)
        ctype = info["type"]
        if ctype == NCA_META:
            _require(entry_name.endswith(".cnmt.nca"), f"Meta NCA {entry_name!r} must end with '.cnmt.nca'.")
        else:
            _require(entry_name.endswith(".nca") and not entry_name.endswith(".cnmt.nca"), f"Unexpected filename {entry_name!r}.")
        _require(ctype not in by_type, f"Duplicate NCA type {ctype}.")
        by_type[ctype] = info

    _require(set(by_type) == {NCA_PROGRAM, NCA_META, NCA_CONTROL}, f"Missing NCA types: {set(by_type)}.")
    pids = {info["program_id"] for info in by_type.values()}
    _require(len(pids) == 1, f"Program IDs differ across NCAs: {[hex(p) for p in pids]}.")
    title_id = next(iter(pids))

    prog = by_type[NCA_PROGRAM]
    _require(len(prog["sections"]) == 2, "Program NCA must have 2 sections (ExeFS + RomFS).")
    exefs_raw = verify_pfs_section(*prog["sections"][0])
    exefs_files = parse_pfs0(exefs_raw)
    _require("main" in exefs_files and "main.npdm" in exefs_files, f"ExeFS missing main/main.npdm: {list(exefs_files)}.")
    _verify_nso(exefs_files["main"])
    _verify_npdm(exefs_files["main.npdm"], title_id)
    prog_romfs_raw = verify_ivfc_section(*prog["sections"][1])
    prog_romfs_files = lookup_romfs_files(prog_romfs_raw)
    _require(len(prog_romfs_files) >= 1, "Program RomFS should contain at least one file.")

    ctrl = by_type[NCA_CONTROL]
    _require(len(ctrl["sections"]) == 1, "Control NCA must have 1 IVFC section.")
    ctrl_romfs_raw = verify_ivfc_section(*ctrl["sections"][0])
    ctrl_files = lookup_romfs_files(ctrl_romfs_raw)
    _require("control.nacp" in ctrl_files and "icon_AmericanEnglish.dat" in ctrl_files, f"Control RomFS missing files: {list(ctrl_files)}.")
    _verify_nacp(ctrl_files["control.nacp"], title_id)
    icon_dims = verify_baseline_jpeg(ctrl_files["icon_AmericanEnglish.dat"])

    meta = by_type[NCA_META]
    _require(len(meta["sections"]) == 1, "Meta NCA must have 1 PFS0 section.")
    meta_pfs = parse_pfs0(verify_pfs_section(*meta["sections"][0]))
    cnmt_name = f"Application_{title_id:016x}.cnmt"
    _require(cnmt_name in meta_pfs, f"Meta PFS0 missing {cnmt_name!r}: {list(meta_pfs)}.")
    cnmt = meta_pfs[cnmt_name]
    _require(len(cnmt) >= 0xA0, "CNMT too short.")
    c_tid, _c_ver = struct.unpack_from("<QI", cnmt, 0x00)
    c_type = cnmt[0x0C]
    ext_size, rec_count = struct.unpack_from("<HH", cnmt, 0x0E)
    _require(c_tid == title_id and c_type == META_APPLICATION, "CNMT header title ID or type mismatch.")
    _require(ext_size == 0x10 and rec_count == 2, f"CNMT ext_size/rec_count expected (0x10, 2), got ({ext_size:#x}, {rec_count}).")

    seen_rec_types: dict[int, tuple[bytes, bytes, int]] = {}
    for i in range(2):
        at = 0x20 + ext_size + 0x38 * i
        r_sha = cnmt[at : at + 32]
        r_cid = cnmt[at + 0x20 : at + 0x30]
        r_size_lo, b4, b5, r_ctype = struct.unpack_from("<IBBB", cnmt, at + 0x30)
        r_size = r_size_lo | (b4 << 32) | (b5 << 40)
        seen_rec_types[r_ctype] = (r_sha, r_cid, r_size)

    _require(CONTENT_PROGRAM in seen_rec_types and CONTENT_CONTROL in seen_rec_types, "CNMT missing Program or Control record.")
    for ctype, nca_info in ((CONTENT_PROGRAM, prog), (CONTENT_CONTROL, ctrl)):
        r_sha, r_cid, r_size = seen_rec_types[ctype]
        _require(r_sha == nca_info["sha256"], f"CNMT record type {ctype} SHA-256 mismatch.")
        _require(r_cid == nca_info["sha256"][:16], f"CNMT record type {ctype} content ID mismatch.")
        _require(r_size == nca_info["size"], f"CNMT record type {ctype} size mismatch.")

    return {
        "title_id": title_id,
        "icon_dims": icon_dims,
        "icon_bytes": len(ctrl_files["icon_AmericanEnglish.dat"]),
        "nacp_name": ctrl_files["control.nacp"][:0x200].split(b"\x00", 1)[0].decode("utf-8"),
        "user_select": ctrl_files["control.nacp"][0x3025],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify a generated Switch 2 custom .nsp.")
    parser.add_argument("nsp", type=Path, help="Path to the .nsp file to verify.")
    args = parser.parse_args(argv)
    try:
        summary = verify_nsp(args.nsp)
    except Exception as exc:
        print(f"VERIFY FAILED: {exc}", file=sys.stderr)
        return 1

    print(
        f"VERIFIED OK: {args.nsp} "
        f"[Title ID {summary['title_id']:016x}, Name {summary['nacp_name']!r}, "
        f"Icon {summary['icon_dims'][0]}x{summary['icon_dims'][1]} JPEG ({summary['icon_bytes']} B), "
        f"UserSelect={summary['user_select']}]"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
