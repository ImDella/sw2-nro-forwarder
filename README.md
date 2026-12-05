# SW2 NRO Forwarder

> [!CAUTION]
> ## EXPERIMENTAL SOFTWARE — USE AT YOUR OWN RISK
> **This project is early, experimental software built for a rapidly changing Switch 2 homebrew ecosystem (`23.0.1` / `kaiHEN` / `SeedSwap`).**
> **Potential bricks can happen.** Installing unsigned titles to the HOME menu modifies internal console databases and storage, carrying a risk of **permanent or soft console bricks, data/save loss, and Nintendo account/console bans** if the console ever connects online.
> **I take zero responsibility and provide no warranty for any bricks, bans, corrupted data, or damage to your console. Keep your console strictly offline, back up your saves, and proceed entirely at your own risk.**

Build and verify unencrypted **Switch 2 (`04...`)** custom `.nsp` forwarders for **any `.nro` homebrew app** — either **directly on your Switch 2 with `sw2-nro-forwarder.nro` (no PC needed)** or from Windows/Linux/macOS using the Desktop GUI & CLI — ready to install through **[SeedSwap v1.5.0+](https://github.com/Hinoaaaaaf212/SeedSwap)** on **kaiHEN 20261201.1**.

Instead of relying on Switch 1 (`01...`) forwarders that run inside the Switch 1 compatibility layer, this packages a Switch 2 `NSO0` loader (`loader_main` from `ounce-hbloader`) alongside a donor Switch 2 host's signed **`main.npdm`** (updating only `ACI0`'s `program_id` to your custom `04...` ID). Every launched app gets **full native Switch 2 resources** (RAM, GPU, and all 6 CPU cores) in one tap from the HOME menu.

