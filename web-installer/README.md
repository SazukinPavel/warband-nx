# WarbandNX Web Installer (100% In-Browser WASM — Zero Piracy)

for [SazukinPavel/warband-nx#3](https://github.com/SazukinPavel/warband-nx/issues/3).

- Contains **zero** prebuilt `.nro` binaries and **zero** Warband game files.
- **Every single step** (`verify → lift → shaders → dataz.pack / mod.pack → compile 153 files → ld.lld → elf2nro.wasm → warband_dk.nro`) runs **100% inside the user's browser** with **zero Docker, zero server compile, zero `gcc`**.

## End-to-End Measured Results (Real `~/warband_linux`, Steam Linux 1.174)

| Step | Result in Chromium | Verification |
|---|---|---|
| **Verify & SHA-256** (`mb_warband_linux`, 27 MB) | Web Crypto (pure-JS chunked fallback on plain HTTP LAN) | Verified on `127.0.0.1` and HTTPS/HTTP |
| **Shaders** (`dksh.pack`, `programs.bin`, `glsl.pack`) | **7.8 s** (`lib/shaders.js` + `wasm/uam.wasm`, 1.6 MB, exact Mesa 20.1 patch) | 392/392 compiled, 0 failed. `programs.bin` & `glsl.pack` byte-for-byte; `dksh.pack` exact 958,452 B (388/392 exact, 4×1 B scheduler) |
| **Asset pack** (`dataz.pack`, WNPZ zstd lvl 19) | Pyodide `zstandard` WASM (**2.59 s** load, **3.93 MB/s** 1 thread) | 17/17 real files verified byte-for-byte by native `libzstd.so.1` |
| **Mods** (`mod.pack` + `--only-new` shader merge) | `buildModPackInBrowser()` (WNPZ lvl 15, `:module.ini`, load order) + `mergeModShadersOnlyNew()` | Verified in Chromium E2E |
| **FULL `warband_dk.nro` in Chromium UI** (`lift_worker.js` → 4× `nro_worker.js` → `ld.lld` → `elf2nro.wasm`) | **1,042.0 s (17m 22s)** total (lift 416.4 s + 153 compiles + link + NRO) | **153/153 OK, 0 failed** → **`23.63 MB` (`NRO0`)**, valid `MOD0` at `0xf0`. TLS audit: **2,106** inline Switch TLS reads patched, **`223` == `223`** `libnx` reads; `PT_TLS Align=0x40`, `.tdata ALIGN(64)` |
| **Switch Hardware Tour (`Warband [TLSFIX]`)** | `main menu: 29.0 s` (`ready: 19.0 s`), `end: 39.5 s`, peak `1000 MB`, **`exit 0`** | `01_menu_early.pam` & `02_menu_after.pam`: `1280x720`, **`mean=0.3745`** (no black screen, no crash) |
| **Node.js vs Chromium 0-byte Parity (`determinism_test.py`)** | `153` objects, `ld.lld`, `nacptool.wasm`, `elf2nro.wasm` | **EXACT MATCH (0 B diff)** on `.cc`, `.c` (TLS), `.S`, lifted `gen/fn_000.c`, `warband_dk.elf` (`2be130dd...`), and `warband_dk.nro` (`117e61e1...`) |

## Clean Toolchain Bundle (0 bytes game code, 69 MB total)

Prepared by `bash web-installer/prepare_toolchain.sh` (gitignored in `web-installer/toolchain/`):
- `llvm.js` (158 KB) + `llvm.wasm.gz` (37 MB) — `p2r3/convert` AArch64 Clang/Clang++ 23.1.2 + `ld.lld`
- `nx-sysroot.tar.gz` (31 MB) — clean Switch headers, PIC libs, `libnx.a`, `libdeko3d.a`, `libSDL2.a`, `libzstd.a`, `switch_lld.ld` (`.tdata ALIGN(64)`)
- `runtime-lifter.tar.gz` (570 KB) — clean `runtime/`, `lifter/`, `tools/par/*.py`, `tools/dk/cursor/*`, `tools/pack/packorder.txt`
- `pyelftools-0.33-py3-none-any.whl` (197 KB)

Real LLVM 23 / Switch quirks discovered & fixed:
1. Inline Switch TLS rewrite: `mrs xN, TPIDRRO_EL0` → `mrs xN, tpidrro_el0; ldr xN, [xN, #504]` (matches `libnx`'s `__aarch64_read_tp`), skipping inline-asm sites that already load `[xN, #504]`.
2. LLVM 23 asm-printer quirk: `add xN, xM, :tprel_hi12:...` → `add xN, xM, #:tprel_hi12:...` (required by `clang -cc1as`).
3. **CRITICAL TLS alignment in `specs/switch_lld.ld`:** `ld.lld` computes Variant-I `tpoff` using `.tdata`'s `vaddr % p_align`. Without `.tdata ALIGN(64) :`, every `__thread` variable (`my_t`, `wn_rand_seed`, `my_index`, `owned_depth`, `wn_tls_block`) was shifted by `-0x10`..`-0x30` into libnx's TCB header (causing the 60 s black screen in all-Clang builds and an instant crash in the GCC-rt + Clang-gen bisect build). Adding `.tdata ALIGN(64) :` makes `my_t = tp + 0x48` and `wn_native_tgt = tp + 0xc0`, matching GCC `final8` exactly.
4. **Zero-byte parity between server (`build_warband_nro_wasm.mjs`) and browser (`browser_nro.js` / `nro_worker.js`):** both share `CC1AS_ARGS`, `buildCompileArgs()`, `buildLinkArgs()`, `buildNacpArgs()`, `buildElf2NroArgs()` from `lib/build_spec.js`; `browser_nro.js` collects worker `.o` outputs in a `Map` and links in exact deterministic `tasks` order; `build_warband_nro_wasm.mjs` asserts `nx-sysroot.tar.gz` `specs/switch_lld.ld` matches `web-installer/specs/switch_lld.ld` byte-for-byte.
5. Shared `WebAssembly.Module` via `instantiateWasm` across all workers (single compile, zero 404s).

## Run Locally

```bash
bash web-installer/prepare_toolchain.sh              # once, 69 MB (0 bytes game code)
python3 web-installer/serve.py 8194 --host 0.0.0.0   # http://127.0.0.1:8194/
```

## Verify

```bash
node web-installer/test/unit_test.mjs
python3 web-installer/test/smoke_test.py
python3 web-installer/test/parity_test.py
~/.cache/wi-playwright-venv/bin/python web-installer/test/determinism_test.py /tmp/wi-gen-o2-par4 /tmp/wi-nro-o2-par4 -O2
~/.cache/wi-playwright-venv/bin/python web-installer/test/e2e_playwright.py
~/.cache/wi-playwright-venv/bin/python web-installer/wasm-lab/test_full_nro_browser.py /tmp/browser_warband_dk.nro
```
