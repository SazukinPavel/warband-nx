# Third-Party Notices

This directory (`web-installer/`) contains **zero bytes** of Mount & Blade: Warband code, binaries, or game assets.
All game-derived files are compiled locally inside the user's browser from their own legally obtained Steam Linux 1.174 copy.

The browser build toolchain (`web-installer/wasm/` and the external `toolchain/` bundle) redistributes only open-source compilers, libraries, and headers listed below:

| Component | Source | License |
|---|---|---|
| `cc1.mjs`, `cc1.wasm.gz`, `cc1plus.mjs`, `cc1plus.wasm.gz` (GCC 15.2.0 + devkitA64 patches, AArch64) | https://gcc.gnu.org / https://github.com/devkitPro/buildscripts | GPL-3.0-or-later WITH GCC-exception-3.1 |
| `as.mjs`, `as.wasm.gz`, `ld.mjs`, `ld.wasm.gz` (GNU Binutils 2.45.1 + devkitA64 patches, AArch64) | https://www.gnu.org/software/binutils / https://github.com/devkitPro/buildscripts | GPL-3.0-or-later |
| `nx-sysroot.tar.gz` — `libnx` | https://github.com/switchbrew/libnx | ISC |
| `nx-sysroot.tar.gz` — `deko3d` | https://github.com/devkitPro/deko3d | Zlib |
| `nx-sysroot.tar.gz` — `SDL2` | https://github.com/libsdl-org/SDL | Zlib |
| `nx-sysroot.tar.gz` — `libdrm_nouveau`, `EGL`, `glapi`, `glad` | https://gitlab.freedesktop.org/mesa/mesa / devkitPro portlibs | MIT |
| `nx-sysroot.tar.gz` — `libzstd` | https://github.com/facebook/zstd | BSD-3-Clause |
| `nx-sysroot.tar.gz` — `newlib` (`libc.a`, `libm.a`), `libsysbase` | https://sourceware.org/newlib/ / https://github.com/devkitPro/libnx | BSD / newlib licenses |
| `nx-sysroot.tar.gz` — `libstdc++.a`, `libsupc++.a`, `libgcc.a`, `crt*.o` (GCC 15.2.0) | https://github.com/devkitPro/buildscripts (upstream: https://gcc.gnu.org/) | GPL-3.0-or-later WITH GCC-exception-3.1 |
| `wasm/uam.{mjs,wasm}` (Mesa 20.1 shader compiler with `tools/uam/uam-mesa20.1.patch`) | https://github.com/devkitPro/uam (upstream: Mesa 20.1) | MIT / ISC |
| `wasm/capstone_x86.{mjs,wasm}` (x86-64 disassembler + `abi::__cxa_demangle`) | https://github.com/capstone-engine/capstone | BSD-3-Clause |
| `wasm/elf2nro.{mjs,wasm}`, `wasm/nacptool.{mjs,wasm}` | https://github.com/switchbrew/switch-tools (+ https://github.com/lz4/lz4) | ISC (+ BSD-2-Clause for LZ4) |
| `pyelftools-0.33-py3-none-any.whl` | https://github.com/eliben/pyelftools | Public Domain / Unlicense |
| Pyodide v0.27.5 & `zstandard` (loaded from `cdn.jsdelivr.net` at runtime) | https://github.com/pyodide/pyodide | MPL-2.0 / BSD-3-Clause |
| `runtime-lifter.tar.gz` (`lifter/`, `tools/par/`, `tools/dk/cursor/`, `tools/pack/packorder.txt`, `runtime/`) | This repository | Same license as this repository |

> Corresponding source code for all copyleft components (`libstdc++`, `libgcc`, `uam`, `capstone`, etc.) is available from the upstream links above and `devkitpro/devkita64`.
