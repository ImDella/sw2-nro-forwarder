#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Unit tests for build_nsp.py, verify_nsp.py, loader/patch_hbloader.py, and gui.py."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import tkinter as tk
import unittest
from pathlib import Path

from PIL import Image

import build_nsp
import gui
import verify_nsp

LOADER_DIR = Path(__file__).resolve().parent / "loader"
sys.path.insert(0, str(LOADER_DIR))
import patch_hbloader  # noqa: E402


def make_synthetic_nso(mode: str = "unsupported") -> bytes:
    """Create a valid uncompressed NSO0 binary with SHA-256 segment hashes."""
    text = b"\x1f\x20\x03\xd5" * 64
    if mode == "stock_hbloader":
        ro = b"HEADER\x00" + b"sdmc:/hbmenu.nro\x00" + b"\x00" * 64
    else:
        ro = b"RODATA\x00" + b"\x00" * 64

    if mode == "universal":
        cfg = (
            build_nsp.FWD_MAGIC
            + b"sdmc:/hbmenu.nro".ljust(build_nsp.FWD_PATH_CAP, b"\x00")
            + b"\x00" * build_nsp.FWD_ARGV_CAP
            + b"\x00" * 8
        )
        data = b"PRE_" + cfg + b"_POST"
    else:
        data = b"DATA\x00" + b"\x00" * 64

    t_foff = 0x100
    r_foff = t_foff + len(text)
    d_foff = r_foff + len(ro)
    flags = 0x38  # text/ro/data hashes enabled, uncompressed

    hdr = bytearray(0x100)
    hdr[0:4] = b"NSO0"
    struct.pack_into("<I", hdr, 0x0C, flags)
    struct.pack_into("<III", hdr, 0x10, t_foff, 0, len(text))
    struct.pack_into("<III", hdr, 0x20, r_foff, len(text), len(ro))
    struct.pack_into("<III", hdr, 0x30, d_foff, len(text) + len(ro), len(data))
    struct.pack_into("<III", hdr, 0x60, len(text), len(ro), len(data))
    hdr[0xA0:0xC0] = hashlib.sha256(text).digest()
    hdr[0xC0:0xE0] = hashlib.sha256(ro).digest()
    hdr[0xE0:0x100] = hashlib.sha256(data).digest()

    return bytes(hdr) + text + ro + data


def make_synthetic_sw2_npdm(
    host_pid: int = 0x0400123456780000,
    pid_min: int = 0x0400000000010000,
    pid_max: int = 0x04FFFFFFFFFFFFFF,
    sys_res: int = 0x04000000,
) -> bytes:
    """Create a synthetic Switch 2 RSA-3072-shaped main.npdm."""
    aci_off = 0x80
    aci_size = 0x60
    acid_off = aci_off + aci_size
    acid_size = 0x340
    total_size = acid_off + acid_size

    buf = bytearray(total_size)
    buf[0:4] = b"META"
    buf[0x0C] = 0x37
    struct.pack_into("<I", buf, 0x14, sys_res)
    struct.pack_into("<I", buf, 0x1C, 0x100000)
    struct.pack_into("<IIII", buf, 0x70, aci_off, aci_size, acid_off, acid_size)

    buf[aci_off : aci_off + 4] = b"ACI0"
    struct.pack_into("<Q", buf, aci_off + 0x10, host_pid)

    buf[acid_off : acid_off + 0x300] = b"\xAA" * 0x300
    buf[acid_off + 0x300 : acid_off + 0x304] = b"ACID"
    struct.pack_into("<I", buf, acid_off + 0x304, acid_size - 0x300)
    struct.pack_into("<QQ", buf, acid_off + 0x310, pid_min, pid_max)
    return bytes(buf)


def make_synthetic_rgba_png(path: Path, size: tuple[int, int] = (512, 300)) -> None:
    """Create a rectangular RGBA test PNG to exercise center-crop and JPEG conversion."""
    img = Image.new("RGBA", size, (25, 110, 210, 255))
    for y in range(60, 240):
        for x in range(180, 330):
            img.putpixel((x, y), (255, 215, 40, 220))
    img.save(path, format="PNG")


