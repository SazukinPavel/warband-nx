# Warband NX Web Installer (Beta)

> 🌐 **Live page:** **[https://sazukinpavel.github.io/warband-nx/](https://sazukinpavel.github.io/warband-nx/)**
>
> **Status: Beta.** Everything runs locally in your browser from your own Steam Linux 1.174 copy — nothing is uploaded, and no game code or prebuilt `.nro` is distributed. If you hit any issue, the Docker build in [BUILDING.md](BUILDING.md) remains the reference build.

![WarbandNX Web Installer (Beta)](media/web-installer.png)

---

## What you need

| | |
|---|---|
| Browser | Desktop **Chrome** or **Edge** (recommended) with **8+ GB free RAM** |
| Game | Mount & Blade: Warband **on Steam**, **Linux** build, version **1.174** (`mb_warband_linux`) — see [BUILDING.md §2](BUILDING.md#2-get-the-linux-version-of-the-game) |
| Mods (optional) | Any Steam Workshop mod folder (or the whole `steamapps/workshop/content/48700/` directory) |
| Time | Roughly **20–35 minutes** depending on CPU cores |

---

## How to use it

1. Open **[https://sazukinpavel.github.io/warband-nx/](https://sazukinpavel.github.io/warband-nx/)**.
2. Click **Select Game Folder** and choose your Steam Linux 1.174 `MountBlade Warband` folder. The page verifies `mb_warband_linux` (SHA-256) and checks that the required game folders are present.
3. *(Optional)* In **Modules & Mods**, click **+ Add Workshop / Mod Folder** to add a single mod folder or your entire `steamapps/workshop/content/48700/` folder, then tick the mods you want packed.
4. Click **Build for Switch**. Keep the tab open while the browser compiles shaders, packs `dataz.pack` (and any selected `mod.pack`s), lifts `mb_warband_linux`, and compiles `warband_dk.nro`.
5. When finished, either:
   - Click **Save Everything to SD Card** (Chrome/Edge on HTTPS) to write the full SD layout directly, or
   - Click **Download Build Pack (ZIP)**, extract it to the root of your SD card, and copy your game folders (`Data/`, `Modules/`, `languages/`, etc.) into `sdmc:/switch/warband/`.
6. Launch from the homebrew menu in **title mode** (hold **R** while starting any game), not from the album.

---

## How it works (and why there is no piracy)

Other Switch web installers ship a prebuilt `.nro`. For Warband NX that is not possible without distributing TaleWorlds' recompiled code. Instead, the Warband NX Web Installer runs the **entire port build pipeline inside your browser** using WebAssembly:

| Step | Browser implementation | Parity vs native `build.sh` |
|---|---|---|
| **1. Verify** | Web Crypto API (chunked SHA-256 of `mb_warband_linux`) | Exact |
| **2. Shaders** | Patched Mesa 20.1 `uam.wasm` (`1.6 MB`) | 394/394 shaders (392 game + 2 cursor), 0 errors |
| **3. Asset packs** | Pyodide + `zstandard` WASM (128 KiB frames, `packorder.txt`) | `dataz.pack` + per-mod `mod.pack`, verified by native `libzstd` |
| **4. Static lifter** | Pyodide + `capstone_x86.wasm` (Capstone 5.0.7 + GNU `libiberty` `cplus_demangle`) + `pyelftools` running `lifter/lift.py` and all 4 `tools/par/*.py` passes | **108/108 generated files: 0 bytes diff** vs native Docker |
| **5. Compile & link** | Official **devkitA64 GCC 15.2.0** (`cc1.wasm`, `cc1plus.wasm`, `-O3`, `-mtp=soft`, `PGO=use` with `pgo/profile.tar.gz`) + **GNU Binutils 2.45.1** (`as.wasm`, `ld.wasm` with devkitPro's `switch.ld` and `--nx-module-name`) | 104/105 lifted `.o` and 48/48 runtime `.text` **0 bytes diff** vs Docker `devkitpro/devkita64`; verified on real Switch (`Native` 178-troop, `DeusVult` 132-troop, `1429` 216-troop battles, clean `exit 0`) |
| **6. Package NRO** | `nacptool.wasm` + pure-JS DXT1 icon decoder (`Textures/main_menu_nord.dds` → 256×256 JPEG) + `elf2nro.wasm` | Ready-to-run `warband_dk.nro` with title, version, and icon |

The browser downloads a clean **~54 MB** toolchain bundle (`cc1`, `cc1plus`, `as`, `ld`, Switch sysroot headers/libs, runtime/lifter sources, PGO histograms, `pyelftools`) from the repository's `web-installer-toolchain-v1` release. It contains **zero bytes** of Warband code or assets.

---

## Differences from Docker `build.sh`

- **PGO (`PGO=use`)** runs in the browser just like `build.sh`.
- **LTO (`LTO=1`)** is native Docker only (cross-file LTO exceeds wasm32's 4 GB address space).
- **Mesa fallback (`warband.nro`)** is native Docker only; the web installer builds the recommended deko3d `warband_dk.nro`.
- **Speed:** ~20–35 minutes in the browser vs ~12 minutes in Docker.
