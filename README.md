<div align="center">

# Warband NX

**A native Nintendo Switch port of Mount & Blade: Warband.**
Not an emulator, not Wine, not a translator running at runtime: the game's own Linux x86-64 code, statically recompiled to ARM64 and running on the Switch as a native program.

![A Nord town on Nintendo Switch](docs/media/town-day.jpg)

**60 FPS in towns and in typical battles · Workshop mods · battles of up to 300 · menus with the d-pad · MSAA 4x · HD textures**

[Mods](#mods) · [Controls](#controls) · [Performance](#performance) · [Quick start](#quick-start) · **[Web installer (Beta)](docs/WEB_INSTALLER.md)** · **[Playing mods](docs/MODS.md)** · [Build guide](docs/BUILDING.md) · [How it was made](#how-we-did-it) · [Technical deep dive](docs/TECHNICAL.md)

</div>

> **No game files are included and no prebuilt binaries are distributed.**
> You need your own copy of Mount & Blade: Warband (Linux version, from Steam). The build turns *your* copy into a Switch homebrew app on *your* PC.

---

## What's new

- **Mods** from the Steam Workshop, chosen in the launcher: six are played on the console, from Prophesy of Pendor to Star Wars
- **Menus without a mouse**: the d-pad walks menus, inventory, party and conversations, in every control layout
- **Bigger battles**: Native runs at 48–59 FPS with 100 vs 100 in the thick of the fight; Pendor holds 32 FPS on average in the heaviest scenes with up to 249 men alive
- **A battle starts in 1–2 s instead of about 6 s** of stutter
- **A cleaner picture**: no more dotted lines on desert ground and on the world map, no white boxes instead of trees
- FPS counter, battle size limit, less memory used, several engine crashes and a hang fixed

---

## Mods

| | |
|---|---|
| ![Prophesy of Pendor](docs/media/mod-pendor.jpg) | ![1429](docs/media/mod-1429.jpg) |
| **Prophesy of Pendor**: an army of 250 before the charge | **1429: La Guerre de Cent Ans**: English against French |
| ![The Last Days](docs/media/mod-tld.jpg) | ![A Clash of Kings](docs/media/mod-acok.jpg) |
| **The Last Days** (of the Third Age): Gondor against Harad | **A Clash of Kings**: 100 vs 100 |
| ![Star Wars Conquest](docs/media/mod-starwars.jpg) | ![Crusader: Deus Vult](docs/media/mod-deusvult.jpg) |
| **Star Wars Conquest**: Jedi at the temple | **Crusader: Deus Vult**: Jerusalem against Byzantium |

*All pictures are from the console, handheld, with the launcher's FPS counter on. The mods are not ours and are not included: they belong to their authors, get them from the Steam Workshop. The names of the worlds they are set in belong to their owners.*

### How to add a mod

> 📖 **Step by step: [docs/MODS.md](docs/MODS.md)**, with links to the six mods, the space they need, saves, updates and what to do when something goes wrong.

1. **Build the game once** ([Quick start](#quick-start)).
2. **Subscribe** to the mod in the Steam Workshop.
3. **Prepare it** with one command. It packs textures and sounds for a faster start and compiles the mod's own shaders:
   ```sh
   ./mod.sh "/path/to/steamapps/workshop/content/48700/875202420" Pendor
   ```
4. **Copy** `out/sd/switch/warband/Modules/Pendor/` to `/switch/warband/Modules/` on the card.
5. **Choose it** on the launcher's first screen with the d-pad: **Module: Pendor**.

The game is not compiled again for a mod. Every mod has its own saves, and several mods can be on the card together.

What the port does for mods: FLAC and MP3 sounds, materials of the base game that a mod leaves out, long sounds played from the card instead of filling the memory, and exact native versions of the scripts that compare every soldier with every other one.

---

## Controls

Pick a layout in the launcher before the game starts: **Controls → Layout**. The choice is saved.

- **In menus, the inventory, the party screen and conversations** the d-pad moves from item to item **in every layout**. Press the selected item with whichever button your layout uses for the left mouse click (ZR in the Steam layouts, A in the console layout). The left stick moves the cursor and ignores small stick drift. The touch screen works too, and the Switch keyboard opens by itself when a name has to be entered.
- **On the world map and in battle** the buttons are those of the chosen layout.

| Layout | What it is |
|---|---|
| **Steam: Keyboard (WASD) and Mouse** | The default, modelled on the game's official Steam layout. D-pad: keys 1–4 |
| **Steam WASD + d-pad: army orders** | The same, with orders on the d-pad: up F1 movement, right F2 formation, down F3 fire, left F4 other |
| **Console (like PS4 / Xbox)** | A selects, B goes back; its own buttons for the map, the inventory and orders |
| **My layout (edited here)** | Any button changed in the launcher |
| **Your own `.vdf` files** | Steam controller configurations placed in `/switch/warband/controls/` |

<details><summary><b>All battle buttons, and the console layout on the map, in the inventory and for orders</b></summary>

Face buttons in the Steam layouts are matched by position by default, so Steam's A is the bottom button, marked B on a Switch. *Controls → Face buttons* switches to matching by label. The console layout always goes by label.

| | Steam layouts (Steam names) | Console layout (Switch labels) |
|---|---|---|
| Left stick | Move | Move |
| Right stick | Look | Look |
| ZR / ZL | Attack / defend | Attack / defend |
| R / L | Next / previous weapon | Weapon / shield |
| A | Jump | Jump |
| B | Kick | Kick |
| X | First person view | Use, talk |
| Y | Use, talk | Weapon mode |
| Left stick click | Zoom | First person view |
| Right stick click | Attack | Zoom |
| − | Leave, scores | Leave, scores |
| + | Menu | Menu |

Console layout:

- **Map:** the right stick turns and zooms the camera, B returns it to your party, hold Y to wait, hold ZR to pass time faster, X opens the camp. D-pad: up inventory, right party, down character, left quests.
- **Inventory:** L / R switch sides, X moves an item to the other side, Y wears it or takes it off.
- **Orders:** any d-pad press opens the list, up / down choose, A gives the order, B goes back, left / right or L / R switch the group of orders.

</details>

**Camera speed** and **Cursor speed (menus, map)** are set separately. **Combos** (hold one button, press another) can be added in the launcher. Ready-made: hold L and use the d-pad for keys 1–4 in battle, or hold L and click in menus for Ctrl + click.

---

## Performance

Handheld, 1280×720, MSAA 4x, HD textures on, vsync 60. Switch OLED with the Horizon OC default handheld profile: CPU 1224 MHz in battles (stock is 1020 MHz), 1020 MHz on the map and in towns, GPU 614 MHz. The port itself never changes clocks; at stock clocks expect battles to be slower.

### Battles, in the thick of the fight

The player stands where the most soldiers are, the hardest place there is. Measured by an automatic tour on the console.

| Game | Battle | FPS |
|---|---|---|
| Native | 100 vs 100 | 48–59 |
| Prophesy of Pendor | up to 249 men alive on the field | 32 on average in the heaviest scenes, 35–42 otherwise |
| Prophesy of Pendor, 70 m beside the fight | the same battle | 48 |
| 1429: La Guerre de Cent Ans | 100 vs 100 | 43–60 |
| Crusader: Deus Vult | 100 vs 100 | 43–59 |
| The Last Days | about 90 vs 90 | 42–60 |
| Star Wars Conquest | 78 men | 45–60 |
| A Clash of Kings | 100 vs 100 | 31–50 |

### From the first picture of a battle to a steady FPS

| Game | Before | Now |
|---|---|---|
| Prophesy of Pendor | about 6 s | about 2 s |
| A Clash of Kings | about 6 s | about 1.5 s |
| The Last Days | about 6 s | about 2 s |
| 1429 | about 5.5 s | about 1 s |

### Native, the first release

<details><summary>Measured in December on the first release, not repeated since</summary>

| Scene | Average FPS | 1% low | GPU time per frame |
|---|---|---|---|
| World map | 60.0 | 58.1 | 8.3 ms |
| Town / castle | 60.0 | 58.0–58.7 | 7.9–8.3 ms |
| Town street (Sargoth) | 60.0 | 41.1 | 13.2 ms |
| Custom battle (Oasis) | 60.1 | 54.5 | 9.7 ms |
| Battle, 60 vs 60 | 59.8 * | 44.2 * | 14.5 ms * |
| Battle, 75 vs 75 | 57.0 | 49.6 | 10.0 ms |
| Battle, 100 vs 100 (stress test) | 37.7 * | 32.6 * | 14.9 ms * |
| Battle, 150 vs 150 (stress test) | 24.7 * | 18.8 * | 16.2 ms * |

\* Measured on the Dec 12 build. The first release was faster in every scene that was re-measured (75 vs 75: 51.8 → 57.0 FPS, GPU 14.3 → 10.0 ms).

| Loading | Time |
|---|---|
| Launch → main menu | 28.7 s (menu usable after 18.7 s) |
| Load a save | 1.05 s |
| Enter a battle | 0.79 s first time, ~0.37 s after that |
| Enter a town street | 1.19 s |

</details>

Peak memory use of Native is about 2.3 GB of the ~3.2 GB available to homebrew in title mode; the biggest mods come close to 3 GB.

---

## Tests

Nothing here is measured by eye. The same scripts play the game on the console and on a PC.

- **On the console**, an automatic tour loads a save, starts a battle, puts the player into the thick of it and writes down every second: FPS, the time of each thread and of the GPU, men alive, free memory. The numbers above come from these logs. Eight tours of the last two test builds, no crash.
- **On the PC**, a build of the same code draws through a checker of the GPU commands. The seven games of the table were played in turn for this release: 28 battles, 71.9 million draw calls, no crash and no error.
- **Exactness**: where the port replaces a piece of the game by a faster one, a test build runs both and compares the results. More than 3 billion script operations were compared while this version was made, with 0 differences.
- **Memory**: battles under AddressSanitizer, 0 reports.

---

## Screenshots

Taken by hand on the console, in handheld mode (1280×720, MSAA 4x, HD textures).

| | |
|---|---|
| ![Desert battle in Prophesy of Pendor](docs/media/pendor-battle.jpg) | ![World map of Prophesy of Pendor](docs/media/pendor-map.jpg) |
| **Prophesy of Pendor, a battle in the desert.** Archers and riders before the armies meet, 60 FPS. | **Prophesy of Pendor, the world map** near Singal. |
| ![Launcher home screen](docs/media/launcher.jpg) | ![Controls settings](docs/media/controls.jpg) |
| **Launcher.** Play, Controls, Graphics. The lines below show the control layout, the anti-aliasing and the module. | **Controls.** Layout, face buttons by position or by label, camera and cursor speed, and every button. |
| ![Graphics settings](docs/media/graphics.jpg) | ![Inventory](docs/media/inventory.jpg) |
| **Graphics.** Anti-aliasing, HD textures, FPS counter, battle size limit and the game's own settings. | **Inventory.** The d-pad moves the frame from item to item. |
| ![Party screen](docs/media/party.jpg) | ![Nord town in the evening](docs/media/town-evening.jpg) |
| **Party.** The same d-pad, one line at a time. | **A Nord town at dusk**, Native. |

---

## What works

- The full game: campaign, world map, towns, castles, sieges, custom battles, saves
- [Mods](#mods), chosen in the launcher, and [menus with the d-pad](#controls) in every control layout
- **Battle size limit** (300 by default) and an **FPS counter** in the launcher
- Native renderer on **deko3d** (the Switch's own low-level graphics API), with a Mesa/OpenGL build as a fallback
- **MSAA 4x** anti-aliasing, the same edge quality as the PC version
- **HD textures** (`TexturesHD`), on by default, switchable in the launcher
- Full sound and music, including 3D positional sound
- All game languages: English, German, French, Spanish, Polish, Czech, Hungarian, Turkish, Russian, Chinese (simplified and traditional), Italian, Portuguese, Japanese
- A Switch-style **launcher** for graphics and controls, driven by stick, d-pad or touch
- **Fully remappable controls**, button combos, touch screen, and the Switch keyboard for text fields
- Uses all three CPU cores available to games

---

## Quick start

> 🌐 **Web Installer (Beta):** want to build without Docker or a command line? Try **[sazukinpavel.github.io/warband-nx](https://sazukinpavel.github.io/warband-nx/)** ([guide & how it works](docs/WEB_INSTALLER.md)). It compiles your own Steam Linux 1.174 copy locally in the browser using devkitA64 GCC 15.2.0 in WebAssembly (~20–35 min, no uploads, no prebuilt binaries). It is still in **Beta** — if anything goes wrong, use the Docker build below.

> 📖 **Full Docker build guide: [docs/BUILDING.md](docs/BUILDING.md)**

You need:

1. A Nintendo Switch running [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) custom firmware
2. Mount & Blade: Warband **on Steam**, Linux version 1.174 (Steam can download the Linux depot on any OS, see the build guide)
3. A PC with Docker and ~8 GB of free disk space (Linux; Windows with WSL2 should work too, we have not tested it)

Then:

1. **Get the game files** from your Steam copy
2. **Build** the port with one script, inside the devkitPro Docker image. The script recompiles the game code, compiles the shaders and packs the game data
3. **Copy** `out/sd/` to the root of your SD card (it already holds the game files from your copy)
4. **Add mods**, if you like: [docs/MODS.md](docs/MODS.md)
5. **Launch** it from the homebrew menu in **title mode** (hold R while starting any game), not from the album

Step-by-step instructions: **[docs/BUILDING.md](docs/BUILDING.md)**.

---

## How we did it

> 🔧 **Full technical write-up: [docs/TECHNICAL.md](docs/TECHNICAL.md)**

Warband was never released for any ARM device. Getting it to run, and then to run well on a handheld from 2017, took a long list of problems and fixes. Here are ten of the most interesting ones. **[All 26 are in the technical write-up](docs/TECHNICAL.md#every-problem-one-by-one).**

### 1. Recompiling the game instead of emulating it
**Problem.** The only versions of Warband are x86 (Windows, macOS, Linux). Running x86 code on the Switch's ARM CPU through an emulator or a runtime translator (Box64, FEX) costs a large part of the CPU, and the CPU is exactly what large battles need.
**Solution.** We wrote a static recompiler (the "lifter"). It reads the Linux `mb_warband_linux` binary and turns all **15,281 functions** into C code, which the regular Switch compiler then turns into native ARM64 code. Virtual calls, jump tables, C++ exceptions and thread-local storage are all handled.
**Result.** The recompiled game logic runs only 7–10% slower than the original binary on the same x86 PC. On the Switch it is simply a native program. [Details →](docs/TECHNICAL.md#the-recompiler)

### 2. Rendering on deko3d instead of OpenGL
**Problem.** The game draws with OpenGL. On the Switch the only OpenGL is Mesa, and in a big battle the driver alone burned about 38 ms of CPU per frame just to submit ~3,500 draw calls. That is more than a whole frame at 30 FPS.
**Solution.** A translation layer from the ~64 OpenGL functions the game uses to **deko3d**, the Switch's native low-level graphics API. Shaders are compiled ahead of time on the PC. Compressed DXT textures go to the GPU as they are.
**Result.** The same 3,500 draw calls cost 1.2 ms instead of 38. Battles became 21–24% faster than on Mesa at the same moment, and the gap grew to 34–38% as the renderer matured. [Details →](docs/TECHNICAL.md#the-renderer)

### 3. A better shader compiler
**Problem.** On deko3d some horses turned bright yellow and shadows had flickering dots. Textures, shaders and shadow maps were all byte-identical to the PC version.
**Solution.** The culprit was the shader compiler. deko3d's compiler (uam) is built on a 2019 version of Mesa's NVIDIA code generator, which produced wrong code for some of Warband's shaders. We ported uam onto the code generator of **Mesa 20.1**.
**Result.** Yellow horses and shadow dots disappeared at once, with no change to the game's shaders. [Details →](docs/TECHNICAL.md#shaders)

### 4. Running mods at all
**Problem.** Mods crashed, were missing sounds, or did not draw some objects. Three different reasons: mods bring FLAC and MP3 sounds (Prophesy of Pendor alone has 866 FLAC files), some bring shaders of their own, and some hit crashes that, as far as we can tell, the original Linux game has too.
**Solution.** The sound engine decodes FLAC and MP3. `mod.sh` compiles a mod's own shaders on your PC, 68 programs for The Last Days and 11 for Star Wars. Two engine bugs are fixed: the buffer for a skeleton's bone matrices was allocated once, for the first model's number of bones, and overflowed with a bigger one; and the sun flare was drawn from a scene that had just been deleted.
**Result.** Six large mods run on the console. A mod is chosen in the launcher. [Details →](docs/TECHNICAL.md#mods)

### 5. Dotted lines on the desert and the world map
**Problem.** In Crusader: Deus Vult the sand and the world map were covered with dotted diagonal lines. Blending, anti-aliasing and shaders were all innocent.
**Solution.** It was the size of one texture: 2028×2028, which is 1014×1014 at the game's normal detail. Compressed textures are made of 4×4 blocks, and 1014 is not a whole number of them. Two bugs met here. The game turns every texture upside down after loading it and counted 253 blocks in a row instead of 254, so each row slipped and the transparent edge of the picture ran through it as slanted lines. As far as we can tell from its code, the original Linux game does the same. And our renderer rounded the picture up to 1016 and showed those edge pixels at every repeat. Such textures are now turned over by our own code, and the pixels past the edge repeat the picture's last ones.
**Result.** The lines are gone, checked in the desert and at four places of the world map on the console. 14,822 textures of the game and our test mods were checked on the PC: 0 wrong. The same family of bugs had also made walls with HD textures black. [Details →](docs/TECHNICAL.md#textures-that-are-not-whole-blocks)

### 6. Fitting big mods into 3.2 GB
**Problem.** Big mods came within a hair of the memory limit. A Clash of Kings had 36 MB left in a battle.
**Solution.** We looked for memory that nobody uses:
- **Long sounds.** Decoded to raw samples, 15 MP3 files of A Clash of Kings took **385 MB**, and 1429's took 142 MB. Sounds over 2 MB are now played from the card, like music.
- **Empty lists.** Every scene has lists of troops for each entry point. Pendor's come to 188,000 lists, nearly all empty for the whole game, and the C++ library gives each one 512 bytes at once: about **95 MB** of nothing. Empty ones now share their memory.
- **Sound buffers** are exactly as big as the sound, and **GPU memory** comes in blocks of 32 and 16 MB instead of 128, and of 4 MB when little is left.
- **The file cache** gives way when a mod needs the room, and gives everything back if memory ever runs out.

**Result.** 280 MB less in Pendor on the PC from the lists, buffers and blocks alone. A Clash of Kings now has at least 128 MB free in a big battle instead of 36. It is still the tightest mod. [Details →](docs/TECHNICAL.md#memory)

### 7. Battles that freeze every three seconds
**Problem.** In big battles the game stopped for about half a second every 3 seconds.
**Solution.** A script of the game compares every soldier with every other one to work out morale: with 500 soldiers that is 250,000 pairs of 20–40 script operations each. Pendor's formation script does the same once a second. The port recognises these loops and computes the same result natively; the most frequent script operations are native too.
**Result.** On the PC the formation loop went from 37 to 1.5 ms. On the console, in the same battle of 251 against 596, the worst 1% of frames went from 447 to 178 ms. More than 3 billion operations were compared with the original: 0 differences. [Details →](docs/TECHNICAL.md#battles)

### 8. 30 FPS in the thick of a Pendor battle
**Problem.** With 250 men on the field Pendor ran at 25–28 FPS where it matters, in the middle of the fight.
**Solution.** Many small things, each measured:
- Skeletons are animated on the two other cores **while** the scene is still being walked through, not after it.
- Particle systems that are doing nothing (most of them) take a short native path.
- The next soldiers, bones and particles are fetched into the CPU's cache before they are needed. A soldier is 37 KB of data scattered in memory, and the Switch waits long for each miss.
- Riderless horses no longer look for friends and enemies: every one of them searched all soldiers, twice a frame.

**Result.** In the heaviest scenes, with the same number of men and objects on screen, **27.3 → 31.8 FPS**. Seconds below 30 FPS in the thick of it: from 31 of 54 to 2 of 70. [Details →](docs/TECHNICAL.md#battles)

### 9. Six seconds of stutter when a battle starts
**Problem.** After a battle had loaded, the game stood still again and again for about 6 seconds.
**Solution.** Call stacks recorded on the console showed both main threads waiting for the SD card. The game asks "is this texture there?" by opening and closing the file, and with our packs and cache each such open read and unpacked the **whole texture**. The background thread that really loads textures also kept its queue locked while reading, so everyone else waited for that too. Now the question is answered from the folder listing in memory, the file is read once, in the background, and the queue is free meanwhile.
**Result.** Pendor 6 → 2 s, A Clash of Kings 6 → 1.5 s, The Last Days 6 → 2 s, 1429 5.5 → 1 s, and more memory free at the start of a battle. One pause of 1–2.5 s at the very end of loading is left. [Details →](docs/TECHNICAL.md#the-start-of-a-battle)

### 10. Menus without a mouse, and a cursor that holds still
**Problem.** The cursor trembled and flew past small buttons, and walking a menu needed the stick. Our first try, a separate highlight moved by the buttons, was unusable on a real console: a stick that rests a little off its centre moved the hidden cursor and threw the selection away.
**Solution.** The cursor is now the only selection there is. The d-pad moves *it* to the next item, whatever the sticks do, in every layout. A light push of the stick is slow, slanting moves keep their direction, small drift is ignored, and full speed comes after a third of a second.
**Result.** Menus, inventory, party and conversations work with the d-pad in all layouts, and there is a new layout after the console versions. The idea and the code that reads the game's menus come from [nclalperen](https://github.com/nclalperen/warband-nx). [Details →](docs/TECHNICAL.md#input)

---

## What's next

What we want to work on, in no fixed order:

- **An easier build and setup.** Today you need Docker, a command line and patience. This is the first thing to improve.
- **Smoother world maps in big mods**: single frames of 100–190 ms appear while time runs, and we do not know the cause yet.
- **More room for the heaviest mods**: memory and GPU time in A Clash of Kings.
- **More mods tested.** Tell us in the issues which one you would like to see.

---

## Good to know

- All performance numbers are from handheld mode. Docked mode (TV over HDMI) works as well.
- Very large battles are limited by the CPU, those of A Clash of Kings by the GPU. The launcher limits the size of a battle to 300 men; more is possible, and slower.
- Some busy town streets are limited by the GPU and can dip to around 41 FPS for a moment.
- The build needs the Steam Linux version 1.174 of the game, because the recompiler is made for that exact binary.
- Mods that need the Warband Script Enhancer (WSE) cannot work. Mods not in the table above are untested.
- Single-player only.
- Launch it in title mode (hold R while starting any game); the album (applet mode) does not give homebrew enough memory.

## Known issues

- On the world map of big mods single frames of 100–190 ms can appear while time runs. The cause is not known yet.
- A Clash of Kings comes close to the memory limit: 128 MB were left free in a big battle.
- One pause of 1–2.5 s is left at the very end of loading a battle.
- Somebody reported a crash after the launcher with the Status Monitor overlay on. We could not find the cause; try without the overlay if it happens to you.

---

## Legal

This is an unofficial fan project. It is not affiliated with, authorized or endorsed by TaleWorlds Entertainment or Nintendo. "Mount & Blade" and "Warband" are trademarks of TaleWorlds Entertainment.

**This repository contains only original code** (the recompiler, the Switch runtime, the renderer, the launcher and tools). It contains no game code, no game assets and no recompiled output. To use it you must own a legitimate copy of the game; the build generates everything game-specific on your own computer from your own copy. Please do not share built `.nro` files or packed game data, because they contain TaleWorlds' code and assets.

The original code in this repository is released under the [MIT License](LICENSE). Third-party components are listed in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

---

## Thanks

- [Habluer](https://github.com/Habluer) for the build and launcher fixes: the black screen when the shaders are only in `dksh.pack`, the cursor shaders missing from `build.sh`, and the button combos missing on a first start
- [nclalperen](https://github.com/nclalperen/warband-nx) for the idea of navigating menus with the d-pad, for the code that reads the game's menus, map camera, inventory and orders, and for the fix that makes the log reach the card
- [devkitPro](https://devkitpro.org/) for devkitA64, libnx and the Switch packages
- [fincs](https://github.com/fincs) and contributors for [deko3d](https://github.com/devkitPro/deko3d) and [uam](https://github.com/devkitPro/uam)
- The [Mesa](https://www.mesa3d.org/) project for the NVIDIA shader code generator and the Switch OpenGL driver
- [SDL](https://www.libsdl.org/), [zstd](https://github.com/facebook/zstd), [stb](https://github.com/nothings/stb), [Capstone](https://www.capstone-engine.org/), [pyelftools](https://github.com/eliben/pyelftools)
- The [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere) team
- TaleWorlds Entertainment, for a game that is still worth porting fifteen years later
