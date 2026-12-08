# SW2 NRO Forwarder

> [!CAUTION]
> ## EXPERIMENTAL SOFTWARE — USE AT YOUR OWN RISK
> **This project is early, experimental software built for a rapidly changing Switch 2 homebrew ecosystem (`23.0.1` / `kaiHEN` / `SeedSwap`).**
> **Potential bricks can happen.** Installing unsigned titles to the HOME menu modifies internal console databases and storage, carrying a risk of **permanent or soft console bricks, data/save loss, and Nintendo account/console bans** if the console ever connects online.
> **I take zero responsibility and provide no warranty for any bricks, bans, corrupted data, or damage to your console. Keep your console strictly offline, back up your saves, and proceed entirely at your own risk.**

Build and verify unencrypted **Switch 2 (`04...`)** custom `.nsp` forwarders for **any `.nro` homebrew app** directly on your console with **`sw2-nro-forwarder.nro` (no PC needed)**, or optionally on Windows/Linux/macOS using the Desktop GUI & CLI — ready to install through **[SeedSwap v1.5.0+](https://github.com/Hinoaaaaaf212/SeedSwap)** on **kaiHEN 20261201.1**.

Instead of Switch 1 (`01...`) forwarders that run inside the Switch 1 compatibility layer, this packages a Switch 2 `NSO0` loader (`loader_main` from `ounce-hbloader`) alongside your donor Switch 2 host's signed **`main.npdm`** (updating only `ACI0`'s `program_id` to your custom `04...` ID), giving launched homebrew **full native Switch 2 RAM, GPU, and all 6 CPU cores** from HOME.

| Switch 2 App (`sw2-nro-forwarder.nro`) | Result on Switch 2 HOME |
| :---: | :---: |
| ![SW2 NRO Forwarder — Switch 2 .nro](images/nro_ui.jpg) | ![Switch 2 HOME menu running a custom hbmenu forwarder](images/home_preview.jpg) |

---

## Quick Start: Switch 2 App (`sw2-nro-forwarder.nro`) — Recommended (No PC Needed)

