# SW2 NRO Forwarder (Switch 2 `.nro`)

Native Switch 2 homebrew application written in C11 using [`libounce`](https://github.com/ouncebrew/libounce) that builds and verifies unencrypted Switch 2 (`04...`) `.nro` forwarder `.nsp` packages directly on your console — no PC required.

> [!CAUTION]
> Experimental software for firmware `23.0.1` / `kaiHEN 20261201.1` / `SeedSwap v1.5.0+`. Keep your console strictly offline when installing unsigned HOME titles, and proceed at your own risk.

## Setup

1. Copy **`sw2-nro-forwarder.nro`** (from [Releases](https://github.com/ImDella/sw2-nro-forwarder/releases)) to:
   - `SD:/switch/sw2-nro-forwarder/sw2-nro-forwarder.nro` (or directly in `SD:/switch/`)
2. **Switch 2 Donor `main.npdm`:**
   - **Automatic from SeedSwap:** if you have already added any Switch 2 (`04...`) title you own as a host in SeedSwap, this app scans `SD:/switch/seedswap/hosts/` (and `SD:/seedswap/hosts/`) automatically, reads the title name from `host.ini`, and filters out Switch 1 RSA-2048 hosts (like Seedsow Lullaby).
   - **Manual placement:** alternatively, place your Switch 2 RSA-3072 `main.npdm` at `SD:/switch/sw2-nro-forwarder/main.npdm` (or `SD:/switch/` / SD root).
   - If multiple Switch 2 donors are detected on your SD card, a picker modal opens at startup so you can choose which one to use.
3. **No `loader_main` download needed:** the universal forwarder (`SW2FWD01`) is already embedded inside `sw2-nro-forwarder.nro`. If `SD:/kaihen/bin/game/main` is present on your card, you can also toggle between the embedded universal loader and kaiHEN's stock loader from the **`R`** menu.

## Controls

| Input | Action |
|---|---|
| **D-Pad / Left Stick / Touch** | Select target `.nro` app (`SD:/hbmenu.nro` & `SD:/switch/**/*.nro`) |
| **A** | Build & verify `.nsp` into SeedSwap's `nsp/` folder |
| **Y** | Generate a new random `0400F...000` Title ID (within donor ACID bounds) |
| **X** | Toggle **Skip User Select** |
| **L** | Toggle **Return to `hbmenu` on exit** |
| **R** | Pick donor `main.npdm`, switch loader, edit Name / Author / Title ID (`swkbd`), or rescan SD |
| **+** | Exit |

After building, open **SeedSwap → HOME → Add a game to HOME** and press **`A` (System Memory)** to install (`X` on microSD Express is currently untested; regular non-Express microSD cards are not supported by Switch 2 HOME installs).

## Building from Source

Requires the Switch 2 toolchain ([`ounce-devkit`](https://github.com/ouncebrew/ounce-devkit)) and a compiled [`loader_main`](../loader/README.md) placed next to `nro/` (or passed via `LOADER_MAIN=...`):

```bash
# Option A: inside ounce-devkit Docker
python3 nro/tools/embed_bin.py loader_main nro/build/embedded_loader.c nro/build/embedded_loader.h EMBEDDED_LOADER_MAIN
docker run --rm -v "$PWD:/work" -w /work ounce-devkit make -C nro SKIP_EMBED=1

# Option B: local devkitPro + libounce environment
make -C nro
```

Run host unit tests (also cross-checks built `.nsp` files with Python `verify_nsp.py`):

```bash
gcc -std=c11 -O2 -Wall -Wextra -Werror -Inro/source -Inro/third_party -Inro/build \
  nro/source/sha256.c nro/source/lz4_min.c nro/source/nsp_core.c nro/source/nro_scan.c \
  nro/build/embedded_loader.c nro/tests/test_nsp_core.c \
  <(echo '#include "stb_impl.c"') -lm
```
