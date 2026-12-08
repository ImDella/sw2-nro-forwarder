#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 ImDella
"""Modern Obsidian Dark Desktop GUI for building and verifying Switch 2 custom .nsp packages."""

from __future__ import annotations

import os
import subprocess
import sys
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox

import customtkinter as ctk
from PIL import Image, ImageDraw, ImageTk

import build_nsp
import verify_nsp

# Switch 2 Obsidian Dark palette
BG = "#0D1017"
SURFACE = "#151A24"
SURFACE_ALT = "#1C2331"
INPUT_BG = "#0E131B"
BORDER = "#242D3E"
BORDER_STRONG = "#33415C"
DIVIDER = "#1E2636"

TEXT = "#F1F5FB"
MUTED = "#94A3B8"
DIM = "#64748B"

ACCENT = "#2997FF"
ACCENT_HOVER = "#1C7EE0"
CYAN = "#38BDF8"
CORAL = "#FF5364"

BTN_SEC = "#212A3A"
BTN_SEC_HOVER = "#2C374B"

SUCCESS = "#22C55E"
SUCCESS_BG = "#122B21"
WARN = "#F59E0B"
WARN_BG = "#2C2211"
ERROR = "#F87171"
ERROR_BG = "#2D161B"

ALERT_SURFACE = "#1A1217"
ALERT_BORDER = "#5B2330"

PRESET_NRO_PATHS = [
    "/hbmenu.nro",
    "/switch/sphaira/sphaira.nro",
    "/switch/seedswap.nro",
    "/switch/retroarch/retroarch_switch.nro",
]


def create_root() -> ctk.CTk:
    """Create and configure the root CustomTkinter window."""
    ctk.set_appearance_mode("dark")
    ctk.set_default_color_theme("blue")
    return ctk.CTk()