> [!TIP]
> **Easiest setup — everything runs directly on your Switch 2.**
> Download **`sw2-nro-forwarder.nro`** from the **[Latest Release](https://github.com/ImDella/sw2-nro-forwarder/releases/latest)**. You do **not** need to download `loader_main` separately: the universal forwarder loader is already embedded inside `.nro`, and Switch 2 (`04...`) donor `main.npdm` files are detected automatically from SeedSwap's `hosts/` folders.

### Console Requirements (Firmware 23.0.1)
1. **`kaiHEN 20261201.1`** or newer running on your Switch 2.
2. **`SeedSwap v1.5.0+`** at `SD:/switch/seedswap.nro` and your console's **`prod.keys`** at `SD:/switch/prod.keys`.
3. At least one installed **Switch 2 (`04...`)** game or demo added as a donor host in SeedSwap (`Library` → `-`, launched once so SeedSwap stores its `main.npdm` and `codeinfo.bin`). *(Switch 1 titles such as Seedsow Lullaby will not work — Switch 2 RSA-3072 `main.npdm` is required.)*
4. Target `.nro` files on your SD card with **no spaces** in folders or filenames (e.g. `SD:/hbmenu.nro`, `SD:/switch/Checkpoint/Checkpoint.nro`).

### On-Console Steps
1. Copy **`sw2-nro-forwarder.nro`** to `SD:/switch/sw2-nro-forwarder/sw2-nro-forwarder.nro` (or directly in `SD:/switch/`).
   - *(Optional)* If you are not using a SeedSwap host folder, place your Switch 2 donor `main.npdm` at `SD:/switch/sw2-nro-forwarder/main.npdm`.
2. Start **`kaiHEN 20261201.1`**, hold **R** on a game to open `hbmenu`, and launch **SW2 NRO Forwarder**.
   - If more than one valid Switch 2 donor `main.npdm` is found on your SD card, a picker opens on launch so you can choose which one to use *(Switch 1 hosts are skipped automatically)*.
3. Select any `.nro` app from the left list (D-Pad, Left Stick, or touch) — title name, author, version, and `256×256` icon load automatically.
4. Press **`A`** (**Build NSP**). The app builds the `.nsp`, verifies every SHA-256 / IVFC / NSO0 hash, and saves it straight to SeedSwap's `nsp/` folder (`SD:/switch/seedswap/nsp/` or `SD:/seedswap/nsp/`).
5. Open **SeedSwap → HOME → Add a game to HOME**, select the generated `.nsp`, and press **`A` (System Memory)** to install *(first-time HOME install only: if SeedSwap installs `seedswap-sig.nso` and asks to reboot, reboot, restart kaiHEN, open SeedSwap again, and repeat)*.

### Controls (`sw2-nro-forwarder.nro`)

| Input | Action |
|---|---|
| **D-Pad / Left Stick / Touch** | Browse `.nro` apps (`SD:/hbmenu.nro` & `SD:/switch/**/*.nro`) |
| **A** | Build & verify `.nsp` directly into SeedSwap's `nsp/` folder |
| **Y** | Generate a new random `0400F...000` Title ID (within donor ACID bounds) |
| **X** | Toggle **Skip User Select** |
| **L** | Toggle **Return to `hbmenu` on exit** |
| **R** | Pick **Donor `main.npdm`**, switch between **Embedded universal loader** and stock `SD:/kaihen/bin/game/main`, edit Name / Author / Title ID, or rescan SD |
| **+** | Exit |

See [`nro/README.md`](nro/README.md) for source build instructions (`make -C nro`).

---

## Important Warnings & Console Notes

> [!CAUTION]
> **Keep your console strictly OFFLINE.**
> Installing unsigned titles onto the HOME menu writes entries to system databases (`ncm` / `ns`). Nintendo bans consoles that connect online with unsigned titles or homebrew telemetry. Removing a title later does not erase internal system logs.

> [!WARNING]
> **System Memory (`A`) [Tested] vs. microSD Express (`X`) [Untested] in SeedSwap v1.5.0+:**
> - **System Memory (`A`) — Tested:** Verified working on real Switch 2 hardware (`23.0.1` / `kaiHEN 20261201.1`, non-Express microSD). Writes the small ~300 KB forwarder directly to internal storage (`BuiltInUser`). Required on regular (non-Express) microSD cards because Switch 2 leaves `NcmStorageId_SdCard` inactive without an Express card — pressing `X` on non-Express invokes SeedSwap's Library converter and fails with `has no rtld, sdk`.
> - **microSD Express (`X`) — Untested:** Expected to install directly onto the microSD Express card, but has not been tested on real Express hardware yet.

> [!NOTE]
> **No Nintendo files, keys, or binaries are included in this repository.**
> You supply your own Switch 2 donor `main.npdm` and your own console's `prod.keys`. Never commit `.nsp`, `.nca`, `.npdm`, `.keys`, or Switch binaries to GitHub.

### Post-Reboot Behavior & Clean Removal
- **After every full reboot:** Start `kaiHEN` and open **SeedSwap once** before launching custom HOME titles (so SeedSwap hands `FS`'s process handle to `seedswap-sig.nso`).
- **Clean uninstall:** Open **SeedSwap → HOME → [Title] → Remove from home**. This cleanly removes the `ns` HOME record, `ncm` metadata/NCAs, name/icon cache, and SD `code_verification.bin` files.

---

## Alternative: PC Desktop GUI & CLI (Optional)

Useful when you want a **custom PNG/JPG cover icon** instead of the icon inside the `.nro`, **custom CLI launch arguments** (`--nro-argv`), or scripted batch builds on Windows, Linux, or macOS.

| PC Builder (`gui.py`) | Built-in PC Guide |
| :---: | :---: |
| ![SW2 NRO Forwarder — Builder](images/builder.png) | ![SW2 NRO Forwarder — How to Use](images/guide.png) |

### Setup (Python 3.10+)
1. Install dependencies:
   ```bash
   pip install -r requirements.txt
   ```
2. **`loader_main` *(only needed for `.nro` apps other than `/hbmenu.nro` on PC)*:**
   - Download **`loader_main`** from **[Releases](https://github.com/ImDella/sw2-nro-forwarder/releases/latest)** and place it next to `gui.py` (auto-detected) if forwarding apps like Sphaira, Checkpoint, RetroArch, etc. *(or build it yourself via [`loader/README.md`](loader/README.md))*.
   - If you **only** want `/hbmenu.nro` (or short `<= 16`-char root paths), kaiHEN's stock `SD:/kaihen/bin/game/main` works directly without `loader_main`.
3. Copy your Switch 2 donor `main.npdm` (`SD:/switch/seedswap/hosts/<04...>/main.npdm`) to your PC *(keep `codeinfo.bin` inside the host folder on your microSD — SeedSwap needs it during installation)*.

### Desktop GUI (`launch_gui.bat` / `gui.py`)
On Windows double-click **`launch_gui.bat`**, or run:
```bash
python gui.py
```
1. Click **`Pick .nro...`** to auto-fill Name, Publisher, Version, Icon, and suggested SD path (works with your SD card or FTP downloads; avoid spaces in SD folders/filenames).
2. Select your **`Forwarder Loader (main)`** (`loader_main` auto-fills if present next to `gui.py`) and your Switch 2 donor **`main.npdm`**.
3. Click **`Random`** for a unique `04...000` Title ID (within donor ACID bounds), optionally click **`Choose Icon...`**, then click **`Build & Verify NSP`** and copy the output `.nsp` to `SD:/switch/seedswap/nsp/`.

### Command Line (CLI)
```bash
# Auto-extract metadata/icon from an .nro and suggest SD path
python build_nsp.py \
  --main loader_main \
  --npdm path/to/main.npdm \
  --from-nro path/to/sphaira.nro \
  --nro-path /switch/sphaira/sphaira.nro \
  --title-id 0400F00000001000 \
  --out sphaira_sw2.nsp

# Custom icon, launch arguments, and return-to-hbmenu on exit (universal loader_main)
python build_nsp.py \
  --main loader_main \
  --npdm path/to/main.npdm \
  --name "Super Metroid" \
  --icon path/to/cover.png \
  --nro-path /switch/retroarch/cores/snes9x_libretro_libnx.nro \
  --nro-argv /roms/snes/super_metroid.smc \
  --return-to-menu \
  --out smetroid_sw2.nsp

# Verify an existing .nsp / Run test suite
python verify_nsp.py sphaira_sw2.nsp
python -m unittest discover -v
```

---

## How It Works

Each generated `.nsp` follows the unencrypted 3-NCA layout supported by SeedSwap's `nupkg.c` / `home.c`:
1. **Program NCA (`04...000`):** ExeFS (`PFS0`) containing `main` (either `loader_main` patched in `.data` with your `SW2FWD01` target `.nro` path/args, or stock `ounce-hbloader`) + your donor Switch 2 host's `main.npdm` with only `ACI0`'s `program_id` changed to match the chosen Title ID (keeping the signed RSA-3072 `ACID`, permissions, and resource limits intact for `find_donor`), plus a minimal 6-level IVFC placeholder RomFS.
2. **Control NCA:** 6-level IVFC RomFS containing a `0x4000`-byte `control.nacp` (custom title name, non-empty publisher, `VideoCapture = 2`, valid save/cache allocation) and a `256×256` baseline non-progressive RGB JPEG icon (`icon_AmericanEnglish.dat`).
3. **Meta NCA:** `Application_<title_id>.cnmt` linking both Program and Control NCAs as a Switch 2 application (`04...`).

---

## Credits

- **ouncebrew** — [kaiHEN](https://github.com/ouncebrew/kaihen), [libounce](https://github.com/ouncebrew/libounce), [ounce-hbloader](https://github.com/ouncebrew/ounce-hbloader), & [ounce-devkit](https://github.com/ouncebrew/ounce-devkit)
- **Hinoaaaaaf212** — [SeedSwap](https://github.com/Hinoaaaaaf212/SeedSwap)
- **switchbrew** — [nx-hbloader](https://github.com/switchbrew/nx-hbloader) & Switchbrew Wiki (Switch binary format documentation)
- **nothings** — [stb single-file libraries](https://github.com/nothings/stb) (`stb_image.h`, `stb_image_write.h`, `stb_truetype.h`)

## License

Copyright (c) 2026 ImDella

- Python scripts, Desktop GUI, & C11 Switch 2 `.nro` app source (`nro/source/`): **GNU General Public License v2.0 only (`GPL-2.0-only`)** ([`LICENSE`](LICENSE)).
- `loader_main` binary & embedded loader inside `sw2-nro-forwarder.nro`: built from [`ouncebrew/ounce-hbloader`](https://github.com/ouncebrew/ounce-hbloader) and [`switchbrew/nx-hbloader`](https://github.com/switchbrew/nx-hbloader) (**ISC License**, see [`loader/LICENSE-hbloader.md`](loader/LICENSE-hbloader.md)), linked with [`libounce`](https://github.com/ouncebrew/libounce) (**ISC License**).
- Vendored `stb_*` headers ([`nro/third_party/`](nro/third_party)): **MIT / Public Domain** ([`LICENSE-stb.txt`](nro/third_party/LICENSE-stb.txt)).