def make_synthetic_nro_with_aset(
    path: Path,
    name: str,
    author: str,
    version: str,
    jpeg_bytes: bytes,
) -> Path:
    """Create a synthetic NRO0 binary carrying an ASET icon + NACP section."""
    code = bytearray(0x100)
    code[0x10:0x14] = b"NRO0"
    struct.pack_into("<I", code, 0x18, len(code))

    nacp = bytearray(0x4000)
    nb = name.encode("utf-8")
    ab = author.encode("utf-8")
    vb = version.encode("utf-8")
    nacp[0 : len(nb)] = nb
    nacp[0x200 : 0x200 + len(ab)] = ab
    nacp[0x3060 : 0x3060 + len(vb)] = vb

    icon_off = 0x38
    nacp_off = icon_off + len(jpeg_bytes)
    aset = bytearray(0x38)
    aset[0:4] = b"ASET"
    struct.pack_into("<IQQQQ", aset, 4, 0, icon_off, len(jpeg_bytes), nacp_off, len(nacp))

    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(bytes(code) + bytes(aset) + jpeg_bytes + bytes(nacp))
    return path


class CustomNspTests(unittest.TestCase):
    def setUp(self) -> None:
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.main_path = self.root / "main"
        self.stock_path = self.root / "stock_main"
        self.univ_path = self.root / "loader_main"
        self.npdm_path = self.root / "main.npdm"

        self.main_path.write_bytes(make_synthetic_nso("unsupported"))
        self.stock_path.write_bytes(make_synthetic_nso("stock_hbloader"))
        self.univ_path.write_bytes(make_synthetic_nso("universal"))
        self.npdm_path.write_bytes(make_synthetic_sw2_npdm())

    def tearDown(self) -> None:
        self.tmp.cleanup()

    def test_default_build_and_verify(self) -> None:
        out_nsp = self.root / "default_custom.nsp"
        build_nsp.build_custom_nsp(
            main_path=self.stock_path,
            npdm_path=self.npdm_path,
            out_path=out_nsp,
        )
        summary = verify_nsp.verify_nsp(out_nsp)
        self.assertEqual(summary["title_id"], 0x0400F00000000000)
        self.assertEqual(summary["nacp_name"], "Custom App")
        self.assertEqual(summary["icon_dims"], (256, 256))
        self.assertEqual(summary["user_select"], 1)

    def test_universal_forwarder_build_and_verify(self) -> None:
        icon_png = self.root / "icon.png"
        make_synthetic_rgba_png(icon_png)
        out_nsp = self.root / "retroarch_fwd.nsp"

        rc = build_nsp.main(
            [
                "--main",
                str(self.univ_path),
                "--npdm",
                str(self.npdm_path),
                "--out",
                str(out_nsp),
                "--name",
                "Super Mario World",
                "--author",
                "RetroArch",
                "--title-id",
                "0400F00000001000",
                "--icon",
                str(icon_png),
                "--nro-path",
                "/switch/retroarch/retroarch_switch.nro",
                "--nro-argv",
                "/roms/snes/smw.sfc",
                "--return-to-menu",
                "--no-user-select",
            ]
        )
        self.assertEqual(rc, 0)

        summary = verify_nsp.verify_nsp(out_nsp)
        self.assertEqual(summary["title_id"], 0x0400F00000001000)
        self.assertEqual(summary["nacp_name"], "Super Mario World")
        self.assertEqual(summary["user_select"], 0)
        self.assertEqual(summary["icon_dims"], (256, 256))

        outer = verify_nsp.parse_pfs0(out_nsp.read_bytes())
        prog_name, prog_bytes = next(
            (n, d) for n, d in outer.items() if d[0x205] == 0
        )
        prog_info = verify_nsp._verify_nca(prog_name, prog_bytes)
        exefs = verify_nsp.parse_pfs0(verify_nsp.verify_pfs_section(*prog_info["sections"][0]))
        patched_main = exefs["main"]
        seg = build_nsp._parse_nso_segments(patched_main)
        d = seg["data_raw"]
        idx = d.find(build_nsp.FWD_MAGIC)
        self.assertNotEqual(idx, -1)
        path_val = d[idx + 8 : idx + 8 + build_nsp.FWD_PATH_CAP].split(b"\x00", 1)[0]
        argv_off = idx + 8 + build_nsp.FWD_PATH_CAP
        argv_val = d[argv_off : argv_off + build_nsp.FWD_ARGV_CAP].split(b"\x00", 1)[0]
        ret_flag = d[argv_off + build_nsp.FWD_ARGV_CAP]
        self.assertEqual(path_val, b"sdmc:/switch/retroarch/retroarch_switch.nro")
        self.assertEqual(argv_val, b"/roms/snes/smw.sfc")
        self.assertEqual(ret_flag, 1)

    def test_stock_hbloader_forwarder(self) -> None:
        # 1. Default /hbmenu.nro leaves stock unchanged
        unchanged = build_nsp.patch_nso_forwarder(self.stock_path.read_bytes(), "/hbmenu.nro")
        self.assertEqual(unchanged, self.stock_path.read_bytes())

        # 2. Short <= 16-char path patches .rodata & updates SHA-256 cleanly
        out_nsp = self.root / "short_fwd.nsp"
        build_nsp.build_custom_nsp(
            main_path=self.stock_path,
            npdm_path=self.npdm_path,
            out_path=out_nsp,
            name="Sphaira",
            nro_path="/sph.nro",
        )
        verify_nsp.verify_nsp(out_nsp)
        outer = verify_nsp.parse_pfs0(out_nsp.read_bytes())
        prog_name, prog_bytes = next(
            (n, d) for n, d in outer.items() if d[0x205] == 0
        )
        prog_info = verify_nsp._verify_nca(prog_name, prog_bytes)
        exefs = verify_nsp.parse_pfs0(verify_nsp.verify_pfs_section(*prog_info["sections"][0]))
        seg = build_nsp._parse_nso_segments(exefs["main"])
        self.assertIn(b"sdmc:/sph.nro\x00", seg["ro_raw"])

        # 3. Long path (>16 chars) or args rejected cleanly
        with self.assertRaisesRegex(ValueError, "16 chars"):
            build_nsp.patch_nso_forwarder(
                self.stock_path.read_bytes(), "/switch/sphaira/sphaira.nro"
            )
        with self.assertRaisesRegex(ValueError, "Universal Forwarder"):
            build_nsp.patch_nso_forwarder(
                self.stock_path.read_bytes(), "/sph.nro", nro_argv="/roms/a.gb"
            )

    def test_parse_nro_suggest_paths_and_cli_from_nro(self) -> None:
        default_jpg = build_nsp.generate_default_icon()
        nro_in_switch = self.root / "switch" / "sphaira" / "sphaira.nro"
        make_synthetic_nro_with_aset(
            nro_in_switch, "Sphaira", "TotalJustice", "0.9.4", default_jpg
        )

        info = build_nsp.parse_nro(nro_in_switch)
        self.assertEqual(info["name"], "Sphaira")
        self.assertEqual(info["author"], "TotalJustice")
        self.assertEqual(info["version"], "0.9.4")
        self.assertEqual(info["icon_bytes"], default_jpg)
        self.assertEqual(info["suggested_paths"][0], "/switch/sphaira/sphaira.nro")

        hb_nro = self.root / "Downloads" / "hbmenu.nro"
        make_synthetic_nro_with_aset(hb_nro, "Homebrew Menu", "switchbrew", "3.6.0", default_jpg)
        self.assertEqual(build_nsp.suggest_sd_nro_paths(hb_nro), ["/hbmenu.nro"])

        out_nsp = self.root / "from_nro.nsp"
        rc = build_nsp.main(
            [
                "--main",
                str(self.univ_path),
                "--npdm",
                str(self.npdm_path),
                "--from-nro",
                str(nro_in_switch),
                "--out",
                str(out_nsp),
            ]
        )
        self.assertEqual(rc, 0)
        summary = verify_nsp.verify_nsp(out_nsp)
        self.assertEqual(summary["nacp_name"], "Sphaira")

    def test_inspect_npdm_and_random_title_id(self) -> None:
        info = build_nsp.inspect_npdm(self.npdm_path.read_bytes())
        self.assertEqual(info["host_pid"], 0x0400123456780000)
        self.assertEqual(info["system_resource_size"], 0x04000000)

        narrow_min = 0x0400100000000000
        narrow_max = 0x0400100000001000
        tid_hex = build_nsp.random_sw2_title_id(
            exclude_pid=0x0400100000000000,
            pid_min=narrow_min,
            pid_max=narrow_max,
        )
        tid = build_nsp.parse_title_id(tid_hex)
        self.assertEqual(tid, 0x0400100000001000)
        self.assertEqual(tid >> 56, 0x04)
        self.assertEqual(tid & 0xFFF, 0)

    def test_rejects_errors(self) -> None:
        with self.assertRaisesRegex(ValueError, "collides"):
            build_nsp.build_custom_nsp(
                main_path=self.stock_path,
                npdm_path=self.npdm_path,
                out_path=self.root / "collide.nsp",
                title_id_str="0400123456780000",
            )

        narrow_npdm = self.root / "narrow.npdm"
        narrow_npdm.write_bytes(
            make_synthetic_sw2_npdm(
                host_pid=0x0400123456780000,
                pid_min=0x0400100000000000,
                pid_max=0x04001FFFFFFFF000,
            )
        )
        with self.assertRaisesRegex(ValueError, "outside the donor ACID allowed range"):
            build_nsp.build_custom_nsp(
                main_path=self.stock_path,
                npdm_path=narrow_npdm,
                out_path=self.root / "out_of_range.nsp",
                title_id_str="0400F00000000000",
            )

        bad_main = self.root / "bad_main"
        bad_main.write_bytes(b"NOPE" + b"\x00" * 300)
        with self.assertRaisesRegex(ValueError, "NSO0"):
            build_nsp.build_custom_nsp(
                main_path=bad_main,
                npdm_path=self.npdm_path,
                out_path=self.root / "bad.nsp",
            )

        with self.assertRaisesRegex(ValueError, "ounce-hbloader"):
            build_nsp.patch_nso_forwarder(self.main_path.read_bytes(), "/hbmenu.nro")

        with self.assertRaisesRegex(ValueError, "ounce-hbloader"):
            build_nsp.build_custom_nsp(
                main_path=self.main_path,
                npdm_path=self.npdm_path,
                out_path=self.root / "non_fwd.nsp",
            )

        with self.assertRaisesRegex(ValueError, "04..."):
            build_nsp.build_custom_nsp(
                main_path=self.stock_path,
                npdm_path=self.npdm_path,
                out_path=self.root / "sw1.nsp",
                title_id_str="0100F00000000000",
            )

        with self.assertRaisesRegex(ValueError, "000"):
            build_nsp.build_custom_nsp(
                main_path=self.stock_path,
                npdm_path=self.npdm_path,
                out_path=self.root / "nonzero_tail.nsp",
                title_id_str="0400F00000000800",
            )

        with self.assertRaisesRegex(ValueError, "0400000000010000"):
            build_nsp.parse_title_id("0400000000000000")
        with self.assertRaisesRegex(ValueError, "0400000000010000"):
            build_nsp.parse_title_id("0400000000001000")

        with self.assertRaisesRegex(ValueError, "Title name"):
            build_nsp.build_nacp(0x0400F00000000000, "   ", "Dev", "1.0.0", False)
        with self.assertRaisesRegex(ValueError, "Publisher"):
            build_nsp.build_nacp(0x0400F00000000000, "App", "\t  ", "1.0.0", False)
        trimmed = build_nsp.build_nacp(
            0x0400F00000000000, "  TrimApp  ", "  TrimDev ", " 1.2 ", False
        )
        self.assertEqual(trimmed[0:0x200].split(b"\x00", 1)[0], b"TrimApp")
        self.assertEqual(trimmed[0x200:0x300].split(b"\x00", 1)[0], b"TrimDev")
        self.assertEqual(trimmed[0x3060:0x3070].split(b"\x00", 1)[0], b"1.2")

    def test_loader_patcher_idempotent(self) -> None:
        sample = (
            "#include <kaihen.h>\n\nnamespace {\n"
            "constexpr char MenuPath[] = \"sdmc:/hbmenu.nro\";\n"
            "Result runMenu(Service* hen) {\n"
            + patch_hbloader.OLD_LOOP_ANCHOR
            + "\n}\n"
        )
        once = patch_hbloader.patch_clean_main(sample)
        twice = patch_hbloader.patch_clean_main(once)
        self.assertEqual(once, twice)
        self.assertIn("SW2FWD01", once)
        self.assertIn("g_forwarder_config", once)
        self.assertIn("launching_custom", once)

    def test_edge_cases_sd_prefix_truncation_and_nacp_journal(self) -> None:
        self.assertEqual(
            build_nsp.normalize_sd_nro_path("SD:/switch/sphaira/sphaira.nro"),
            "sdmc:/switch/sphaira/sphaira.nro",
        )
        self.assertEqual(
            build_nsp.normalize_sd_nro_path("sd:switch/app.nro"),
            "sdmc:/switch/app.nro",
        )
        self.assertEqual(
            build_nsp.normalize_sd_nro_path("sdmc:/hbmenu.nro"),
            "sdmc:/hbmenu.nro",
        )

        # 16-byte non-NUL version in NRO ASET NACP truncates cleanly to 15 bytes
        long_ver_nro = self.root / "longver.nro"
        default_jpg = build_nsp.generate_default_icon()
        make_synthetic_nro_with_aset(
            long_ver_nro, "LongVerApp", "Dev", "1234567890123456", default_jpg
        )
        parsed = build_nsp.parse_nro(long_ver_nro)
        self.assertEqual(parsed["version"], "123456789012345")

        out_nsp = self.root / "longver.nsp"
        build_nsp.build_custom_nsp(
            main_path=self.univ_path,
            npdm_path=self.npdm_path,
            out_path=out_nsp,
            name=parsed["name"],
            author=parsed["author"],
            version_str=parsed["version"],
            no_user_select=True,
        )
        summary = verify_nsp.verify_nsp(out_nsp)
        self.assertEqual(summary["user_select"], 0)

        nacp = build_nsp.build_nacp(0x0400F00000001000, "App", "Pub", "1.0.0", True)
        cache_sz, cache_journal = struct.unpack_from("<QQ", nacp, 0x3170)
        self.assertEqual(cache_sz, 0x100000)
        self.assertEqual(cache_journal, 0x100000)

    def test_gui_end_to_end_smoke(self) -> None:
        default_jpg = build_nsp.generate_default_icon()
        nro_file = self.root / "switch" / "mytool" / "mytool.nro"
        make_synthetic_nro_with_aset(nro_file, "My Tool", "AuthorX", "2.1.0", default_jpg)
        out_nsp = self.root / "gui_out.nsp"

        root = gui.create_root()
        root.withdraw()
        try:
            app = gui.CustomNspApp(root)
            init_tid = app.title_id_var.get()
            build_nsp.parse_title_id(init_tid)

            self.assertEqual(app._active_tab, "builder")
            self.assertFalse(app._advanced_open)
            app.toggle_advanced()
            self.assertTrue(app._advanced_open)
            app.toggle_advanced()
            self.assertFalse(app._advanced_open)

            app.switch_tab("guide")
            self.assertEqual(app._active_tab, "guide")
            app.switch_tab("builder")
            self.assertEqual(app._active_tab, "builder")

            self.assertTrue(app.load_nro_file(nro_file))
            self.assertEqual(app.name_var.get(), "My Tool")
            self.assertEqual(app.author_var.get(), "AuthorX")
            self.assertEqual(app.nro_path_var.get(), "/switch/mytool/mytool.nro")
            self.assertNotEqual(app.title_id_var.get(), init_tid)

            app.clear_nro()
            self.assertEqual(app.nro_path_var.get(), "")
            self.assertTrue(app.load_nro_file(nro_file))

            app.main_var.set(str(self.univ_path))
            app.npdm_var.set(str(self.npdm_path))
            app.out_var.set(str(out_nsp))
            tid_hex = app.on_random_title_id()
            ok = app.build_now(show_dialogs=False)
            self.assertTrue(ok)
            self.assertTrue(out_nsp.is_file())

            summary = verify_nsp.verify_nsp(out_nsp)
            self.assertEqual(f"{summary['title_id']:016x}", tid_hex.lower())
            self.assertEqual(summary["nacp_name"], "My Tool")
            self.assertEqual(summary["icon_dims"], (256, 256))
        finally:
            root.update_idletasks()
            root.destroy()


if __name__ == "__main__":
    unittest.main()
