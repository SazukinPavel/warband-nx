# Warband NX: technical deep dive

This page explains how the port works and how we got from "will it even boot" to 60 FPS. The [README](../README.md) has the short version.

Contents:
[Every problem, one by one](#every-problem-one-by-one) ·
[Architecture](#architecture) ·
[The recompiler](#the-recompiler) ·
[The runtime](#the-runtime) ·
[Sound](#sound) ·
[The renderer](#the-renderer) ·
[Shaders](#shaders) ·
[Image quality](#image-quality) ·
[Multi-core](#multi-core) ·
[Compiler tuning](#compiler-tuning) ·
[Loading](#loading) ·
[Frame pacing](#frame-pacing) ·
[Input](#input) ·
[Mods](#mods) ·
[Memory](#memory) ·
[Battles](#battles) ·
[The start of a battle](#the-start-of-a-battle) ·
[Engine bugs](#engine-bugs) ·
[How we test](#how-we-test) ·
[Timeline](#timeline)

---

## Every problem, one by one

The whole list, from the first boot to the latest version: what was wrong, what we did and what it gave. The sections below go deeper.

### 1. Recompiling the game instead of emulating it
**Problem.** The only versions of Warband are x86 (Windows, macOS, Linux). Running x86 code on the Switch's ARM CPU through an emulator or a runtime translator (Box64, FEX) costs a large part of the CPU, and the CPU is exactly what large battles need.
**Solution.** We wrote a static recompiler (the "lifter"). It reads the Linux `mb_warband_linux` binary and turns all **15,281 functions** into C code, which the regular Switch compiler then turns into native ARM64 code. Virtual calls, jump tables, C++ exceptions and thread-local storage are all handled.
**Result.** The recompiled game logic runs only 7–10% slower than the original binary on the same x86 PC. On the Switch it is simply a native program. [Details →](#the-recompiler)

### 2. A runtime for the Switch
**Problem.** The game expects Linux: glibc, pthreads, a case-sensitive file system, SDL2 and a closed-source sound library (FMOD Ex).
**Solution.** A runtime layer that provides all of this on top of libnx: C library and C++ runtime functions, threads, files on the SD card with Windows-style case-insensitive names, memory layout, Steam and network stubs.
**Result.** The game boots straight into its own main menu, unmodified. [Details →](#the-runtime)

### 3. Our own sound engine instead of FMOD
**Problem.** FMOD Ex 4.44 is a closed x86 library, there is no ARM build of it.
**Solution.** We reimplemented the 41 FMOD functions the game uses: our own mixer on SDL2 audio, 3D positioned sounds, and streamed Ogg Vorbis music with stb_vorbis.
**Result.** All sound and music work. Later we also removed every lock between the mixer and the game, so sound never holds up a frame. [Details →](#sound)

### 4. Rendering on deko3d instead of OpenGL
**Problem.** The game draws with OpenGL. On the Switch the only OpenGL is Mesa, and in a big battle the driver alone burned about 38 ms of CPU per frame just to submit ~3,500 draw calls. That is more than a whole frame at 30 FPS.
**Solution.** A translation layer from the ~64 OpenGL functions the game uses to **deko3d**, the Switch's native low-level graphics API. Shaders are compiled ahead of time on the PC. Compressed DXT textures go to the GPU as they are.
**Result.** The same 3,500 draw calls cost 1.2 ms instead of 38. Battles became 21–24% faster than on Mesa at the same moment, and the gap grew to 34–38% as the renderer matured. [Details →](#the-renderer)

### 5. A crash inside deko3d
**Problem.** Battles on deko3d stopped with a GPU error.
**Solution.** We found an off-by-one in deko3d itself: binding vertex buffers reserves 5 words per buffer in the command memory but writes 6. We work around it with a safety margin in every command memory block, and audited the ~25 other deko3d command functions we use for the same kind of bug.
**Result.** No more GPU errors. [Details →](#a-bug-in-deko3d)

### 6. A better shader compiler
**Problem.** On deko3d some horses turned bright yellow and shadows had flickering dots. Textures, shaders and shadow maps were all byte-identical to the PC version.
**Solution.** The culprit was the shader compiler. deko3d's compiler (uam) is built on a 2019 version of Mesa's NVIDIA code generator, which produced wrong code for some of Warband's shaders. We ported uam onto the code generator of **Mesa 20.1**.
**Result.** Yellow horses and shadow dots disappeared at once, with no change to the game's shaders. [Details →](#shaders)

### 7. MSAA 4x anti-aliasing
**Problem.** Edges of characters, buildings and weapons had visible jaggies. On PC the graphics driver applies anti-aliasing for the game; on the Switch nobody does.
**Solution.** The renderer draws every frame into its own multisampled buffer (MSAA 4x) and resolves it at the end. FXAA and texture smoothing are available too, but look blurrier.
**Result.** The picture matches the PC version, for about 0.9 ms per frame. [Details →](#image-quality)

### 8. Clean dust and particles
**Problem.** Dust clouds and particle effects showed colored noise.
**Solution.** The largest mip level of some compressed particle textures contained garbage that the PC drivers never sample but the Switch GPU does. The renderer now uploads those levels correctly.
**Result.** Particles look exactly as on PC. [Details →](#image-quality)

### 9. Using all three CPU cores
**Problem.** Originally the whole game ran on one core. In large battles the game logic (AI, skeletons, physics) is the bottleneck.
**Solution.** The game logic, the render thread and helper work are pinned to separate cores. Skeleton animation and the preparation of render buffers are split across all three cores. Every parallel step was checked first on the PC to make sure the result does not depend on the order of work, so the game behaves exactly as before.
**Result.** +14% from skeletons alone; 75 vs 75 went from 49.8 to 51.8 FPS from the buffer work, with identical pictures and AI behavior. [Details →](#multi-core)

### 10. Removing stalls between threads
**Problem.** The game logic and the renderer often waited for each other, or for the sound mixer.
**Solution.** We filtered redundant graphics state changes, replaced a slow sort with a native one, moved music decoding and opening of music files out of the frame, and removed locks from sound channel selection.
**Result.** 100 vs 100 went from 30.9 to 35.9 FPS in one day; the worst frame in a battle dropped from 37 ms to 25 ms. [Details →](#frame-pacing)

### 11. Compiler tuning: -O3, LTO and profile-guided optimization
**Problem.** Recompiled code is large (10 MB of x86 code) and has many branches.
**Solution.** We build with `-O3` and link-time optimization, and use **PGO**: a special build records which code paths are hot during real play on the console, and the final build is optimized for that profile. The recorded profile ships with this repository and `build.sh` uses it by default, so your build gets the same speed.
**Result.** +3.5% from -O3 and another +7–9% from PGO. [Details →](#compiler-tuning)

### 12. Water without grain
**Problem.** Water looked grainy and was covered in small dots.
**Solution.** Two bugs. First, when the game loads a texture it also tries a path from a buffer it never fills; on PC that finds nothing, but the recompiled code reused an earlier texture's path, so the 20 animated water ripple frames loaded as the wrong texture. Second, a bug in the game's own code: when it loads DXT5 textures it flips them vertically, and the code that flips the alpha part of each block mixed the new rows into leftover bytes instead of clearing them first. Some pixels ended up with wrong alpha values, which showed as dots. We fixed both in the port.
**Result.** Clean, smooth water. The same fix also cleaned up other DXT5 textures. [Details →](#image-quality)

### 13. Fast loading
**Problem.** Reading from the SD card is slow: each file open costs ~2 ms, and loading a scene opened 500–600 texture files plus ~110 model files. A battle took over a second to load and the game ~35 s to start.
**Solution.** Game data is packed into one zstd-compressed file, laid out in the exact order the game reads it (140 reads / 280 MB at startup instead of 545 / 1,075 MB). Havok collision data, which the game rebuilds on every scene load, is cached. The world map got an index of its faces. A fast memory allocator replaces the default one. Rendering starts executing work while the screen is not yet ready.
**Result.** Start 35.4 → 28.7 s, save load 3.5 → 1.05 s, battle load 1.1–1.5 → 0.37 s, town street 2.9 → 1.2 s. [Details →](#loading)

### 14. Smooth frames, not just high FPS
**Problem.** Opening windows (inventory, character screen) froze the game for 50–120 ms; coats of arms and music changes caused hitches in battles.
**Solution.** Profiling of every hitch with an automatic tour of the game, then fixes one by one: coats of arms are drawn without stopping the GPU, music opens outside the frame, the data pack is read in order.
**Result.** Window hitches cut roughly in half; the worst frame in a battle is ~25 ms. [Details →](#frame-pacing)

### 15. A launcher and controls made for the Switch
**Problem.** Warband is a mouse-and-keyboard game with dozens of hotkeys.
**Solution.** A Switch-style launcher (stick, d-pad and touch) for graphics and controls. Controls start from the official Steam controller layouts and every button and stick can be remapped, including button combos. Touch works as a mouse, and the system keyboard opens for text fields. The cursor is the spearhead from the game's own files.
**Result.** The whole game is playable handheld, without a keyboard or mouse. [Details →](#input)

### 16. Running mods at all
**Problem.** Mods crashed, were missing sounds, or did not draw some objects. Three different reasons: mods bring FLAC and MP3 sounds (Prophesy of Pendor alone has 866 FLAC files), some bring shaders of their own, and some hit crashes that, as far as we can tell, the original Linux game has too.
**Solution.** The sound engine decodes FLAC and MP3. `mod.sh` compiles a mod's own shaders on your PC, 68 programs for The Last Days and 11 for Star Wars. Two engine bugs are fixed: the buffer for a skeleton's bone matrices was allocated once, for the first model's number of bones, and overflowed with a bigger one; and the sun flare was drawn from a scene that had just been deleted.
**Result.** Six large mods run on the console. A mod is chosen in the launcher. [Details →](#mods)

### 17. Dotted lines on the desert and the world map
**Problem.** In Crusader: Deus Vult the sand and the world map were covered with dotted diagonal lines. Blending, anti-aliasing and shaders were all innocent.
**Solution.** It was the size of one texture: 2028×2028, which is 1014×1014 at the game's normal detail. Compressed textures are made of 4×4 blocks, and 1014 is not a whole number of them. Two bugs met here. The game turns every texture upside down after loading it and counted 253 blocks in a row instead of 254, so each row slipped and the transparent edge of the picture ran through it as slanted lines. As far as we can tell from its code, the original Linux game does the same. And our renderer rounded the picture up to 1016 and showed those edge pixels at every repeat. Such textures are now turned over by our own code, and the pixels past the edge repeat the picture's last ones.
**Result.** The lines are gone, checked in the desert and at four places of the world map on the console. 14,822 textures of the game and our test mods were checked on the PC: 0 wrong. The same family of bugs had also made walls with HD textures black. [Details →](#textures-that-are-not-whole-blocks)

### 18. White trees in Star Wars
**Problem.** Trees in Star Wars Conquest were white boxes.
**Solution.** The mod uses models of the base game but does not load their materials: 166 were missing. As far as we can tell, the original game has the same gap. The port now adds the base game's material when a mod uses the model and brings no material of its own; a mod's own one always wins.
**Result.** 1 missing instead of 166, and a forest instead of white boxes. [Details →](#mods)

### 19. Fitting big mods into 3.2 GB
**Problem.** Big mods came within a hair of the memory limit. A Clash of Kings had 36 MB left in a battle.
**Solution.** We looked for memory that nobody uses:
- **Long sounds.** Decoded to raw samples, 15 MP3 files of A Clash of Kings took **385 MB**, and 1429's took 142 MB. Sounds over 2 MB are now played from the card, like music.
- **Empty lists.** Every scene has lists of troops for each entry point. Pendor's come to 188,000 lists, nearly all empty for the whole game, and the C++ library gives each one 512 bytes at once: about **95 MB** of nothing. Empty ones now share their memory.
- **Sound buffers** are exactly as big as the sound, and **GPU memory** comes in blocks of 32 and 16 MB instead of 128, and of 4 MB when little is left.
- **The file cache** gives way when a mod needs the room, and gives everything back if memory ever runs out.

**Result.** 280 MB less in Pendor on the PC from the lists, buffers and blocks alone. A Clash of Kings now has at least 128 MB free in a big battle instead of 36. It is still the tightest mod. [Details →](#memory)

### 20. Battles that freeze every three seconds
**Problem.** In big battles the game stopped for about half a second every 3 seconds.
**Solution.** A script of the game compares every soldier with every other one to work out morale: with 500 soldiers that is 250,000 pairs of 20–40 script operations each. Pendor's formation script does the same once a second. The port recognises these loops and computes the same result natively; the most frequent script operations are native too.
**Result.** On the PC the formation loop went from 37 to 1.5 ms. On the console, in the same battle of 251 against 596, the worst 1% of frames went from 447 to 178 ms. More than 3 billion operations were compared with the original: 0 differences. [Details →](#battles)

### 21. 30 FPS in the thick of a Pendor battle
**Problem.** With 250 men on the field Pendor ran at 25–28 FPS where it matters, in the middle of the fight.
**Solution.** Many small things, each measured:
- Skeletons are animated on the two other cores **while** the scene is still being walked through, not after it.
- Particle systems that are doing nothing (most of them) take a short native path.
- The next soldiers, bones and particles are fetched into the CPU's cache before they are needed. A soldier is 37 KB of data scattered in memory, and the Switch waits long for each miss.
- Riderless horses no longer look for friends and enemies: every one of them searched all soldiers, twice a frame.

**Result.** In the heaviest scenes, with the same number of men and objects on screen, **27.3 → 31.8 FPS**. Seconds below 30 FPS in the thick of it: from 31 of 54 to 2 of 70. [Details →](#battles)

### 22. Six seconds of stutter when a battle starts
**Problem.** After a battle had loaded, the game stood still again and again for about 6 seconds.
**Solution.** Call stacks recorded on the console showed both main threads waiting for the SD card. The game asks "is this texture there?" by opening and closing the file, and with our packs and cache each such open read and unpacked the **whole texture**. The background thread that really loads textures also kept its queue locked while reading, so everyone else waited for that too. Now the question is answered from the folder listing in memory, the file is read once, in the background, and the queue is free meanwhile.
**Result.** Pendor 6 → 2 s, A Clash of Kings 6 → 1.5 s, The Last Days 6 → 2 s, 1429 5.5 → 1 s, and more memory free at the start of a battle. One pause of 1–2.5 s at the very end of loading is left. [Details →](#the-start-of-a-battle)

### 23. A game that stood still for ever
**Problem.** Rarely, a big battle froze completely, with no crash.
**Solution.** The game's texture functions release the render lock and take it back, assuming that their thread holds it. When it does not, the thread ends up holding the lock once too often, and the two main threads wait for each other. The port notices the lock that was never held.
**Result.** The freeze can be provoked at will with the old behaviour and does not happen with the new one. [Details →](#engine-bugs)

### 24. A mistake in our recompiler
**Problem.** While comparing with the original we found functions that returned a wrong number.
**Solution.** A function that ends by jumping to another one returns the other one's result. Our recompiler returned its own first number instead. 85 returns were affected, two of them matter: the angle used for the direction of attacks and the choice of targets, and the width of a text on the screen.
**Result.** Fixed in the recompiler. The first public release still had this mistake. [Details →](#a-bug-in-the-recompiler)

### 25. Menus without a mouse, and a cursor that holds still
**Problem.** The cursor trembled and flew past small buttons, and walking a menu needed the stick. Our first try, a separate highlight moved by the buttons, was unusable on a real console: a stick that rests a little off its centre moved the hidden cursor and threw the selection away.
**Solution.** The cursor is now the only selection there is. The d-pad moves *it* to the next item, whatever the sticks do, in every layout. A light push of the stick is slow, slanting moves keep their direction, small drift is ignored, and full speed comes after a third of a second.
**Result.** Menus, inventory, party and conversations work with the d-pad in all layouts, and there is a new layout after the console versions. The idea and the code that reads the game's menus come from [nclalperen](https://github.com/nclalperen/warband-nx). [Details →](#input)

### 26. Measuring where it hurts
**Problem.** Our own numbers were too good. The automatic tour left the player standing at the edge while the armies fought elsewhere: 35 FPS in the log, 25–28 in the player's hands.
**Solution.** The tour now keeps the player where both sides meet, or 70 m beside it, and writes a line every second with the FPS, the number of men alive and within 30 m, and the time of every thread. Builds are compared only between seconds with the same crowd and the same number of objects drawn, and new code is switched on and off inside one battle.
**Result.** The tables above are from the thick of the fight. [Details →](#how-we-test)

### What did not help
- **Compressing the anti-aliasing buffer** (a GPU feature): no measurable gain on the console, so it is off.
- **A second core reading soldiers' data ahead**: no gain, removed.
- **Fetching all of a scene's models ahead**: cost 3.9% itself, replaced by fetching only what is used.
- **Soldiers' decisions on several cores**: changes the course of a battle, or crashes in the physics. Not used.
- **Raising the CPU clock from the port**: tried and removed. Clocks are yours to decide.

## Architecture

```
 mb_warband_linux (x86-64, your Steam copy)
        │
        ▼
 lifter (Python: ELF + .eh_frame + Capstone)  ──►  ~15,300 C functions
        │
        ▼
 devkitA64 GCC (-O3, LTO, PGO)  +  runtime  +  renderer  +  launcher
        │
        ▼
 warband_dk.nro  ── reads at runtime ──►  game data (dataz.pack), shaders (dksh.pack)
```

The repository has five main parts:

| Part | Path | What it does |
|---|---|---|
| Recompiler | `lifter/` | Turns the x86-64 binary into C |
| Runtime | `runtime/` | Everything the recompiled code expects from Linux: libc, libstdc++, threads, files, memory |
| Switch layer | `runtime/nx/` | Input, launcher, settings, sound, data packs, allocator, profiler |
| Renderer | `runtime/nx/dkgl/` | OpenGL → deko3d translation |
| Tools | `tools/` | Shader pipeline, packers, GL tracer and replayer, deko3d mock, profilers |

## Why static recompilation

Before writing any code we measured the options on real hardware:

- The Switch's Cortex-A57 at 1020 MHz is **4.3–4.7× slower** than a Ryzen 3 5300U on the same native C code, and 7.5× slower on branch-heavy AI code. There is no CPU to spare for translation.
- Warband's Linux binary is unusually friendly to recompilation: built with GCC 5.4 and `-rdynamic`, so 67,640 symbols are exported, ~95% of functions have C++ names, RTTI is present, and `.eh_frame` describes 98.9% of the code. It uses only SSE/SSE2 (no x87, no AVX).
- The Linux build uses OpenGL through SDL2, which maps much more directly to the Switch than the Windows build's Direct3D 9 and Win32.

So the plan was: recompile the Linux binary ahead of time, link it against our own Linux-like runtime, and replace OpenGL with deko3d.

## The recompiler

The lifter (`lifter/lift.py` and its modules, ~180 KB of Python) works per function:

1. **Discovery.** Function boundaries come from `.eh_frame` FDEs and the symbol table. 15,281 functions in total, ~7,300 of them Havok 2014.2.
2. **Decoding and CFG.** Capstone decodes x86-64; the lifter builds a control-flow graph and recovers ~235 jump tables from `.rodata`.
3. **Register and flag analysis.** Only flags that are actually read are computed; registers that are dead across block boundaries are not saved.
4. **Address analysis.** Data-flow analysis tells apart integers from pointers into `.data`/`.bss`, so those sections can be relocated.
5. **Emission.** Each function becomes a C function operating on a register context. Scalar SSE becomes plain float/double C; packed SSE maps to vector types.
6. **Indirect calls.** ~13,400 indirect calls (mostly C++ virtual calls) go through a table from x86 address to C function. 736 vtables are rewritten.
7. **Exceptions and TLS.** C++ exceptions use our own unwinder driven by the original `.eh_frame`; thread-local storage is mapped onto Switch TLS.

### Memory model

We tried three ways to translate guest addresses to host addresses on the console:

| Model | Cost |
|---|---|
| Page table lookup on every access | ×4 |
| Base offset added to every access | ×1.7 |
| **Native pointers** (guest address = host address) | **×1.57** in the prototype, ×1.07–1.10 in the final lifter |

The port uses native pointers: `.data` and `.bss` are relocated at load time and the heap is our own, so recompiled code dereferences real Switch addresses directly.

### Overhead

The first prototype of a single recompiled function (`rglSkeleton::setup_frames_dynamic`) was 1.6–1.7× slower than the original and matched it bit for bit. After optimizing the lifter (flags only where needed, fewer register spills, scalar SSE as plain C), the game logic of the whole recompiled game runs **7–10% slower** than the original binary on the same x86 machine.

### A bug in the recompiler

x86-64 functions often end with a `jmp` to another function (a tail call): whatever that one returns is the result. For such functions the recompiler took the wrong value as the floating-point result: the function's own first float argument, which happened to be in the same register. 85 returns in the game change with the fix. Two are visible to the player: `get_move_look_angle_dif` (direction of attacks, turning of the body, choice of targets) and `rglWidget_base::get_text_width`. The first public release was built with this mistake.

## The runtime

- **C library and C++ runtime.** About 185 libc/libm/libstdc++ imports are mapped to newlib and devkitA64's libstdc++, with shims where the Linux ABI differs.
- **Threads.** 22 pthread functions implemented on libnx threads, mutexes and condition variables.
- **Files.** Paths are case-insensitive like on Windows, rooted at `sdmc:/switch/warband/`. Most reads go to the data pack instead of individual files.
- **Steam and curl.** Stubbed; the game runs as if offline.
- **Memory.** ~3.2 GB is available to homebrew in title mode; Native peaks at ~2.3 GB, the biggest mods at close to 3 GB (see [Memory](#memory)).

## Sound

FMOD Ex 4.44 is a closed-source x86 library. We implemented the 41 methods of its C++ API that Warband calls:

- A software mixer on SDL2 audio, with 3D positioning and distance attenuation
- Ogg Vorbis decoding with stb_vorbis, streamed for music; FLAC and MP3 for mods (dr_flac, dr_mp3)

Later work removed every lock between the game and the mixer: music is decoded and opened outside the frame, and channel selection is lock-free. Waiting for sound went to ~0 ms per frame, and the worst frame in a battle went from 37 ms to 25 ms.

## The renderer

### Why not Mesa

The first console builds used Mesa (the Switch's OpenGL driver). It worked, but our benchmark showed the cost of draw calls:

| 3,500 draw calls per frame | CPU time |
|---|---|
| Mesa OpenGL | 38.5 ms |
| deko3d | 1.18 ms |

A big Warband battle issues around 3,500 draw calls. Under Mesa, the driver alone took the whole frame budget.

### The translation layer

`runtime/nx/dkgl/wn_dkgl.c` implements the ~64 OpenGL entry points Warband uses (GL 2.0 + FBO + S3TC, GLSL 1.10, one `glTexEnvf`) on deko3d:

- State is tracked on the CPU and only real changes reach the command buffer; redundant uniform updates are filtered.
- DXT/S3TC textures are uploaded as they are; the Switch GPU reads them natively.
- Command memory is recycled per frame without waiting for the GPU.

### A bug in deko3d

Battles stopped with a GPU error. The cause was in deko3d 0.5.0: `dkCmdBufBindVtxBuffers` reserves 5 words of command memory per buffer but writes 6, so near the end of a command chunk the extra words spilled into the next one. We work around it with a 4 KB safety margin in every command memory chunk and audited the ~25 other deko3d command functions the renderer uses for similar reservation mistakes.

### Result

At the same point in development, the deko3d build was 21–24% faster than the Mesa build (100 vs 100: 30.7 vs 25.3 FPS). With later renderer work the gap grew to 34–38%. GPU time in a GL trace replay dropped from 17.4 to 10.9 ms per frame.

## Shaders

Warband's Linux build links its shader programs from `GLShadersOptimized/`: 266 vertex/fragment pairs (GLSL 1.10), 196 distinct programs. deko3d needs precompiled DKSH binaries, so `tools/dk/game_programs.py` collects the pairs and `tools/dk/glsl2dk.py` converts each program to GLSL 4.50 and compiles it with **uam**, deko3d's shader compiler.

### Yellow horses and dotted shadows

On deko3d some horses and items turned yellow, hair got random colors, a weapon icon cycled through blue, purple and pink, and shadows had dots. We proved on the PC that textures in GPU memory, shaders, shadow maps (99.2% identical, the rest is rounding) and every intermediate value of the icon shader matched the PC version.

The bug was in the compiler. uam 1.1.0 is built on Mesa's NVIDIA (nouveau) code generator from 2019, which miscompiles some of these shaders. We ported uam onto the code generator of **Mesa 20.1** (`tools/uam/uam-mesa20.1.patch`) with dual-issue scheduling turned off. Both bugs disappeared, without touching a single game shader.

## Image quality

- **MSAA 4x.** On PC the graphics driver anti-aliases the game. On the Switch the renderer now draws into its own 4× multisampled buffer and resolves it once per frame (0.86 ms including the cursor pass). On Mesa this costs 10–12% FPS. FXAA and texture smoothing are available too but look blurrier.
- **Particles.** The top mip level of some compressed particle textures contained garbage that PC drivers never sample. On the Switch it showed as colored noise in dust; the renderer now handles those levels correctly.
- **Water ripples.** When the game loads a texture it also tries a path from a stack buffer that it never writes; on the PC this finds nothing. The recompiled code kept an earlier texture's path in that buffer, so the 20 animated water ripple frames were loaded as another texture and the water looked grainy. The port now skips that call, as the game effectively does.
- **DXT5 flip.** The game flips DXT5 textures vertically when it loads them (nv_dds code inside the binary). The routine that flips the 3-bit alpha indices of each block ORed the moved rows into bytes it had not cleared, so some pixels got alpha indices 6 or 7 (fully transparent or fully opaque) instead of their real value. On water this showed as dense dots. The fix is a native replacement of that routine in `runtime/wn_native.c`; it also cleaned up other DXT5 textures.
- **Textures that are not whole blocks**: see below.
- **HD textures.** The `TexturesHD` set is on by default: no measurable FPS cost on the console, +260 MB of memory and ~2 s longer startup.

### Textures that are not whole blocks

DXT textures are stored in blocks of 4×4 pixels, 8 or 16 bytes each. A level 1014 pixels wide needs 254 blocks per row, the last one half used. Three things went wrong with such levels:

1. **The game's flip** (`nv_dds::CDDSImage::flip`) swaps rows of blocks to turn the picture upside down, and computes the blocks per row as `width / 4`, rounded down: 253. Every row it swaps begins one block further off. The picture comes out sheared, and the pixels past the picture's edge, transparent black in most DXT1 files, run through it as slanted lines. As far as we can tell from its code, the original Linux binary does the same.
2. **Our renderer** makes the deko3d image in whole blocks (1016 pixels) and sampled the padding at every repeat of the texture.
3. Before that, the renderer had **skipped** a top level that is not whole blocks, so it was drawn black: a wall in the arena with HD textures at half detail, loading screens and goods in mods.

Deus Vult's `desert.dds` is 2028×2028. At the game's normal detail the top level is dropped, which leaves 1014×1014, on all sand and most of the world map.

`runtime/wn_dds_flip.c` now turns these levels itself: whole rows of blocks, rounded up, then the rows inside each block, for DXT1, DXT3 and both parts of DXT5. Pixels past the picture's edge get the nearest pixel of the picture, so the padding cannot be told from the picture. Levels of whole blocks still go to the game's own code. Check on the PC: 14,822 textures of the game and of our test mods, 0 wrong.

## Multi-core

The Switch gives games three CPU cores. Originally everything ran on one.

| Work | Where |
|---|---|
| Game logic (AI, physics, scripts) | core 0 |
| Render thread (translating to deko3d) | core 1 |
| Helpers: sound, loading, parallel work | core 2 |
| Skeletons and skinning | split across all 3 cores |
| Building render buffers (`fill_buffers`) | split across all 3 cores |

Before parallelizing anything we checked on the PC that the result does not depend on the order of work ("permutation testing"), so the parallel version produces exactly the same frames and the same AI behavior. Skeletons on three cores gave +14% in battles; render buffers on three cores gave 75 vs 75 49.8 → 51.8 FPS.

We also evaluated splitting the AI itself across cores. It would give ~12% at the risk of changing how battles play out, so we did not do it.

## Compiler tuning

| Change | 60 vs 60 | 100 vs 100 |
|---|---|---|
| -O2 → -O3 | 54.5 → 56.4 FPS | 35.9 → 36.7 FPS |
| + PGO | → 58.3 FPS (+7%) | → 39.0 FPS (+8.6%) |

PGO (profile-guided optimization): a special build records branch and call counts while the built-in benchmark plays battles on the console; the release build uses that profile to lay out and inline the hot paths. Link-time optimization is on as well. The profile is in `pgo/profile.tar.gz` and `build.sh` uses it by default, with the Docker image pinned to the compiler that recorded it.

## Loading

Every file open on the SD card costs ~2 ms, and loading a scene opened 500–600 textures and ~110 model files. Fixes, in order:

| Change | Effect |
|---|---|
| All data in one pack, zstd level 19, 128 KB frames | 515 MB → 275 MB (678 MB with HD textures) |
| Pack laid out in the order the game reads it (recorded on the console) | startup reads: 545 reads / 1,075 MB → 140 / 280 MB |
| Rendering runs while the screen is not yet ready | the splash screen no longer blocks loading |
| Index of world-map faces | save load 3.3 → 2.5 s |
| Havok MOPP collision cache (built once, reused on every load) | battle 1.1 → 0.5 s, town 2.9 → 1.7 s, save 2.5 → 1.5 s |
| Fast allocator (with correct 32–64 byte alignment) | save 1.5 → 1.05 s, repeat battles 0.37 s |

Totals: startup 35.4 → 28.7 s (menu usable at 18.7 s), save 3.5 → 1.05 s, battle 1.1–1.5 → 0.37–0.79 s, town street 2.9 → 1.2 s.

## Frame pacing

High average FPS is not enough if the game hitches. We built an automatic "tour" build that plays through loading, menus, a save, the world map, towns, windows and battles from 60 vs 60 to 150 vs 150 for ~20 minutes, logging every frame. Then we fixed hitches one by one:

- Opening windows (inventory, character) froze for 52–117 ms; with the ordered pack and rendering during loads, 31–41 ms (inventory 89 ms).
- Coats of arms used to stop the GPU while being drawn; now they don't.
- Music files open outside the frame.
- Result: the worst frame in a battle went from 47–54 ms to ~25 ms; 1% low in 75 vs 75 is 49.6 FPS.

## Input

- **Layouts.** The defaults are the official Steam controller layouts for Warband. Any Steam `.vdf` layout placed in `controls/` can be selected, and every button and stick can be remapped in the launcher.
- **Combos.** "Hold one button, press another", active always, only in battle, or only in menus. Defaults: L + click = Ctrl + click (menus), L + d-pad = troop groups 1–4 (battle).
- **Face buttons** can follow their position (Xbox/Steam style, default) or their labels.
- **Touch** moves the cursor and clicks. The **system keyboard** opens automatically for text fields.
- The cursor is the spearhead from the game's own files, drawn on top after MSAA resolve.

- **Menus with the d-pad** (`runtime/nx/wn_nx_uinav.c`). The port reads the game's own list of windows and widgets: position, size, hidden or disabled, class (from the C++ type information). A press takes the *mouse cursor* to the next clickable thing in that direction; what lies under the cursor is what is selected, and there is no second selection that could disagree. An earlier version had a highlight of its own beside the cursor; on real hardware a stick resting slightly off its centre kept moving the hidden cursor and threw the highlight away. With clean input on the PC this never showed, so controls are now tested with drifting and shaking sticks. The reading of the widgets, the map's camera, the inventory and the order list is by nclalperen.
- **Cursor.** Readings are smoothed, the dead zone hides drift, a light push is slow, full speed comes after a third of a second, and slanting moves keep their direction.

## Mods

- **Choice.** The launcher lists `Modules/` and starts the game with the chosen one, as the original's launcher does.
- **Sounds.** Mods use WAV, Ogg, FLAC and MP3. The game creates all sounds at the start and asks for their length at once; decoding all of Pendor's files in one go took more than 10 s in a single frame. Now an index of the headers (`sounds.idx`, made on the first start) answers the questions, and two threads decode in the background.
- **Shaders.** The deko3d renderer needs shaders compiled ahead. `mod.sh` runs the same path as `build.sh` over the mod's `GLShadersOptimized` and keeps only programs the base game does not have, in `Modules/<mod>/dkshaders`. DirectX `.fx` files of mods are ignored, as in the original Linux game.
- **mod.pack.** The mod's textures, models and sounds in one compressed file, in the order the game opens them. Pendor: 1,184 → 644 MB read at most, menu after 46 s instead of 76 s.
- **Missing materials.** A mod that replaces the list of resources may use a model of the base game without the file that defines its materials. In Star Wars Conquest 166 materials were missing, as far as we can tell in the original too, and the trees were white. When such a model is loaded, the port adds the material from the base game under the same name, if the mod has none (`runtime/wn_core_compat.c`). They are removed with the module.

## Memory

A homebrew program in title mode has about 3,189 MB.

| What | Before | After |
|---|---|---|
| Long sounds, decoded (A Clash of Kings) | 385 MB | played from the card |
| Long sounds, decoded (1429) | 142 MB | played from the card |
| Empty `std::deque` objects (Pendor: 188,000 × 512 bytes) | ~95 MB | shared |
| Sound buffers | rounded up | exact |
| GPU memory blocks | 128 MB | 32 and 16 MB; 4 MB when less than 700 MB are free |

- **Empty lists.** libstdc++ gives every `std::deque` a first node of 512 bytes, even when it is empty. Here a new deque starts at the *last* element of its node, a state it also reaches by itself after enough pushes and pops. Only 4 bytes of such a node are ever touched, so the nodes of all empty deques can overlap in one block (`runtime/wn_lazy_deque.c`).
- **File cache.** Up to 384 MB of textures and models stay in memory between loads, but 600 MB are always left free beside it. If an allocation fails, the cache is emptied and the allocation tried again.
- **Result on the console.** Least free memory in a big battle of A Clash of Kings: 36 → 128 MB. Reading textures on first use (below) left another 150–200 MB free at the start of a battle in Pendor and A Clash of Kings.

## Battles

The game logic of a big battle is one thread. Its profile in a Pendor battle, on the console: movement and collision (Havok) 22%, skeletons 12%, entities 7%, particles 4.5%.

- **Scripts.** `runtime/wn_native_ops.c` runs the frequent operations of the script interpreter natively, and recognises three scripts by their exact operations: the morale script of the base game (every soldier against every other one, every 3 s), and two loops of the Formations AI used by Pendor and others. If one operation or parameter differs, or a soldier is in an unusual state, the original interpreter runs. In a battle of 251 against 596: 1% worst frames 447 → 178 ms.
- **AI loops.** Line of fire, enemies in sight and alarm ask the cheap question (distance, direction) before the expensive one (friend or enemy). Riderless horses searched all soldiers twice per tick for nothing, 11% of the thread.
- **Skeletons.** `rglScene::tick` first collects all skeletons, then animates them. The first ones are now handed to the other two cores while the rest are still being collected.
- **Idle particle systems** are most of all particle systems. Their tick does almost nothing but reads five cache lines, each a wait of ~100 ns or more; a native version reads them ahead. Compared with the original on 8 million ticks, 0 differences.
- **Store forwarding.** The compiler of the original stored floats one by one and read them back in pairs. The Switch's CPU cannot forward two small stores to one bigger load and stalls. `tools/par/sforward.py` finds these places in the generated code of the two hottest functions.
- **Renderer.** Finding a free piece of buffer memory walked a long list, 6% of a frame with 420 soldiers; free pieces are now kept by size.

Result, seconds with 80 or more men within 30 m, 195 or more alive, and over 2,100 objects drawn, same clocks: logic 31.4 → 26.6 ms, 27.3 → 31.8 FPS.

**Not used.** Soldiers' decisions on several cores: visibility updates change the physics' collision filters, which crashed, and the order of decisions changes the battle. Reading soldiers' data ahead on a second core: no gain. Hardware compression of the MSAA buffer: no measurable gain. In A Clash of Kings the GPU is the limit (30–32 ms per frame in the thick), so none of this helps there.

## The start of a battle

A battle's first seconds were a series of still pictures: single frames of 0.5 to 2.5 s, about 6 s in all. The journal's call stacks, taken 20 to 100 times a second on the console, showed where both threads were:

- `rglTexture::add_to_load_queue` opens a texture's file and closes it at once, only to see whether it is in the mod's folder or in the common one. It runs on the logic thread and on the render thread. Our file cache reads a file whole when it is opened the second time, and a compressed pack unpacks it whole at the open. So the question cost the whole read, on the threads that draw the picture.
- `texture_loader_step`, the game's own background loader, held the lock of its queue while it read up to 15 files. Adding a texture to the queue, or asking whether it is empty, waited for all of them.

The changes:

- `runtime/nx/wn_nx_lazyopen.c`: a `.dds` that the folder listing in memory or a pack knows is "opened" without touching the card. The real open happens at the first read, seek or stat.
- `runtime/wn_tex_loader.c`: the loader takes the lock only to look at the queue and to change it. A task stays in the queue until its data is in the list of loaded ones, so whoever waits for all textures still waits correctly. When the game empties the queue meanwhile (unloading a module), the data just read is thrown away.

From the first picture to a steady FPS: Pendor 6 → 2 s, A Clash of Kings 6 → 1.5 s, The Last Days 6 → 2 s, 1429 5.5 → 1 s.

## Engine bugs

Found while testing mods. As far as we can tell from its code, the original Linux game has them too.

- **Bone matrices.** The buffer was allocated once, for the bone count of the first model, and written past its end by a model with more bones.
- **Sun flare.** The render thread read the scene of a battle that the logic thread had just ended.
- **Render lock.** Functions that load or change textures do `leave(render); enter(resources); enter(render)` and assume that their thread holds the render lock. If it does not, `leave` does nothing and `enter` takes it once too often. Later the logic thread waits for the render thread, which waits for that lock: the game stands still for ever. The port ignores the extra `enter` when the `leave` before it had nothing to release.
- **Flip of textures** that are not whole blocks, and of DXT5: see [Image quality](#image-quality).

## How we test

- **Differential tester.** Recompiled functions run side by side with the original binary on x86 and their results are compared.
- **x86 and AArch64 Linux builds.** The whole recompiled game runs on a PC (natively and under QEMU) before anything goes to the console.
- **GL trace recorder and replayer.** Frames from the original game are recorded on the PC and replayed on the console through Mesa and through deko3d, then compared with screenshots.
- **deko3d mock.** A PC implementation of deko3d that checks GPU hazards and command-memory overruns.
- **Tour builds** on the console with a profiler, for FPS, frame times, GPU time, memory and load times. The tour can keep the player in the thickest of the fight (where most soldiers of both sides are within 10 m) or 70 m beside it, and switch a change on and off within one battle.
- **Journal.** With a folder `sdmc:/switch/warband/play` on the card the game writes a line every second (FPS, worst frame, time per thread, men alive and near, objects drawn, GPU, free memory) and call stacks of both main threads. `tools/prof/playprof.py` reads it.
- **Side by side.** `WN_OPS_CHECK`, `WN_AI_CHECK`, `WN_PAR_FB_CHECK` and `WN_SORTCHECK` run the original beside each native replacement and compare.
- **Sanitizers.** Battles under AddressSanitizer and ThreadSanitizer; a stress test for the texture queue (`tools/tests/tex_loader_stress.c`).

## Timeline

| Date (2026) | Milestone |
|---|---|
| Nov 27 | Feasibility study on hardware: recompilation chosen over emulation |
| Nov 28 | Whole binary recompiled; first boot on Switch (Mesa, no sound): menu at 60 FPS |
| Nov 29 | deko3d renderer runs battles; threads on separate cores |
| Dec 3 | MSAA 4x; Switch-style launcher and remappable controls |
| Dec 7 | uam ported to Mesa 20.1: yellow horses and dotted shadows fixed |
| Dec 9 | Particle noise fixed; no known visual differences from PC |
| Dec 10 | Render thread and sound stalls removed: +16% in one day; -O3 |
| Dec 11 | PGO: +7–9% |
| Dec 12 | Render buffers on 3 cores; ordered data pack; faster windows and towns |
| Dec 13–17 | Water fixed (ripples, DXT5 flip); HD textures on by default |
| Dec 17–19 | Collision and scene caches, allocator, music and coat-of-arms hitches |
| Dec 20 | First public release |
| Dec 22–25 | Mods run on the console; big battles: native scripts and AI loops; 280 MB less memory |
| Dec 28 | Dotted lines of Deus Vult found and fixed |
| Dec 29 | Pendor above 30 FPS in the thick of it; battles start in 1–2 s; menus with the d-pad |
