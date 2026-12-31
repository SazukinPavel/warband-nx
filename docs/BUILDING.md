# Building Warband NX

> 🌐 **Prefer not to install Docker?** Try the **[Web Installer (Beta)](https://sazukinpavel.github.io/warband-nx/)** — it runs the same devkitA64 GCC 15.2.0 build locally in your browser ([guide & how it works](WEB_INSTALLER.md)). Docker `./build.sh` below remains the reference build (faster and includes `LTO=1`).

**You want to play a mod?** Do sections 1 to 4 here, then go on with **[MODS.md](MODS.md)**.

This guide turns your own copy of Mount & Blade: Warband into a Switch homebrew app. Nothing from the game is downloaded from this repository: the recompiled code, shaders and data packs are all generated on your computer from your files.

Time needed: about 30–45 minutes, most of it downloads. The build itself takes ~12 minutes on an 8-core PC.

---

## 1. What you need

| | |
|---|---|
| Switch | Any model running [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) custom firmware, ~2 GB free on the SD card (~1.2 GB without HD textures), and 0.6 to 4 GB for each mod |
| Game | Mount & Blade: Warband **on Steam**, **Linux** build, version **1.174** |
| PC | Linux, or Windows 10/11 with WSL2; ~8 GB free disk space (about 3.5 GB of it for the Docker images), and more for mods |
| Software | [Docker](https://docs.docker.com/get-docker/), `git`, `bash`; internet access during the first build (Docker images and the uam sources). `docker run hello-world` must work without `sudo` |

The Windows (`mb_warband.exe`) and GOG versions will **not** work: the recompiler is built around the exact Linux 1.174 binary and checks its hash before doing anything.

## 2. Get the Linux version of the game

**On Linux with Steam:** the game folder is usually `~/.steam/steam/steamapps/common/MountBlade Warband`. Make sure the folder contains `mb_warband_linux`. If you see `mb_warband.exe` instead, Steam gave you the Windows version for Proton: in the game's *Properties → Compatibility* turn off the forced compatibility tool and let Steam download the game again.

**On Windows:** do everything in a WSL2 terminal (Ubuntu, for example) with Docker Desktop's WSL integration turned on. We have not tested this way ourselves.

**On Windows or macOS** use [SteamCMD](https://developer.valvesoftware.com/wiki/SteamCMD) to download the Linux build with your own account:

```sh
steamcmd +@sSteamCmdForcePlatformType linux +force_install_dir ./warband_linux \
         +login YOUR_STEAM_LOGIN +app_update 48700 validate +quit
```

Either way, you end up with a folder (called `WARBAND_DIR` below) that contains `mb_warband_linux`, `Data/`, `Modules/`, `Textures/`, `TexturesHD/`, `Sounds/`, `music/`, `languages/` and so on.

## 3. Get the source

```sh
git clone https://github.com/SazukinPavel/warband-nx.git
cd warband-nx
```

## 4. Build

```sh
./build.sh /path/to/WARBAND_DIR
```

The script needs only Docker: it builds a small tools image (Python, Capstone, pyelftools, zstd, meson) and uses the official `devkitpro/devkita64` image (pinned to the exact version of the release build) for the Switch code, so you do not need to install the Switch toolchain yourself. It goes through these steps:

| Step | What happens | Takes |
|---|---|---|
| Check | Verifies that `mb_warband_linux` is the supported 1.174 build (SHA-256) | seconds |
| 1 Lift | The recompiler turns the 15,281 functions of `mb_warband_linux` into C code (`out/work/gen/`) | ~2.5 min |
| 2 uam | Builds our patched uam (deko3d shader compiler on the Mesa 20.1 code generator) | ~1 min, once |
| 3 Shaders | Converts the game's `GLShadersOptimized` (196 programs) to deko3d binaries | seconds |
| 4 Packs | `dataz.pack` (textures, models and sounds, zstd, in the order the game reads them), `dksh.pack` (shaders), `glsl.pack` (Mesa shaders) | ~1 min |
| 5 Compile | `warband_dk.nro` (deko3d, ~3.5 min: -O3, LTO and the PGO profile we recorded on a console, see below) and `warband.nro` (Mesa/OpenGL fallback, ~3 min) | ~7 min |
| 6 SD | Lays out `out/sd/` exactly like the SD card, including the game files the port needs | seconds |

Each step is skipped while its output is there and its sources have not changed; delete `out/work/<step>.done` to redo one.

Options:

| Option | Effect |
|---|---|
| `--no-mesa` | Build only the deko3d version (recommended for most people) |
| `--no-hd` | Leave out HD textures (saves ~0.6 GB on the card) |
| `--jobs N` | Parallel compile jobs (default: number of CPU cores) |
| `--out DIR` | Work and output folder (default: `./out`) |
| `--no-pgo` | Build without the PGO profile (only useful after you changed the code; ~7–9% slower in big battles) |
| `--pgo-use DIR` | Use a PGO profile you recorded yourself instead of ours (see below) |
| `--pgo-gen` | Build a profile-recording version instead (see below) |

> 📖 **The game is built. Want to play mods? Prepare them now, one command each: [MODS.md](MODS.md).** They land in `out/sd/` too, so you copy everything to the card once.

## 5. Copy to the SD card

Copy the contents of `out/sd/` to the root of the SD card. That is everything: the build already put a copy of the game files the port needs into `out/sd/switch/warband/` (everything from `WARBAND_DIR` except the Linux libraries, launch scripts and Steam files). `out/` stays on your PC; never share it.

The card should look like this:

```
sdmc:/switch/warband_dk.nro      the game (deko3d)
sdmc:/switch/warband.nro         optional Mesa/OpenGL fallback
sdmc:/switch/warband/            the game folder
    mb_warband_linux, Data/, Modules/, languages/, music/, CommonRes/, Textures/, Sounds/, ...
    dataz.pack                   packed textures, models and sounds
    dksh.pack                    deko3d shaders
    dkshaders/programs.bin       the shader table
    glsl.pack                    shaders for the Mesa build
    TexturesHD/                  HD textures (the launcher can turn them off)
    controls/                    your own Steam .vdf layouts (optional)
```

`Textures/`, `CommonRes/` and `Sounds/` are also inside `dataz.pack`; the game reads them from the pack, but the release was tested with the folders present, so the build keeps them.

The first time, the game creates `mopp/` (a collision cache that makes later loads faster), `home/.mbwarband/` (saves and settings) and a log file.

You can copy files with an SD card reader, or over FTP/MTP with a homebrew tool such as DBI or ftpd.

## 6. Run

1. Hold **R** and launch any game, to open the homebrew menu in **title mode**. The album (applet mode) does not have enough memory for Warband.
2. Pick **Mount & Blade: Warband**.
3. The launcher opens. Choose your graphics and controls, then press **+** to play.

## 7. Mods

> 📖 **Step by step, with an example: [MODS.md](MODS.md)**

```sh
./mod.sh "/path/to/steamapps/workshop/content/48700/875202420" Pendor
```

This puts the mod, ready for the console, into `out/sd/switch/warband/Modules/Pendor/`. Copy that folder to `/switch/warband/Modules/` on the card and choose **Module: Pendor** in the launcher (d-pad up / down on its first screen).

## 8. Updating from an older version

```sh
git pull
./build.sh /path/to/WARBAND_DIR
```

The script makes again whatever is out of date, also when `out/` is still from the first release. Then copy `out/sd/` over the files on the card. Your saves (`home/`), settings (`controls.txt`), layouts (`controls/`) and mods on the card stay as they are: `out/sd/` does not contain them.

## Troubleshooting

| Symptom | Fix |
|---|---|
| "mb_warband_linux is not the 1.174 Linux build" during build | Only the Steam Linux 1.174 build works. Run Steam's "Verify integrity of game files". |
| `permission denied` from Docker | Your user may not use Docker: `sudo usermod -aG docker $USER`, then log out and in again. |
| `no space left on device` | Free some space and run the same command again; finished steps are skipped. |
| Build stops at step 2 with a network error | uam's sources are cloned from GitHub; run `./build.sh` again (finished steps are skipped). |
| Black screen or instant exit on start | You launched from the album. Hold R on a game instead. |
| The game does not find its files | The game folder must be exactly `sdmc:/switch/warband/` and contain `mb_warband_linux`. |
| Missing textures or sounds | Re-copy `dataz.pack`; the transfer may have been cut short. |
| Something about a mod | See [MODS.md](MODS.md#when-something-goes-wrong). |
| It is slow in some place | Make an empty folder `sdmc:/switch/warband/play`: the game then keeps a journal of each session there (FPS every second, what the game was doing). Send it with your issue, and delete the folder when you no longer need it. |
| Crash or something odd | Send `sdmc:/switch/warband/wn_log_dk.txt` with your issue. |

---

## For developers

### Building step by step

`build.sh` is a thin wrapper. These are the commands it runs (the Python steps inside the `warband-nx-tools` image built from `tools/docker/Dockerfile`; on your own machine you need Python 3 with `capstone` 5.x and `pyelftools`):

```sh
# 1. Lift
python3 lifter/lift.py WARBAND_DIR/mb_warband_linux out/work      # -> out/work/gen/
python3 tools/par/fbpar.py out/work/gen      # hooks + out/work/gen/wn_fb_body.inc (generated, never in git)
python3 tools/par/scenetick.py out/work/gen  # data of the next entities fetched ahead
python3 tools/par/sforward.py out/work/gen dfb900 e15690   # numbers stored one by one and read back in pairs
python3 tools/par/skelahead.py out/work/gen  # the next bones fetched ahead

# 2. Shader compiler (uam 1.1.0 + tools/uam/uam-mesa20.1.patch; build.sh does the same steps inline)
tools/uam/build.sh out/work/uam              # -> out/work/uam/build/uam

# 3. Shaders
python3 tools/dk/game_programs.py WARBAND_DIR out/work/progs
WN_UAM_BIN=out/work/uam/build/uam python3 tools/dk/glsl2dk.py --water-smooth out/work/progs out/work/dkshaders

# 4. Packs
python3 tools/nxpack.py WARBAND_DIR out/work dksh.pack glsl.pack
WN_PACK_HD=1 python3 tools/nxpackz.py WARBAND_DIR out/work/dataz.pack 128 tools/pack/packorder.txt

# 5. Compile (inside devkitpro/devkita64)
docker run --rm -u $(id -u):$(id -g) -e HOME=/tmp -v $PWD:$PWD -w $PWD devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282 \
  make -f build/Makefile.nx -j$(nproc) GEN=$PWD/out/work/gen DKGL=1 PAR_SKEL=1 PAR_RENDER=1 PAR_FB=1 \
       MOPP_CACHE=1 FASTALLOC=1 LTO=1 PGO=use FINAL=1 OUT=$PWD/out/work/nxdk-use GENOUT=$PWD/out/work/nxdk-use/gen
# (PGO=use: first unpack pgo/profile.tar.gz into out/work/nxdk-use/gen/, next to the objects)
# the Mesa build: the same without DKGL, PAR_*, LTO, with OUT=$PWD/out/work/nx GENOUT=$PWD/out/work/nx/gen
```

### Profile-guided optimization (PGO)

The deko3d build is compiled with **profile-guided optimization**: GCC lays out and inlines the code using a profile of which parts of the game run most, recorded on a real Switch. The profile of the release build is in [`pgo/profile.tar.gz`](../pgo/README.md) (execution counters only, no code or game data), and `build.sh` uses it by default, so your `warband_dk.nro` is as fast as the measured release build (+7–9% in big battles compared with a build without it). `build.sh` pins the exact devkitA64 Docker image the profile was made with, because a profile only fits the same compiler.

If you change the code, the profile still applies wherever the code is unchanged. To record a profile of your own:

1. Build with `./build.sh WARBAND_DIR --pgo-gen`. This `warband_dk.nro` records a profile and runs slowly.
2. Put a file `sdmc:/switch/warband/bench_dk.cfg` containing `armies=60,100;warmup=10;seconds=40` on the card and start the game once. The built-in benchmark plays the battles and writes the `.gcda` profile files to `sdmc:/switch/warband/pgo/` at its end.
3. Copy that `pgo/` folder to your PC and rebuild with `./build.sh WARBAND_DIR --pgo-use PROFILE_DIR`, where `PROFILE_DIR` is the folder with the `.gcda` files.

### Testing on the PC

The port also builds for x86-64 Linux (`build/Makefile`) and AArch64 Linux under QEMU (`tools/a64/`), with a deko3d mock that checks GPU hazards (`tools/dk/mock/`), a GL trace recorder and replayer (`tools/gltrace/`), and a differential tester that compares recompiled functions against the original binary (`runtime/wn_diff.c`). See [TECHNICAL.md](TECHNICAL.md).

### Building without our profile, or with your own

- `./build.sh WARBAND_DIR --no-pgo` builds without any profile. Everything works the same, but big battles run ~7–9% slower. Use it only if the profile gets in your way, for example while you change the code a lot.
- To get the PGO speed back after changing the code, record your own profile: build with `--pgo-gen`, run the benchmark on the console once (see [Profile-guided optimization](#profile-guided-optimization-pgo) above), copy `sdmc:/switch/warband/pgo/` to your PC and build with `--pgo-use PROFILE_DIR`.