def _make_app_logo_image(size: int = 128) -> Image.Image:
    """Render a supersampled Switch 2 Joy-Con-inspired rounded squircle emblem."""
    ss = size * 4
    img = Image.new("RGBA", (ss, ss), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    margin = int(ss * 0.04)
    radius = int(ss * 0.24)
    draw.rounded_rectangle(
        [margin, margin, ss - margin, ss - margin],
        radius=radius,
        fill=(22, 29, 43, 255),
        outline=(51, 65, 92, 255),
        width=max(2, int(ss * 0.03)),
    )

    # Left cyan & right coral Switch 2 accents
    pad = int(ss * 0.16)
    rail_w = int(ss * 0.22)
    rail_r = int(ss * 0.11)
    draw.rounded_rectangle(
        [pad, pad, pad + rail_w, ss - pad],
        radius=rail_r,
        fill=(56, 189, 248, 255),
    )
    draw.rounded_rectangle(
        [ss - pad - rail_w, pad, ss - pad, ss - pad],
        radius=rail_r,
        fill=(255, 83, 100, 255),
    )

    # Dark center visor + crisp forward arrow / cube mark
    cx = ss // 2
    cy = ss // 2
    inner_r = int(ss * 0.16)
    draw.rounded_rectangle(
        [cx - inner_r, cy - int(ss * 0.22), cx + inner_r, cy + int(ss * 0.22)],
        radius=int(ss * 0.08),
        fill=(13, 16, 23, 255),
    )
    tri_r = int(ss * 0.105)
    draw.polygon(
        [
            (cx - tri_r // 2, cy - tri_r),
            (cx + tri_r, cy),
            (cx - tri_r // 2, cy + tri_r),
        ],
        fill=(241, 245, 251, 255),
    )

    return img.resize((size, size), Image.Resampling.LANCZOS)


def _round_preview_image(img: Image.Image, target_size: int = 178, radius: int = 14) -> Image.Image:
    """Apply rounded corners for the Switch 2 HOME tile preview (output NSP stays square)."""
    rgba = img.convert("RGBA").resize((target_size, target_size), Image.Resampling.LANCZOS)
    mask_ss = target_size * 4
    mask = Image.new("L", (mask_ss, mask_ss), 0)
    mdraw = ImageDraw.Draw(mask)
    mdraw.rounded_rectangle([0, 0, mask_ss - 1, mask_ss - 1], radius=radius * 4, fill=255)
    mask = mask.resize((target_size, target_size), Image.Resampling.LANCZOS)
    rgba.putalpha(mask)
    return rgba


class CustomNspApp:
    """Modern CustomTkinter GUI controller for Switch 2 NRO forwarder creation."""

    def __init__(self, root: ctk.CTk | tk.Misc) -> None:
        self.root = root
        self.root.title("SW2 NRO Forwarder")
        self.root.configure(fg_color=BG)
        self.root.minsize(980, 680)
        self.root.geometry("1080x760")

        self._init_fonts()
        self._set_window_icon()

        default_loader = Path(__file__).resolve().parent / "loader_main"
        initial_main = str(default_loader) if default_loader.is_file() else ""

        self.main_var = tk.StringVar(value=initial_main)
        self.npdm_var = tk.StringVar()
        self.out_var = tk.StringVar(value=str(Path.cwd() / "custom_sw2.nsp"))
        self.nro_path_var = tk.StringVar()
        self.nro_argv_var = tk.StringVar()
        self.return_to_menu_var = tk.BooleanVar(value=False)

        self.name_var = tk.StringVar(value="Custom App")
        self.author_var = tk.StringVar(value="Homebrew")
        self.version_var = tk.StringVar(value="1.0.0")
        self.title_id_var = tk.StringVar(value=build_nsp.random_sw2_title_id().upper())
        self.no_user_select_var = tk.BooleanVar(value=False)

        self.icon_path: Path | None = None
        self.icon_bytes: bytes | None = None
        self._donor_info: dict | None = None
        self._last_output_dir: Path | None = None
        self._preview_ctk_image: ctk.CTkImage | None = None
        self._logo_ctk_image: ctk.CTkImage | None = None
        self._window_icon_photo: ImageTk.PhotoImage | None = None
        self._active_tab = "builder"
        self._advanced_open = False

        # Status labels & readiness widgets initialized during UI build
        self.nro_hint_pill: ctk.CTkFrame | None = None
        self.nro_hint_label: ctk.CTkLabel | None = None
        self.main_pill: ctk.CTkFrame | None = None
        self.main_status: ctk.CTkLabel | None = None
        self.npdm_pill: ctk.CTkFrame | None = None
        self.npdm_status: ctk.CTkLabel | None = None
        self.dot_loader_lbl: ctk.CTkLabel | None = None
        self.dot_npdm_lbl: ctk.CTkLabel | None = None
        self.dot_tid_lbl: ctk.CTkLabel | None = None

        self._build_ui()
        self._bind_traces()
        self.refresh_icon_preview()
        self._update_preview_caption()
        self._validate_main()
        self._validate_npdm()
        self._validate_title_id()
        self.switch_tab("builder")

        if initial_main:
            self._log(f"Universal loader auto-detected ({default_loader.name}).", "ok")
        else:
            self._log("Ready. Pick a .nro or select your Switch 2 files.", "muted")

    def _init_fonts(self) -> None:
        ui_family = "Segoe UI" if sys.platform.startswith("win") else None
        mono_family = "Consolas" if sys.platform.startswith("win") else "TkFixedFont"
        self.f_header = ctk.CTkFont(family=ui_family, size=18, weight="bold")
        self.f_section = ctk.CTkFont(family=ui_family, size=14, weight="bold")
        self.f_preview_title = ctk.CTkFont(family=ui_family, size=15, weight="bold")
        self.f_ui = ctk.CTkFont(family=ui_family, size=12)
        self.f_bold = ctk.CTkFont(family=ui_family, size=12, weight="bold")
        self.f_cta = ctk.CTkFont(family=ui_family, size=14, weight="bold")
        self.f_small = ctk.CTkFont(family=ui_family, size=11)
        self.f_pill = ctk.CTkFont(family=ui_family, size=10, weight="bold")
        self.f_mono = ctk.CTkFont(family=mono_family, size=12)
        self.f_mono_small = ctk.CTkFont(family=mono_family, size=11)

    def _set_window_icon(self) -> None:
        try:
            logo_128 = _make_app_logo_image(128)
            self._logo_ctk_image = ctk.CTkImage(
                light_image=logo_128, dark_image=logo_128, size=(32, 32)
            )
            icon_64 = logo_128.resize((64, 64), Image.Resampling.LANCZOS)
            self._window_icon_photo = ImageTk.PhotoImage(icon_64)
            self.root.iconphoto(True, self._window_icon_photo)
        except Exception:
            self._logo_ctk_image = None

    def _build_ui(self) -> None:
        self.root.columnconfigure(0, weight=1)
        self.root.rowconfigure(0, weight=0)
        self.root.rowconfigure(1, weight=0)
        self.root.rowconfigure(2, weight=1)

        # Header Bar
        header = ctk.CTkFrame(self.root, fg_color=BG, height=52, corner_radius=0)
        header.grid(row=0, column=0, sticky="ew", padx=18, pady=(8, 6))
        header.columnconfigure(0, weight=1)

        brand_row = ctk.CTkFrame(header, fg_color="transparent")
        brand_row.grid(row=0, column=0, sticky="w")

        if self._logo_ctk_image is not None:
            ctk.CTkLabel(brand_row, text="", image=self._logo_ctk_image).pack(
                side="left", padx=(0, 10)
            )
        ctk.CTkLabel(
            brand_row, text="SW2 NRO Forwarder", text_color=TEXT, font=self.f_header
        ).pack(side="left")

        badge_pill = ctk.CTkFrame(
            brand_row,
            fg_color=SURFACE_ALT,
            corner_radius=999,
            border_width=1,
            border_color=BORDER_STRONG,
        )
        badge_pill.pack(side="left", padx=(10, 0))
        ctk.CTkLabel(
            badge_pill,
            text="Switch 2 · 04...",
            text_color=CYAN,
            font=self.f_pill,
            padx=10,
            pady=2,
        ).pack()

        self.nav_var = tk.StringVar(value="Builder")
        self.nav_seg = ctk.CTkSegmentedButton(
            header,
            values=["Builder", "How to Use"],
            variable=self.nav_var,
            command=self._on_nav_segment,
            fg_color=SURFACE,
            selected_color=ACCENT,
            selected_hover_color=ACCENT_HOVER,
            unselected_color=SURFACE,
            unselected_hover_color=SURFACE_ALT,
            text_color=TEXT,
            font=self.f_bold,
            corner_radius=10,
            border_width=2,
            height=34,
        )
        self.nav_seg.grid(row=0, column=1, sticky="e")

        # 1px Hairline Divider
        ctk.CTkFrame(self.root, fg_color=DIVIDER, height=1, corner_radius=0).grid(
            row=1, column=0, sticky="ew", padx=18
        )

        # Workspace Stack
        self.stack = ctk.CTkFrame(self.root, fg_color="transparent")
        self.stack.grid(row=2, column=0, sticky="nsew", padx=18, pady=(12, 16))
        self.stack.columnconfigure(0, weight=1)
        self.stack.rowconfigure(0, weight=1)

        self.builder_frame = ctk.CTkFrame(self.stack, fg_color="transparent")
        self.builder_frame.grid(row=0, column=0, sticky="nsew")
        self._build_builder_view(self.builder_frame)

        self.guide_frame = ctk.CTkFrame(self.stack, fg_color="transparent")
        self.guide_frame.grid(row=0, column=0, sticky="nsew")
        self._build_guide_view(self.guide_frame)

    def _on_nav_segment(self, selected: str) -> None:
        self.switch_tab("guide" if selected == "How to Use" else "builder")

    def _make_card(
        self,
        parent: tk.Misc,
        title: str,
        pill_text: str | None = None,
        fg_color: str = SURFACE,
        border_color: str = BORDER,
    ) -> tuple[ctk.CTkFrame, ctk.CTkFrame | None, ctk.CTkLabel | None]:
        card = ctk.CTkFrame(
            parent,
            fg_color=fg_color,
            corner_radius=14,
            border_width=1,
            border_color=border_color,
        )
        card.columnconfigure(0, weight=1)

        head = ctk.CTkFrame(card, fg_color="transparent")
        head.grid(row=0, column=0, sticky="ew", padx=14, pady=(8, 3))
        head.columnconfigure(0, weight=1)
        ctk.CTkLabel(head, text=title, text_color=TEXT, font=self.f_section).grid(
            row=0, column=0, sticky="w"
        )

        pill_frame = None
        pill_lbl = None
        if pill_text is not None:
            pill_frame = ctk.CTkFrame(
                head,
                fg_color=SURFACE_ALT,
                corner_radius=999,
                border_width=1,
                border_color=BORDER,
            )
            pill_frame.grid(row=0, column=1, sticky="e")
            pill_lbl = ctk.CTkLabel(
                pill_frame,
                text=pill_text,
                text_color=MUTED,
                font=self.f_pill,
                padx=9,
                pady=1,
            )
            pill_lbl.pack()

        return card, pill_frame, pill_lbl

    def _make_entry(
        self,
        parent: tk.Misc,
        var: tk.StringVar,
        mono: bool = False,
        height: int = 32,
    ) -> ctk.CTkEntry:
        return ctk.CTkEntry(
            parent,
            textvariable=var,
            height=height,
            corner_radius=8,
            fg_color=INPUT_BG,
            border_color=BORDER_STRONG,
            border_width=1,
            text_color=TEXT,
            font=self.f_mono if mono else self.f_ui,
        )

    def _build_builder_view(self, parent: ctk.CTkFrame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.columnconfigure(1, weight=0, minsize=352)
        parent.rowconfigure(0, weight=1)

        # Left Column: Scrollable Cards
        self.left_scroll = ctk.CTkScrollableFrame(
            parent,
            fg_color="transparent",
            scrollbar_button_color=SURFACE_ALT,
            scrollbar_button_hover_color=BORDER_STRONG,
        )
        self.left_scroll.grid(row=0, column=0, sticky="nsew", padx=(0, 12))
        self.left_scroll.columnconfigure(0, weight=1)

        # Card 1: 1 · App Target
        card1, _, _ = self._make_card(
            self.left_scroll, "1 · App Target", pill_text="Homebrew .nro Target"
        )
        card1.grid(row=0, column=0, sticky="ew", pady=(0, 7))

        c1_body = ctk.CTkFrame(card1, fg_color="transparent")
        c1_body.grid(row=1, column=0, sticky="ew", padx=14, pady=(1, 9))
        c1_body.columnconfigure(0, weight=1)

        pick_row = ctk.CTkFrame(c1_body, fg_color="transparent")
        pick_row.grid(row=0, column=0, sticky="ew", pady=(0, 6))
        pick_row.columnconfigure(2, weight=1)

        ctk.CTkButton(
            pick_row,
            text="Pick .nro File...",
            command=self._pick_nro,
            fg_color=ACCENT,
            hover_color=ACCENT_HOVER,
            text_color="#FFFFFF",
            font=self.f_bold,
            height=32,
            width=122,
            corner_radius=8,
        ).grid(row=0, column=0, padx=(0, 8))

        ctk.CTkButton(
            pick_row,
            text="Clear",
            command=self.clear_nro,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            font=self.f_ui,
            height=32,
            width=66,
            corner_radius=8,
        ).grid(row=0, column=1, padx=(0, 8))

        self.nro_hint_pill = ctk.CTkFrame(
            pick_row,
            fg_color="transparent",
            corner_radius=999,
            border_width=0,
        )
        self.nro_hint_pill.grid(row=0, column=2, sticky="w")
        self.nro_hint_label = ctk.CTkLabel(
            self.nro_hint_pill,
            text="Auto-fills icon, title & SD path",
            text_color=MUTED,
            font=self.f_small,
            padx=8,
            pady=2,
        )
        self.nro_hint_label.pack()

        ctk.CTkLabel(
            c1_body, text="SD Card .nro Path", text_color=MUTED, font=self.f_small
        ).grid(row=1, column=0, sticky="w", pady=(0, 2))

        self.nro_path_combo = ctk.CTkComboBox(
            c1_body,
            variable=self.nro_path_var,
            values=PRESET_NRO_PATHS,
            height=32,
            corner_radius=8,
            fg_color=INPUT_BG,
            border_color=BORDER_STRONG,
            border_width=1,
            button_color=BTN_SEC,
            button_hover_color=BTN_SEC_HOVER,
            dropdown_fg_color=SURFACE,
            dropdown_hover_color=SURFACE_ALT,
            dropdown_text_color=TEXT,
            text_color=TEXT,
            font=self.f_mono,
            dropdown_font=self.f_mono,
        )
        self.nro_path_combo.grid(row=2, column=0, sticky="ew")

        ctk.CTkLabel(
            c1_body,
            text="e.g. /switch/app/app.nro — leave blank to default to /hbmenu.nro",
            text_color=DIM,
            font=self.f_small,
        ).grid(row=3, column=0, sticky="w", pady=(3, 0))

        # Card 2: 2 · Switch 2 Files
        card2, _, _ = self._make_card(self.left_scroll, "2 · Switch 2 Files")
        card2.grid(row=1, column=0, sticky="ew", pady=(0, 7))

        c2_body = ctk.CTkFrame(card2, fg_color="transparent")
        c2_body.grid(row=1, column=0, sticky="ew", padx=14, pady=(1, 9))
        c2_body.columnconfigure(0, weight=1)

        self.main_pill, self.main_status = self._add_file_group(
            c2_body,
            row=0,
            label="Forwarder Loader (main)",
            var=self.main_var,
            btn_text="Browse...",
            command=self._browse_main,
            mono=True,
        )
        self.npdm_pill, self.npdm_status = self._add_file_group(
            c2_body,
            row=1,
            label="Donor Switch 2 main.npdm",
            var=self.npdm_var,
            btn_text="Browse...",
            command=self._browse_npdm,
            mono=True,
        )
        self._add_file_group(
            c2_body,
            row=2,
            label="Output .nsp",
            var=self.out_var,
            btn_text="Save As...",
            command=self._browse_out,
            default_pill="Copy to SD:/switch/seedswap/nsp/",
            mono=True,
            is_last=True,
        )

        # Card 3: 3 · Tile Details
        card3, _, _ = self._make_card(self.left_scroll, "3 · Tile Details")
        card3.grid(row=2, column=0, sticky="ew")

        c3_body = ctk.CTkFrame(card3, fg_color="transparent")
        c3_body.grid(row=1, column=0, sticky="ew", padx=14, pady=(1, 10))
        c3_body.columnconfigure(0, weight=1)

        # Row 1: Title Name (3) | Version (1)
        row1 = ctk.CTkFrame(c3_body, fg_color="transparent")
        row1.grid(row=0, column=0, sticky="ew", pady=(0, 5))
        row1.columnconfigure(0, weight=3)
        row1.columnconfigure(1, weight=1)

        name_col = ctk.CTkFrame(row1, fg_color="transparent")
        name_col.grid(row=0, column=0, sticky="ew", padx=(0, 10))
        name_col.columnconfigure(0, weight=1)
        ctk.CTkLabel(name_col, text="Title Name", text_color=MUTED, font=self.f_small).grid(
            row=0, column=0, sticky="w", pady=(0, 2)
        )
        self._make_entry(name_col, self.name_var).grid(row=1, column=0, sticky="ew")

        ver_col = ctk.CTkFrame(row1, fg_color="transparent")
        ver_col.grid(row=0, column=1, sticky="ew")
        ver_col.columnconfigure(0, weight=1)
        ctk.CTkLabel(ver_col, text="Version", text_color=MUTED, font=self.f_small).grid(
            row=0, column=0, sticky="w", pady=(0, 2)
        )
        self._make_entry(ver_col, self.version_var, mono=True).grid(row=1, column=0, sticky="ew")

        # Row 2: Publisher (2) | Title ID + Random (3)
        row2 = ctk.CTkFrame(c3_body, fg_color="transparent")
        row2.grid(row=1, column=0, sticky="ew", pady=(0, 8))
        row2.columnconfigure(0, weight=2)
        row2.columnconfigure(1, weight=3)

        pub_col = ctk.CTkFrame(row2, fg_color="transparent")
        pub_col.grid(row=0, column=0, sticky="ew", padx=(0, 10))
        pub_col.columnconfigure(0, weight=1)
        ctk.CTkLabel(
            pub_col, text="Publisher (non-empty)", text_color=MUTED, font=self.f_small
        ).grid(row=0, column=0, sticky="w", pady=(0, 2))
        self._make_entry(pub_col, self.author_var).grid(row=1, column=0, sticky="ew")

        tid_col = ctk.CTkFrame(row2, fg_color="transparent")
        tid_col.grid(row=0, column=1, sticky="ew")
        tid_col.columnconfigure(0, weight=1)
        ctk.CTkLabel(
            tid_col, text="Title ID (04...000)", text_color=MUTED, font=self.f_small
        ).grid(row=0, column=0, columnspan=2, sticky="w", pady=(0, 2))
        self._make_entry(tid_col, self.title_id_var, mono=True).grid(
            row=1, column=0, sticky="ew", padx=(0, 8)
        )
        ctk.CTkButton(
            tid_col,
            text="Random",
            command=self.on_random_title_id,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            font=self.f_bold,
            height=32,
            width=82,
            corner_radius=8,
        ).grid(row=1, column=1)

        # Collapsible Advanced Options
        self.adv_toggle_btn = ctk.CTkButton(
            c3_body,
            text="▸  Advanced Options  (arguments, exit behavior, user prompt)",
            command=self.toggle_advanced,
            fg_color=SURFACE_ALT,
            hover_color=BTN_SEC_HOVER,
            text_color=MUTED,
            font=self.f_small,
            anchor="w",
            height=30,
            corner_radius=8,
        )
        self.adv_toggle_btn.grid(row=2, column=0, sticky="ew")

        self.adv_frame = ctk.CTkFrame(
            c3_body,
            fg_color=INPUT_BG,
            corner_radius=10,
            border_width=1,
            border_color=BORDER,
        )
        self.adv_frame.grid(row=3, column=0, sticky="ew", pady=(7, 0))
        self.adv_frame.columnconfigure(0, weight=1)

        ctk.CTkLabel(
            self.adv_frame,
            text="Launch Arguments (Universal Loader only)",
            text_color=MUTED,
            font=self.f_small,
        ).grid(row=0, column=0, sticky="w", padx=12, pady=(8, 3))
        self._make_entry(self.adv_frame, self.nro_argv_var, mono=True, height=30).grid(
            row=1, column=0, sticky="ew", padx=12, pady=(0, 8)
        )

        ctk.CTkSwitch(
            self.adv_frame,
            text="Return to hbmenu on exit (Universal Loader)",
            variable=self.return_to_menu_var,
            fg_color=BTN_SEC,
            progress_color=ACCENT,
            button_color=TEXT,
            text_color=TEXT,
            font=self.f_small,
        ).grid(row=2, column=0, sticky="w", padx=12, pady=(0, 6))

        ctk.CTkSwitch(
            self.adv_frame,
            text="Skip user selection prompt (--no-user-select)",
            variable=self.no_user_select_var,
            fg_color=BTN_SEC,
            progress_color=ACCENT,
            button_color=TEXT,
            text_color=TEXT,
            font=self.f_small,
        ).grid(row=3, column=0, sticky="w", padx=12, pady=(0, 10))

        self.adv_frame.grid_remove()

        # Right Column: Fixed 352px HOME Preview & Action Dock
        dock = ctk.CTkFrame(
            parent,
            width=352,
            fg_color=SURFACE,
            corner_radius=14,
            border_width=1,
            border_color=BORDER,
        )
        dock.grid(row=0, column=1, sticky="nsew")
        dock.columnconfigure(0, weight=1)
        dock.rowconfigure(5, weight=1)

        # Mini Switch 2 HOME Preview Stage
        stage = ctk.CTkFrame(
            dock,
            fg_color="#0A0D13",
            corner_radius=14,
            border_width=1,
            border_color="#1F293B",
        )
        stage.grid(row=0, column=0, sticky="ew", padx=14, pady=(12, 8))
        stage.columnconfigure(0, weight=1)

        stage_top = ctk.CTkFrame(stage, fg_color="transparent")
        stage_top.grid(row=0, column=0, sticky="ew", padx=12, pady=(8, 4))
        stage_top.columnconfigure(0, weight=1)

        ctk.CTkLabel(
            stage_top, text="HOME PREVIEW", text_color=DIM, font=self.f_pill
        ).grid(row=0, column=0, sticky="w")

        offline_pill = ctk.CTkFrame(stage_top, fg_color=SURFACE_ALT, corner_radius=999)
        offline_pill.grid(row=0, column=1, sticky="e")
        ctk.CTkLabel(
            offline_pill, text="Offline", text_color=MUTED, font=self.f_pill, padx=8, pady=1
        ).pack()

        self.preview_title_label = ctk.CTkLabel(
            stage,
            text="Custom App",
            text_color=CYAN,
            font=self.f_preview_title,
        )
        self.preview_title_label.grid(row=1, column=0, pady=(0, 6), padx=12)

        tile_ring = ctk.CTkFrame(
            stage,
            fg_color="#0A0D13",
            corner_radius=20,
            border_width=3,
            border_color=CYAN,
            width=190,
            height=190,
        )
        tile_ring.grid(row=2, column=0)
        tile_ring.grid_propagate(False)
        tile_ring.columnconfigure(0, weight=1)
        tile_ring.rowconfigure(0, weight=1)

        self.preview_image_label = ctk.CTkLabel(
            tile_ring, text="", fg_color="transparent", cursor="hand2"
        )
        self.preview_image_label.grid(row=0, column=0)
        self.preview_image_label.bind("<Button-1>", lambda _e: self._browse_icon())
        tile_ring.bind("<Button-1>", lambda _e: self._browse_icon())

        self.preview_meta_label = ctk.CTkLabel(
            stage,
            text="v1.0.0  ·  0400F00000000000",
            text_color=MUTED,
            font=self.f_mono_small,
        )
        self.preview_meta_label.grid(row=3, column=0, pady=(6, 10), padx=12)

        # Icon Action Row
        icon_row = ctk.CTkFrame(dock, fg_color="transparent")
        icon_row.grid(row=1, column=0, sticky="ew", padx=14, pady=(0, 8))
        icon_row.columnconfigure((0, 1), weight=1)

        ctk.CTkButton(
            icon_row,
            text="Choose Icon...",
            command=self._browse_icon,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            font=self.f_ui,
            height=32,
            corner_radius=8,
        ).grid(row=0, column=0, sticky="ew", padx=(0, 4))

        ctk.CTkButton(
            icon_row,
            text="Reset Icon",
            command=self._reset_icon,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            font=self.f_ui,
            height=32,
            corner_radius=8,
        ).grid(row=0, column=1, sticky="ew", padx=(4, 0))

        # Readiness Strip
        ready_strip = ctk.CTkFrame(
            dock,
            fg_color=INPUT_BG,
            corner_radius=10,
            border_width=1,
            border_color=BORDER,
        )
        ready_strip.grid(row=2, column=0, sticky="ew", padx=14, pady=(0, 8))
        ready_strip.columnconfigure((0, 1, 2), weight=1)

        self.dot_loader_lbl = ctk.CTkLabel(
            ready_strip, text="● Loader", text_color=MUTED, font=self.f_small, pady=5
        )
        self.dot_loader_lbl.grid(row=0, column=0)
        self.dot_npdm_lbl = ctk.CTkLabel(
            ready_strip, text="● Donor NPDM", text_color=MUTED, font=self.f_small, pady=5
        )
        self.dot_npdm_lbl.grid(row=0, column=1)
        self.dot_tid_lbl = ctk.CTkLabel(
            ready_strip, text="● Title ID", text_color=SUCCESS, font=self.f_small, pady=5
        )
        self.dot_tid_lbl.grid(row=0, column=2)

        # Build & Verify CTA
        self.build_btn = ctk.CTkButton(
            dock,
            text="Build & Verify NSP",
            command=lambda: self.build_now(show_dialogs=True),
            fg_color=ACCENT,
            hover_color=ACCENT_HOVER,
            text_color="#FFFFFF",
            font=self.f_cta,
            height=42,
            corner_radius=10,
        )
        self.build_btn.grid(row=3, column=0, sticky="ew", padx=14, pady=(0, 7))

        self.open_folder_btn = ctk.CTkButton(
            dock,
            text="Open Output Folder",
            command=self._open_output_folder,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            text_color_disabled=DIM,
            font=self.f_ui,
            height=32,
            corner_radius=8,
            state="disabled",
        )
        self.open_folder_btn.grid(row=4, column=0, sticky="ew", padx=14, pady=(0, 8))

        # Compact Build Log
        log_wrap = ctk.CTkFrame(dock, fg_color="transparent")
        log_wrap.grid(row=5, column=0, sticky="nsew", padx=14, pady=(0, 12))
        log_wrap.columnconfigure(0, weight=1)
        log_wrap.rowconfigure(1, weight=1)

        log_head = ctk.CTkFrame(log_wrap, fg_color="transparent")
        log_head.grid(row=0, column=0, sticky="ew", pady=(0, 3))
        log_head.columnconfigure(0, weight=1)
        ctk.CTkLabel(log_head, text="Build Log", text_color=MUTED, font=self.f_small).grid(
            row=0, column=0, sticky="w"
        )
        ctk.CTkButton(
            log_head,
            text="Clear",
            command=self._clear_log,
            fg_color="transparent",
            hover_color=SURFACE_ALT,
            text_color=DIM,
            font=self.f_small,
            width=46,
            height=20,
            corner_radius=6,
        ).grid(row=0, column=1, sticky="e")

        self.log_text = ctk.CTkTextbox(
            log_wrap,
            fg_color=INPUT_BG,
            border_color=BORDER,
            border_width=1,
            corner_radius=10,
            text_color=TEXT,
            font=self.f_mono_small,
            wrap="word",
            height=96,
            state="disabled",
        )
        self.log_text.grid(row=1, column=0, sticky="nsew")
        self.log_text.tag_config("ok", foreground=SUCCESS)
        self.log_text.tag_config("err", foreground=ERROR)
        self.log_text.tag_config("info", foreground=TEXT)
        self.log_text.tag_config("muted", foreground=MUTED)

    def _add_file_group(
        self,
        parent: ctk.CTkFrame,
        row: int,
        label: str,
        var: tk.StringVar,
        btn_text: str,
        command,
        default_pill: str = "Required",
        mono: bool = True,
        is_last: bool = False,
    ) -> tuple[ctk.CTkFrame, ctk.CTkLabel]:
        grp = ctk.CTkFrame(parent, fg_color="transparent")
        grp.grid(row=row, column=0, sticky="ew", pady=(0, 0 if is_last else 5))
        grp.columnconfigure(0, weight=1)

        top = ctk.CTkFrame(grp, fg_color="transparent")
        top.grid(row=0, column=0, sticky="ew", pady=(0, 2))
        top.columnconfigure(0, weight=1)

        ctk.CTkLabel(top, text=label, text_color=MUTED, font=self.f_small).grid(
            row=0, column=0, sticky="w"
        )
        pill = ctk.CTkFrame(top, fg_color=SURFACE_ALT, corner_radius=999)
        pill.grid(row=0, column=1, sticky="e")
        status_lbl = ctk.CTkLabel(
            pill, text=default_pill, text_color=MUTED, font=self.f_pill, padx=8, pady=1
        )
        status_lbl.pack()

        row_box = ctk.CTkFrame(grp, fg_color="transparent")
        row_box.grid(row=1, column=0, sticky="ew")
        row_box.columnconfigure(0, weight=1)

        self._make_entry(row_box, var, mono=mono, height=32).grid(
            row=0, column=0, sticky="ew", padx=(0, 8)
        )
        ctk.CTkButton(
            row_box,
            text=btn_text,
            command=command,
            fg_color=BTN_SEC,
            hover_color=BTN_SEC_HOVER,
            text_color=TEXT,
            font=self.f_ui,
            height=32,
            width=92,
            corner_radius=8,
        ).grid(row=0, column=1)

        return pill, status_lbl

    def _build_guide_view(self, parent: ctk.CTkFrame) -> None:
        parent.columnconfigure(0, weight=1)
        parent.rowconfigure(0, weight=1)
        parent.rowconfigure(1, weight=0)

        scroll = ctk.CTkScrollableFrame(
            parent,
            fg_color="transparent",
            scrollbar_button_color=SURFACE_ALT,
            scrollbar_button_hover_color=BORDER_STRONG,
        )
        scroll.grid(row=0, column=0, sticky="nsew")
        scroll.columnconfigure(0, weight=1)

        # Card 1
        g1, _, _ = self._make_card(
            scroll,
            "1 · One-Click .nro Auto-Fill (SD Card or FTP)",
            pill_text="Recommended",
        )
        g1.grid(row=0, column=0, sticky="ew", pady=(0, 8))
        self._guide_lines(
            g1,
            [
                (
                    "Pick any .nro binary on your PC or microSD using Pick .nro File... "
                    "Title Name, Publisher, Version, and the embedded 256×256 icon fill automatically.",
                    TEXT,
                ),
                (
                    "• SD Card in PC: picking from SD:/switch/... sets the exact SD path automatically.",
                    MUTED,
                ),
                (
                    "• FTP workflow: pick the local .nro from Downloads for icon/metadata, then confirm SD Card .nro Path.",
                    MUTED,
                ),
                (
                    "• Avoid spaces in SD paths: keep folder and .nro filenames free of spaces (e.g. /switch/sphaira/sphaira.nro).",
                    MUTED,
                ),
            ],
        )

        # Card 2
        g2, _, _ = self._make_card(scroll, "2 · Required Switch 2 Files")
        g2.grid(row=1, column=0, sticky="ew", pady=(0, 8))
        self._guide_lines(
            g2,
            [
                (
                    "• Loader (main): Place loader_main from Releases next to gui.py for auto-detection (any SD path + args). "
                    "Stock SD:/kaihen/bin/game/main works for /hbmenu.nro or short root paths up to 16 chars.",
                    TEXT,
                ),
                (
                    "• Donor main.npdm: Add an official Switch 2 (04...) game/demo as a host in SeedSwap (Library → -), launch it once, "
                    "then copy SD:/switch/seedswap/hosts/<04...>/main.npdm to PC (leave codeinfo.bin on SD). Keep prod.keys at SD:/switch/prod.keys.",
                    TEXT,
                ),
            ],
        )

        # Card 3: SeedSwap v1.5.0 / v1.5.1 Storage Callout
        g3, _, _ = self._make_card(
            scroll, "3 · Installing via SeedSwap v1.5.0 / v1.5.1", pill_text="Important"
        )
        g3.grid(row=2, column=0, sticky="ew", pady=(0, 8))

        g3_wrap = ctk.CTkFrame(g3, fg_color="transparent")
        g3_wrap.grid(row=1, column=0, sticky="ew", padx=14, pady=(2, 10))
        g3_wrap.columnconfigure((0, 1), weight=1)

        ctk.CTkLabel(
            g3_wrap,
            text="Copy the built .nsp to SD:/switch/seedswap/nsp/, open SeedSwap → HOME → Add a game to home, and pick your NSP:",
            text_color=TEXT,
            font=self.f_ui,
            anchor="w",
            justify="left",
            wraplength=950,
        ).grid(row=0, column=0, columnspan=2, sticky="ew", pady=(0, 7))

        # Left subcard: microSD Express — X (Untested)
        exp_box = ctk.CTkFrame(
            g3_wrap,
            fg_color=WARN_BG,
            corner_radius=10,
            border_width=1,
            border_color="#59421B",
        )
        exp_box.grid(row=1, column=0, sticky="nsew", padx=(0, 6))
        ctk.CTkLabel(
            exp_box,
            text="microSD Express — X (Untested)",
            text_color=WARN,
            font=self.f_bold,
        ).pack(anchor="w", padx=12, pady=(8, 2))
        ctk.CTkLabel(
            exp_box,
            text="Expected to install directly via X (SD card) on Express cards, but not yet tested on real Express hardware. Use A (System memory) for the tested path.",
            text_color=TEXT,
            font=self.f_small,
            justify="left",
            wraplength=430,
        ).pack(anchor="w", padx=12, pady=(0, 8))

        # Right subcard: System Memory — A (Tested)
        std_box = ctk.CTkFrame(
            g3_wrap,
            fg_color=SUCCESS_BG,
            corner_radius=10,
            border_width=1,
            border_color="#1F4E37",
        )
        std_box.grid(row=1, column=1, sticky="nsew", padx=(6, 0))
        ctk.CTkLabel(
            std_box,
            text="System Memory — A (Tested)",
            text_color=SUCCESS,
            font=self.f_bold,
        ).pack(anchor="w", padx=12, pady=(8, 2))
        ctk.CTkLabel(
            std_box,
            text="Tested on real Switch 2 hardware (non-Express microSD). MUST press A on regular microSD cards — pressing X triggers SeedSwap's Library converter and fails with 'has no rtld, sdk'.",
            text_color=TEXT,
            font=self.f_small,
            justify="left",
            wraplength=430,
        ).pack(anchor="w", padx=12, pady=(0, 8))

        # Card 4: Safety & Important Notes
        g4, pill4, pill4_lbl = self._make_card(
            scroll,
            "4 · Safety & Important Notes",
            pill_text="Read First",
            fg_color=ALERT_SURFACE,
            border_color=ALERT_BORDER,
        )
        if pill4 and pill4_lbl:
            pill4.configure(fg_color=ERROR_BG, border_color=ALERT_BORDER)
            pill4_lbl.configure(text_color=ERROR)
        g4.grid(row=3, column=0, sticky="ew")
        self._guide_lines(
            g4,
            [
                (
                    "• KEEP CONSOLE STRICTLY OFFLINE: Unsigned HOME titles modify internal databases (ncm/ns) and trigger bans if connected online.",
                    ERROR,
                ),
                (
                    "• Post-reboot rule: After every reboot, start kaiHEN and open SeedSwap once before launching custom HOME tiles.",
                    TEXT,
                ),
                (
                    "• Clean removal: Always uninstall from SeedSwap → HOME → [Title] → Remove from home. Never share main.npdm, prod.keys, or .nsp files.",
                    MUTED,
                ),
            ],
        )

        # Footer Bar
        footer = ctk.CTkFrame(parent, fg_color="transparent")
        footer.grid(row=1, column=0, sticky="ew", pady=(8, 0))
        ctk.CTkButton(
            footer,
            text="← Back to Builder",
            command=lambda: self.switch_tab("builder"),
            fg_color=ACCENT,
            hover_color=ACCENT_HOVER,
            text_color="#FFFFFF",
            font=self.f_bold,
            height=34,
            width=154,
            corner_radius=8,
        ).pack(side="right")

    def _guide_lines(self, card: ctk.CTkFrame, lines: list[tuple[str, str]]) -> None:
        box = ctk.CTkFrame(card, fg_color="transparent")
        box.grid(row=1, column=0, sticky="ew", padx=14, pady=(2, 10))
        box.columnconfigure(0, weight=1)
        for idx, (text, color) in enumerate(lines):
            ctk.CTkLabel(
                box,
                text=text,
                text_color=color,
                font=self.f_ui,
                anchor="w",
                justify="left",
                wraplength=950,
            ).grid(row=idx, column=0, sticky="ew", pady=(0, 4 if idx < len(lines) - 1 else 0))

    def switch_tab(self, tab_name: str) -> None:
        """Switch visible workspace between 'builder' and 'guide'."""
        self._active_tab = "guide" if tab_name == "guide" else "builder"
        if self._active_tab == "guide":
            self.builder_frame.grid_remove()
            self.guide_frame.grid()
            self.nav_var.set("How to Use")
        else:
            self.guide_frame.grid_remove()
            self.builder_frame.grid()
            self.nav_var.set("Builder")

    def toggle_advanced(self) -> None:
        """Expand or collapse advanced launch arguments and flags."""
        self._advanced_open = not self._advanced_open
        if self._advanced_open:
            self.adv_frame.grid()
            self.adv_toggle_btn.configure(
                text="▾  Advanced Options  (arguments, exit behavior, user prompt)",
                text_color=TEXT,
            )
            try:
                self.root.update_idletasks()
                self.left_scroll._parent_canvas.yview_moveto(1.0)
            except Exception:
                pass
        else:
            self.adv_frame.grid_remove()
            self.adv_toggle_btn.configure(
                text="▸  Advanced Options  (arguments, exit behavior, user prompt)",
                text_color=MUTED,
            )

    def _bind_traces(self) -> None:
        self.main_var.trace_add("write", lambda *_: self._validate_main())
        self.npdm_var.trace_add("write", lambda *_: self._validate_npdm())
        self.name_var.trace_add("write", lambda *_: self._update_preview_caption())
        self.version_var.trace_add("write", lambda *_: self._update_preview_caption())
        self.title_id_var.trace_add("write", lambda *_: self._on_tid_or_ver_change())

    def _on_tid_or_ver_change(self) -> None:
        self._update_preview_caption()
        self._validate_title_id()

    def _update_preview_caption(self) -> None:
        name = self.name_var.get().strip() or "Custom App"
        ver = self.version_var.get().strip() or "1.0.0"
        tid = (self.title_id_var.get().strip() or "0400F00000000000").upper()
        self.preview_title_label.configure(text=name)
        self.preview_meta_label.configure(text=f"v{ver}  ·  {tid}")

    def _clear_log(self) -> None:
        self.log_text.configure(state="normal")
        self.log_text.delete("1.0", tk.END)
        self.log_text.configure(state="disabled")

    def _log(self, msg: str, tag: str = "info") -> None:
        self.log_text.configure(state="normal")
        self.log_text.insert(tk.END, msg + "\n", tag)
        self.log_text.see(tk.END)
        self.log_text.configure(state="disabled")

    def _set_pill(self, pill: ctk.CTkFrame | None, lbl: ctk.CTkLabel | None, text: str, fg: str, bg: str) -> None:
        if pill is None or lbl is None:
            return
        pill.configure(fg_color=bg)
        lbl.configure(text=text, text_color=fg)

    def _validate_main(self) -> None:
        raw = self.main_var.get().strip()
        if not raw:
            self._set_pill(self.main_pill, self.main_status, "Required", WARN, WARN_BG)
            if self.dot_loader_lbl:
                self.dot_loader_lbl.configure(text_color=MUTED)
            return
        p = Path(raw)
        if not p.is_file():
            self._set_pill(self.main_pill, self.main_status, "File not found", ERROR, ERROR_BG)
            if self.dot_loader_lbl:
                self.dot_loader_lbl.configure(text_color=ERROR)
            return
        try:
            info = build_nsp.inspect_nso(p.read_bytes())
        except Exception as exc:
            short = str(exc) if len(str(exc)) <= 36 else "Invalid NSO0"
            self._set_pill(self.main_pill, self.main_status, short, ERROR, ERROR_BG)
            if self.dot_loader_lbl:
                self.dot_loader_lbl.configure(text_color=ERROR)
            return

        kib = info["size"] / 1024.0
        mode = info["mode"]
        if mode == "universal":
            msg = f"Universal Loader · {kib:.1f} KiB"
        elif mode == "stock_hbloader":
            msg = f"Stock kaiHEN · {kib:.1f} KiB (<=16ch)"
        else:
            self._set_pill(
                self.main_pill, self.main_status, "Not an hbloader binary", ERROR, ERROR_BG
            )
            if self.dot_loader_lbl:
                self.dot_loader_lbl.configure(text_color=ERROR)
            return
        self._set_pill(self.main_pill, self.main_status, msg, SUCCESS, SUCCESS_BG)
        if self.dot_loader_lbl:
            self.dot_loader_lbl.configure(text_color=SUCCESS)

    def _validate_npdm(self) -> None:
        self._donor_info = None
        raw = self.npdm_var.get().strip()
        if not raw:
            self._set_pill(self.npdm_pill, self.npdm_status, "Required", WARN, WARN_BG)
            if self.dot_npdm_lbl:
                self.dot_npdm_lbl.configure(text_color=MUTED)
            return
        p = Path(raw)
        if not p.is_file():
            self._set_pill(self.npdm_pill, self.npdm_status, "File not found", ERROR, ERROR_BG)
            if self.dot_npdm_lbl:
                self.dot_npdm_lbl.configure(text_color=ERROR)
            return
        try:
            info = build_nsp.inspect_npdm(p.read_bytes())
        except Exception as exc:
            short = str(exc) if len(str(exc)) <= 36 else "Invalid Switch 2 NPDM"
            self._set_pill(self.npdm_pill, self.npdm_status, short, ERROR, ERROR_BG)
            if self.dot_npdm_lbl:
                self.dot_npdm_lbl.configure(text_color=ERROR)
            return

        self._donor_info = info
        sys_mib = info["system_resource_size"] // (1024 * 1024)
        self._set_pill(
            self.npdm_pill,
            self.npdm_status,
            f"Host {info['host_pid']:016X} · {sys_mib} MiB",
            SUCCESS,
            SUCCESS_BG,
        )
        if self.dot_npdm_lbl:
            self.dot_npdm_lbl.configure(text_color=SUCCESS)
        self._validate_title_id()

    def _validate_title_id(self) -> None:
        if self.dot_tid_lbl is None:
            return
        raw = self.title_id_var.get().strip()
        if not raw:
            self.dot_tid_lbl.configure(text_color=MUTED)
            return
        try:
            tid = build_nsp.parse_title_id(raw)
            if self._donor_info is not None:
                if tid == self._donor_info["host_pid"]:
                    self.dot_tid_lbl.configure(text_color=ERROR)
                    return
                if not (self._donor_info["pid_min"] <= tid <= self._donor_info["pid_max"]):
                    self.dot_tid_lbl.configure(text_color=ERROR)
                    return
            self.dot_tid_lbl.configure(text_color=SUCCESS)
        except Exception:
            self.dot_tid_lbl.configure(text_color=ERROR)

    def refresh_icon_preview(self) -> None:
        """Render the 256x256 icon cleanly with rounded corners in the Switch 2 HOME tile stage."""
        try:
            square_256 = build_nsp.render_icon_preview(
                icon_path=self.icon_path, icon_bytes=self.icon_bytes
            )
            rounded = _round_preview_image(square_256, target_size=178, radius=14)
            ctk_img = ctk.CTkImage(light_image=rounded, dark_image=rounded, size=(178, 178))
            self._preview_ctk_image = ctk_img
            self.preview_image_label.configure(image=ctk_img)
        except Exception as exc:
            self._log(f"Icon preview failed: {exc}", "err")

    def on_random_title_id(self) -> str:
        """Generate a valid random Switch 2 Title ID respecting the loaded donor ACID."""
        try:
            if self._donor_info is not None:
                tid = build_nsp.random_sw2_title_id(
                    exclude_pid=self._donor_info["host_pid"],
                    pid_min=self._donor_info["pid_min"],
                    pid_max=self._donor_info["pid_max"],
                )
            else:
                tid = build_nsp.random_sw2_title_id()
            self.title_id_var.set(tid.upper())
            self._log(f"Generated Title ID: {tid.upper()}", "info")
            return tid
        except Exception as exc:
            self._log(f"Random Title ID failed: {exc}", "err")
            return self.title_id_var.get()

    def load_nro_file(self, nro_path: Path) -> bool:
        """Extract metadata, icon, and suggested SD paths from a .nro binary."""
        try:
            info = build_nsp.parse_nro(nro_path)
        except Exception as exc:
            self._log(f"ERROR loading .nro: {exc}", "err")
            return False

        self.name_var.set(info["name"])
        self.author_var.set(info["author"])
        self.version_var.set(info["version"])

        suggested = list(info["suggested_paths"])
        combined = suggested + [p for p in PRESET_NRO_PATHS if p not in suggested]
        self.nro_path_combo.configure(values=combined)
        if suggested:
            self.nro_path_combo.set(suggested[0])
            self.nro_path_var.set(suggested[0])

        self.icon_path = None
        self.icon_bytes = info["icon_bytes"]
        self.refresh_icon_preview()

        out_dir = Path(self.out_var.get().strip() or ".").parent
        self.out_var.set(str(out_dir / f"{nro_path.stem}_sw2.nsp"))
        self.on_random_title_id()
        self._set_pill(
            self.nro_hint_pill,
            self.nro_hint_label,
            f"Loaded: {nro_path.name}",
            SUCCESS,
            SUCCESS_BG,
        )
        self._log(
            f"Loaded {nro_path.name}: {info['name']!r} v{info['version']} -> {self.nro_path_var.get()!r}",
            "ok",
        )
        return True

    def clear_nro(self) -> None:
        """Reset NRO forwarder path, arguments, and extracted NRO icon."""
        self.nro_path_var.set("")
        self.nro_path_combo.configure(values=PRESET_NRO_PATHS)
        self.nro_argv_var.set("")
        self.return_to_menu_var.set(False)
        self._set_pill(
            self.nro_hint_pill,
            self.nro_hint_label,
            "Auto-fills icon, title & SD path",
            MUTED,
            "transparent",
        )
        if self.icon_bytes is not None:
            self.icon_bytes = None
            self.refresh_icon_preview()
        self._log("Cleared NRO forwarder target.", "muted")

    def _pick_nro(self) -> None:
        path = filedialog.askopenfilename(
            title="Select Homebrew .nro File",
            filetypes=[("Homebrew NRO", "*.nro"), ("All files", "*.*")],
        )
        if path:
            if not self.load_nro_file(Path(path)):
                messagebox.showerror("Invalid .nro", "Selected file is not a valid NRO0 binary.")

    def _browse_main(self) -> None:
        path = filedialog.askopenfilename(
            title="Select Forwarder Loader (loader_main or kaiHEN main)"
        )
        if path:
            self.main_var.set(path)

    def _browse_npdm(self) -> None:
        path = filedialog.askopenfilename(
            title="Select Switch 2 donor main.npdm",
            filetypes=[("NPDM files", "*.npdm"), ("All files", "*.*")],
        )
        if path:
            self.npdm_var.set(path)

    def _browse_out(self) -> None:
        path = filedialog.asksaveasfilename(
            title="Save Forwarder NSP As",
            defaultextension=".nsp",
            initialfile=Path(self.out_var.get().strip() or "custom_sw2.nsp").name,
            filetypes=[("Nintendo Submission Package", "*.nsp"), ("All files", "*.*")],
        )
        if path:
            self.out_var.set(path)

    def _browse_icon(self) -> None:
        path = filedialog.askopenfilename(
            title="Choose Icon Image",
            filetypes=[
                ("Images", "*.png *.jpg *.jpeg *.webp *.bmp"),
                ("All files", "*.*"),
            ],
        )
        if path:
            self.icon_path = Path(path)
            self.icon_bytes = None
            self.refresh_icon_preview()
            self._log(f"Loaded custom icon: {self.icon_path.name}", "info")

    def _reset_icon(self) -> None:
        self.icon_path = None
        self.icon_bytes = None
        self.refresh_icon_preview()
        self._log("Reset icon to built-in default.", "muted")

    def _open_output_folder(self) -> None:
        if not self._last_output_dir or not self._last_output_dir.exists():
            return
        if sys.platform.startswith("win"):
            os.startfile(self._last_output_dir)  # type: ignore[attr-defined]
        elif sys.platform == "darwin":
            subprocess.Popen(["open", str(self._last_output_dir)])
        else:
            subprocess.Popen(["xdg-open", str(self._last_output_dir)])

    def build_now(self, show_dialogs: bool = True) -> bool:
        """Build and verify the custom .nsp package from current form values."""
        main_raw = self.main_var.get().strip()
        npdm_raw = self.npdm_var.get().strip()
        out_raw = self.out_var.get().strip()

        if not main_raw or not npdm_raw or not out_raw:
            msg = "Please select 'main', 'main.npdm', and an output .nsp path."
            self._log(f"ERROR: {msg}", "err")
            if show_dialogs:
                messagebox.showerror("Missing Inputs", msg)
            return False

        try:
            out_path = Path(out_raw)
            built = build_nsp.build_custom_nsp(
                main_path=Path(main_raw),
                npdm_path=Path(npdm_raw),
                out_path=out_path,
                name=self.name_var.get().strip(),
                author=self.author_var.get().strip(),
                version_str=self.version_var.get().strip(),
                title_id_str=self.title_id_var.get().strip(),
                icon_path=self.icon_path,
                icon_bytes=self.icon_bytes,
                nro_path=self.nro_path_var.get().strip(),
                nro_argv=self.nro_argv_var.get().strip(),
                return_to_menu=self.return_to_menu_var.get(),
                no_user_select=self.no_user_select_var.get(),
                verify=False,
            )
            summary = verify_nsp.verify_nsp(built)
        except Exception as exc:
            self._log(f"ERROR: {exc}", "err")
            if show_dialogs:
                messagebox.showerror("Build Failed", str(exc))
            return False

        self._last_output_dir = built.resolve().parent
        self.open_folder_btn.configure(state="normal")
        ok_msg = (
            f"VERIFIED OK: {built.name} ({built.stat().st_size} B) | "
            f"ID {summary['title_id']:016x} | {summary['nacp_name']!r} | "
            f"{summary['icon_dims'][0]}x{summary['icon_dims'][1]} JPEG ({summary['icon_bytes']} B)"
        )
        self._log(ok_msg, "ok")
        if show_dialogs:
            messagebox.showinfo(
                "NSP Built & Verified",
                f"Built and verified:\n{built}\n\n"
                f"Title ID: {summary['title_id']:016x}\n"
                f"Name: {summary['nacp_name']}\n"
                f"Icon: {summary['icon_dims'][0]}x{summary['icon_dims'][1]} JPEG ({summary['icon_bytes']} B)",
            )
        return True


def main() -> int:
    root = create_root()
    CustomNspApp(root)
    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
