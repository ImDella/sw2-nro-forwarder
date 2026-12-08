# Universal Forwarder Loader (`loader_main`)

This folder contains the build patch for **[ouncebrew/ounce-hbloader](https://github.com/ouncebrew/ounce-hbloader)** (`switch2/clean_main.cpp`) so `build_nsp.py` / `gui.py` can target **any `.nro` path and arguments** on the Switch 2 SD card without recompiling C++ for every app.

## How it works

1. `patch_hbloader.py` adds an aligned `SW2FWD01` `ForwarderConfig` structure in `.data`:
   - `magic[8]` (`"SW2FWD01"`)
   - `target_path[512]` (default `"sdmc:/hbmenu.nro"`)
   - `target_argv[2048]` (optional command-line arguments)
   - `return_to_menu` (`0` = exit to HOME when target NRO closes, `1` = launch `sdmc:/hbmenu.nro` on exit)
2. When `loader_main` runs, if `target_path` differs from `sdmc:/hbmenu.nro`, it boots that `.nro` directly (falling back to `sdmc:/hbmenu.nro` if loading the target `.nro` fails or if `return_to_menu == 1`).
3. `build_nsp.py` patches those `.data` bytes and updates the NSO0 header SHA-256 hash automatically per generated `.nsp`.

## Building `loader_main`

### Automatic (GitHub Actions)
Push to GitHub — `.github/workflows/build-loader.yml` builds `ounce-devkit`, compiles the patched `ounce-hbloader`, verifies `inspect_nso()["mode"] == "universal"`, and uploads **`loader_main`** as a workflow artifact (and attaches it to Releases on `v*` tags).

Place the downloaded `loader_main` next to `gui.py` and the GUI will detect it automatically.

### Manual (Linux / WSL / Docker)
```bash
git clone https://github.com/ouncebrew/ounce-devkit.git
git -C ounce-devkit checkout 707bcc9f2ce4042bd34eff03b6d3f7eb2670aa2b
docker build -t ounce-devkit ounce-devkit

git clone https://github.com/ouncebrew/ounce-hbloader.git
git -C ounce-hbloader checkout 36b31e89e72be2b22931dd9d0edf7473d6c30069
python3 loader/patch_hbloader.py ounce-hbloader/switch2/clean_main.cpp
docker run --rm -v "$PWD/ounce-hbloader:/work" -w /work ounce-devkit make -C switch2 -f Makefile.clean
cp ounce-hbloader/build/clean/main loader_main
```

> **License:** `patch_hbloader.py` is licensed under **GPL-2.0-only** ([`../LICENSE`](../LICENSE)). The compiled `loader_main` binary is built from [`ouncebrew/ounce-hbloader`](https://github.com/ouncebrew/ounce-hbloader) / [`switchbrew/nx-hbloader`](https://github.com/switchbrew/nx-hbloader) (**ISC License**, see [`LICENSE-hbloader.md`](LICENSE-hbloader.md)).