### Highlights
- **On-Console Switch 2 App ([`sw2-nro-forwarder.nro`](nro/README.md)):** Build, SHA-256 verify, and drop forwarder `.nsp` files straight into SeedSwap's `nsp/` folder right from `hbmenu` — **no PC and no separate `loader_main` needed** (the universal loader is already built in). Auto-discovers Switch 2 (`04...`) donors from SeedSwap's `hosts/` folders with a picker if multiple donors exist, and lets you switch to kaiHEN's stock `main` anytime via **`R`**.
- **One-Click `.nro` Auto-Fill (`Pick .nro...`):** Automatically reads `ASET` metadata from any `.nro` file (Title Name, Publisher, Version, Icon) and suggests its SD path — works whether your SD card is plugged into the PC or uploaded over **FTP**.
- **Universal `.nro` Forwarder (`loader_main`) & Stock `kaiHEN` Support:** Compiles the open-source [`ounce-hbloader`](https://github.com/ouncebrew/ounce-hbloader) patched via [`loader/patch_hbloader.py`](loader/patch_hbloader.py) (`SW2FWD01`) so any SD `.nro` path and optional arguments work without recompiling C++. Also supports kaiHEN's stock `SD:/kaihen/bin/game/main` (`/hbmenu.nro` or short `<= 16`-char paths).
- **Obsidian Dark Desktop GUI (`gui.py` / `launch_gui.bat`):** Powered by CustomTkinter & Pillow with a live Switch 2 HOME tile preview, random Title ID generator inside donor ACID bounds, and a built-in **How to Use** view.

![Switch 2 HOME menu running a custom hbmenu forwarder](images/home_preview.jpg)

| Switch 2 Console App (`.nro`) | PC Builder GUI (`gui.py`) | Built-in PC Guide |
| :---: | :---: | :---: |
| ![SW2 NRO Forwarder — Switch 2 .nro](images/nro_ui.png) | ![SW2 NRO Forwarder — Builder](images/builder.png) | ![SW2 NRO Forwarder — How to Use](images/guide.png) |

> [!CAUTION]
> **Keep your console strictly OFFLINE.**
> Installing unsigned titles onto the HOME menu writes entries to system databases (`ncm` / `ns`). Nintendo bans consoles that connect online with unsigned titles or homebrew telemetry. Removing a title later does not erase internal system logs.

> [!WARNING]
> **System Memory (`A`) [Tested] vs. microSD Express (`X`) [Untested] in SeedSwap v1.5.0+:**
> - **System Memory (`A`) — Tested:** Verified working on real Switch 2 hardware (`23.0.1` / `kaiHEN 20261201.1`, non-Express microSD). Writes the small ~300 KB forwarder directly to internal storage (`BuiltInUser`). Required on regular (non-Express) microSD cards because Switch 2 leaves `NcmStorageId_SdCard` inactive without an Express card — pressing `X` on non-Express invokes SeedSwap's Library converter and fails with `has no rtld, sdk`. Always remove titles cleanly from SeedSwap's **HOME** tab.
> - **microSD Express (`X`) — Untested:** Expected to install directly onto the microSD Express card, but has not been tested on real Express hardware yet.

> [!NOTE]
> **No Nintendo files, keys, or binaries are included in this repository.**
> You supply your own Switch 2 donor `main.npdm` and your own console's `prod.keys`. Never commit `.nsp`, `.nca`, `.npdm`, `.keys`, or Switch binaries to GitHub.

---

## Requirements

### On Console (Firmware 23.0.1)
1. **`kaiHEN 20261201.1`** or newer running on your Switch 2.
2. **`SeedSwap v1.5.0`** or newer copied to `SD:/switch/seedswap.nro`.
3. Your console's **`prod.keys`** (`header_key` is needed to encrypt NCA headers during installation) at `SD:/switch/prod.keys`.
4. At least one installed **Switch 2 (`04...`)** game or demo added as a donor host in SeedSwap (`Library` → `-`). Launch that host once if SeedSwap has not stored its `main.npdm` and `codeinfo.bin` yet *(Switch 1 titles like Seedsow Lullaby will not work)*.
5. Your target `.nro` file copied onto the Switch 2 microSD card with **no spaces** in the folder or filename (e.g. `SD:/switch/sphaira/sphaira.nro` or `SD:/hbmenu.nro`).

### On PC *(optional — only needed for Desktop GUI / CLI)*
- **Python 3.10+**
- **Pillow & CustomTkinter**:
  ```bash
  pip install -r requirements.txt
  ```

---

## Usage

### Option 1: Switch 2 App (`sw2-nro-forwarder.nro` — No PC Needed)

See [`nro/README.md`](nro/README.md) for full details and source build instructions.

1. Download **`sw2-nro-forwarder.nro`** from this repository's **[Releases](https://github.com/ImDella/sw2-nro-forwarder/releases)** and copy it to `SD:/switch/sw2-nro-forwarder/sw2-nro-forwarder.nro` (or `SD:/switch/`).
   - No separate `loader_main` file is needed: the universal forwarder loader is already built into the `.nro`.
2. **Donor `main.npdm`:**
   - If you already set up an owned Switch 2 (`04...`) game as a host in SeedSwap, the app detects its `main.npdm` automatically from `SD:/switch/seedswap/hosts/` (or `SD:/seedswap/hosts/`). Otherwise, copy your Switch 2 `main.npdm` to `SD:/switch/sw2-nro-forwarder/main.npdm`.
   - If multiple Switch 2 donors are found on your SD card, a picker opens on launch so you can choose which one to use *(Switch 1 hosts are skipped automatically)*.
3. Open **SW2 NRO Forwarder** from `hbmenu`, select any `.nro` app on the left (D-Pad, Left Stick, or touch), and press **`A`** (**Build NSP**).
   - **`Y`**: generate a new random `0400F...000` Title ID
   - **`X`**: toggle **Skip User Select**
   - **`L`**: toggle **Return to `hbmenu` on exit**
   - **`R`**: choose **Donor `main.npdm`**, switch between **Embedded universal loader** and stock `SD:/kaihen/bin/game/main`, edit Name / Author / Title ID, or rescan the SD card
4. The verified `.nsp` is saved straight into SeedSwap's `nsp/` folder (`SD:/switch/seedswap/nsp/` or `SD:/seedswap/nsp/`). Install it from SeedSwap (`HOME` → `Add a game to HOME` → **`A` System Memory**).

---

### Option 2: PC Desktop GUI (`launch_gui.bat` / `gui.py`)

1. *(Only needed for `.nro` apps other than `/hbmenu.nro`)* Download **`loader_main`** from **[Releases](https://github.com/ImDella/sw2-nro-forwarder/releases)** and place it next to `gui.py` (or use `SD:/kaihen/bin/game/main` if you only want `/hbmenu.nro`).
2. Copy your Switch 2 host's `main.npdm` (`SD:/switch/seedswap/hosts/<04...>/main.npdm`) to your PC.
3. On Windows double-click **`launch_gui.bat`**, or run:
   ```bash
   python gui.py
   ```
4. Click **`Pick .nro...`** to auto-fill Name, Publisher, Version, Icon, and SD path (avoid spaces in SD folders/filenames), select your loader (`main`) and donor `main.npdm`, click **`Random`** for a `04...000` Title ID, then click **`Build & Verify NSP`**.

*(Leave `--no-user-select` unchecked for the safest default. Leave **`SD .nro Path`** empty to default to `/hbmenu.nro`.)*

---

### Option 3: Command Line (CLI)

Build directly from an `.nro` file (auto-extracts name, author, version, icon, and suggests SD path):
```bash
python build_nsp.py \
  --main loader_main \
  --npdm path/to/main.npdm \
  --from-nro path/to/sphaira.nro \
  --nro-path /switch/sphaira/sphaira.nro \
  --title-id 0400F00000001000 \
  --out sphaira_sw2.nsp
```

Example with optional arguments & return-to-`hbmenu` on exit (universal `loader_main`):
```bash
python build_nsp.py \
  --main loader_main \
  --npdm path/to/main.npdm \
  --name "Super Metroid" \
  --icon path/to/cover.png \
  --nro-path /switch/retroarch/cores/snes9x_libretro_libnx.nro \
  --nro-argv /roms/snes/super_metroid.smc \
  --return-to-menu \
  --out smetroid_sw2.nsp
```

Verify an existing `.nsp`:
```bash
python verify_nsp.py sphaira_sw2.nsp
```

Run PC test suite:
```bash
python -m unittest discover -v
```

---

## Installing on Switch 2 (SeedSwap v1.5.0+)

1. If you built on PC, copy the generated `.nsp` to `SD:/switch/seedswap/nsp/` *(if built with the Switch 2 `.nro` app, it is already saved there)*.
2. Start **`kaiHEN 20261201.1`**, hold **R** on a game to enter `hbmenu`, and open **SeedSwap**.
3. Open the **HOME** tab → **Add a game to home** → select your `.nsp`.
   - *(Optional in v1.4.0+: place a higher-res image in `SD:/switch/seedswap/icons/` and update it anytime via **HOME → [Title] → Change the icon** for a `384×384` icon.)*
4. Choose storage target:
   - Press **`A` (System memory)** — **this is the tested path** (verified on real hardware with a regular non-Express microSD card). On regular non-Express cards you **must** press `A`, because `X` triggers SeedSwap's Library converter and fails with `has no rtld, sdk`.
   - **`X` (SD card on microSD Express)** is expected to work directly without entering the Library, but is **currently untested** on real Express hardware.
   - *(First-time HOME install only: if SeedSwap installs `SD:/kaihen/plugins/seedswap-sig.nso` and asks to reboot, reboot, restart kaiHEN, open SeedSwap again, and repeat steps 3–4.)*
5. Return to **HOME** and launch your tile in one tap!

### Post-Reboot Behavior & Clean Removal
- **After every full reboot:** Start `kaiHEN` and open **SeedSwap once** before launching custom HOME titles (so SeedSwap hands `FS`'s process handle to `seedswap-sig.nso`).
- **Clean uninstall:** Open **SeedSwap → HOME → [Title] → Remove from home**. This cleanly removes the `ns` HOME record, `ncm` metadata/NCAs, name/icon cache, and SD `code_verification.bin` files.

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

- Python scripts, Desktop GUI, & C11 Switch 2 `.nro` app source (`nro/source/`): **MIT License** ([`LICENSE`](LICENSE)).
- `loader_main` binary & embedded loader inside `sw2-nro-forwarder.nro`: built from [`ouncebrew/ounce-hbloader`](https://github.com/ouncebrew/ounce-hbloader) and [`switchbrew/nx-hbloader`](https://github.com/switchbrew/nx-hbloader) (**ISC License**), linked with [`libounce`](https://github.com/ouncebrew/libounce).
- Vendored `stb_*` headers ([`nro/third_party/`](nro/third_party)): **MIT / Public Domain** ([`LICENSE-stb.txt`](nro/third_party/LICENSE-stb.txt)).
