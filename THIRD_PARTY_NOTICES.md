# Third-party notices

Warband NX's own code is released under the MIT License (see [LICENSE](LICENSE)). It includes or builds against the following third-party components, each under its own license.

## Included in this repository

| Component | Where | License |
|---|---|---|
| [stb_vorbis](https://github.com/nothings/stb) 1.22 | `runtime/third_party/stb_vorbis.c` | MIT or public domain (Unlicense), at your choice |
| [stb_truetype](https://github.com/nothings/stb) | `runtime/third_party/stb_truetype.h` | MIT or public domain (Unlicense), at your choice |
| [dr_flac, dr_mp3](https://github.com/mackron/dr_libs) | `runtime/third_party/dr_flac.h`, `dr_mp3.h` | public domain (Unlicense) or MIT No Attribution, at your choice |
| Reading the game's menus, the map's camera, the inventory and the orders, by [nclalperen](https://github.com/nclalperen/warband-nx) | parts of `runtime/nx/wn_nx_uinav.c`; the log thread's priority in `runtime/nx/wn_nx_main.c` | MIT, the text in [LICENSE](LICENSE) |
| Fixes by [Habluer](https://github.com/Habluer) (pull request #1) | parts of `build.sh`, `runtime/nx/wn_nx_iotime.c`, `runtime/nx/wn_nx_setup.c` | MIT, the text in [LICENSE](LICENSE) |
| [zstd](https://github.com/facebook/zstd) header | `tools/pack/stub/zstd.h` | BSD-3-Clause or GPLv2, at your choice |
| Patch to [uam](https://github.com/devkitPro/uam) porting it onto the [Mesa](https://www.mesa3d.org/) 20.1 nouveau code generator | `tools/uam/uam-mesa20.1.patch` | uam: zlib; Mesa code: MIT |

## Used at build time or linked, not included

| Component | Used for | License |
|---|---|---|
| devkitA64, newlib, libnx ([devkitPro](https://devkitpro.org/)) | Switch toolchain and system library | GPL with runtime exception / BSD-style / ISC |
| [deko3d](https://github.com/devkitPro/deko3d) 0.5.0 | GPU API | zlib |
| switch-mesa 20.1, libdrm_nouveau, glad | OpenGL fallback build | MIT |
| [SDL2](https://www.libsdl.org/) 2.28 | Window, input, audio output | zlib |
| [zstd](https://github.com/facebook/zstd) 1.5.7 | Data pack compression | BSD-3-Clause |
| [Capstone](https://www.capstone-engine.org/) 5.x | x86-64 decoding in the recompiler | BSD-3-Clause |
| [pyelftools](https://github.com/eliben/pyelftools) | ELF parsing in the recompiler | Public domain (Unlicense) |

## Not included

Mount & Blade: Warband, its code, data, shaders, textures, sounds and artwork are © TaleWorlds Entertainment and are not part of this repository. The build generates everything game-specific on the user's own computer from the user's own copy of the game. Havok physics, which is part of the game binary, is © Microsoft and is likewise not included.
