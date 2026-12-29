# Playing mods

This guide takes you from a mod in the Steam Workshop to that mod on your Switch. The example is **Prophesy of Pendor**; every other mod works the same way.

**In short:** the game is built once. For each mod you run one command on the PC, copy one folder to the card, and choose the mod in the launcher. Nothing is compiled again for a mod.

```sh
./build.sh /path/to/WARBAND_DIR --no-mesa                      # once
./mod.sh /path/to/workshop/content/48700/875202420 Pendor      # once per mod
# copy out/sd/ to the root of the SD card
```

---

## Which mods

These have been played on a real console:

| Mod | Workshop page | `NAME` and options for `mod.sh` | Space on the card |
|---|---|---|---|
| Prophesy of Pendor 3.9.5 | [875202420](https://steamcommunity.com/sharedfiles/filedetails/?id=875202420) | `Pendor` | ~2.2 GB |
| 1429: La Guerre de Cent Ans | [3456828841](https://steamcommunity.com/sharedfiles/filedetails/?id=3456828841) | `1429` | ~2.2 GB |
| Crusader: Deus Vult | [2042621577](https://steamcommunity.com/sharedfiles/filedetails/?id=2042621577) | `DeusVult` | ~1.9 GB |
| A Clash of Kings | [1397121559](https://steamcommunity.com/sharedfiles/filedetails/?id=1397121559) | `ACOK --no-pack` | ~3 GB |
| The Last Days | [299974223](https://steamcommunity.com/sharedfiles/filedetails/?id=299974223) | `TLD --no-pack` | ~2 GB |
| Star Wars Conquest | [742671195](https://steamcommunity.com/sharedfiles/filedetails/?id=742671195) | `StarWars --no-pack` | ~0.5 GB |

These are the settings we played with. `--no-pack` leaves out `mod.pack` (step 3): for the last three we have only played with the mod's own files.

We used the Workshop versions of December 2026. Your PC needs the same space again while you prepare a mod.

- **Other mods** may work, we have not tried them. Start with `--no-pack`. Tell us in the [issues](https://github.com/SazukinPavel/warband-nx/issues) how it went.
- **Mods that need the Warband Script Enhancer (WSE) do not work.** It is a Windows program that changes the Windows game.
- A mod from another site works the same way if it is a normal mod folder with `module.ini` in it. We have only used Workshop ones.

## Step 1. Build the game

Follow [BUILDING.md](BUILDING.md), sections 1 to 4. You need the result, the folder `out/`, before you prepare a mod. Start the game without mods once, so you know that everything works.

## Step 2. Get the mod

1. Open the mod's Workshop page (links above) and press **Subscribe**. Steam downloads it.
2. Find the folder. It has the number of the page as its name:

| Your PC | Folder |
|---|---|
| Linux | `~/.steam/steam/steamapps/workshop/content/48700/875202420` |
| Linux, Steam from snap | `~/snap/steam/common/.local/share/Steam/steamapps/workshop/content/48700/875202420` |
| Windows, seen from WSL2 | `/mnt/c/Program Files (x86)/Steam/steamapps/workshop/content/48700/875202420` |

If Steam keeps the game on another disk, look in `steamapps/workshop/content/48700/` there.

3. Check that `module.ini` lies directly in that folder. That is the folder `mod.sh` wants.

You do not have to copy the mod anywhere on the PC, and you do not have to put it into the game's own `Modules` folder.

## Step 3. Prepare it

In the folder of this repository:

```sh
./mod.sh "/path/to/workshop/content/48700/875202420" Pendor
```

- **`Pendor`** is the name the mod gets on the card and in the launcher. Letters, digits, `.`, `_` and `-`, no spaces. Without a name it would be called `875202420`.
- Keep the quotes when the path has spaces.
- **Keep the name for ever:** the saves of a mod are stored under it.

It does three things and changes nothing in your Steam folder:

1. copies the mod to `out/sd/switch/warband/Modules/Pendor/`
2. makes `mod.pack` there: textures, models and sounds in one file. With it Pendor's menu came after 46 s instead of 76 s. `--no-pack` skips this
3. for a mod with shaders of its own (The Last Days, Star Wars), compiles them into `dkshaders/`

At the end it says `done: copy ...`. Repeat this step for every mod you want. They can all be on the card together.

## Step 4. Copy it to the card

- **First time:** copy everything in `out/sd/` to the root of the card. The mods are already in it.
- **The game is on the card already:** copy only `out/sd/switch/warband/Modules/Pendor/` to `/switch/warband/Modules/`.

It must look like this:

```
sdmc:/switch/warband/Modules/Native/
sdmc:/switch/warband/Modules/Pendor/module.ini
sdmc:/switch/warband/Modules/Pendor/mod.pack
sdmc:/switch/warband/Modules/Pendor/...
```

These are many small files, so a card reader is much faster than a wireless copy.

## Step 5. Play

1. Hold **R** while starting any game, open **Mount & Blade: Warband** in the homebrew menu.
2. On the first screen of the launcher press the d-pad **up or down** until the line at the bottom says **Module: Pendor**. The choice is saved. The line is there only when at least one mod is on the card.
3. Press **+**.

From Play to a usable main menu it took on our console: Deus Vult 30 s, 1429 36 s, Star Wars 38 s, Pendor 48 s, The Last Days 63 s, A Clash of Kings 90 s. The last two and Star Wars were measured without `mod.pack`. The very first start of a mod takes longer: the game notes the headers of all its sounds.

**Settings that matter for mods** (launcher, *Graphics*):

- **Battle size limit** is 300. More men means fewer FPS.
- **HD textures** off saves about 260 MB of memory. Try it first if a big mod is unstable.

---

## Saves

- Every mod has saves of its own: `sdmc:/switch/warband/home/.mbwarband/Savegames/<NAME>/`. Copy that folder to back them up.
- Building, preparing and copying never touch them: `out/sd/` contains no saves and no settings.
- Moving a save from the PC game to the Switch: not tested. The Linux game keeps them in `~/.mbwarband/Savegames/<NAME>/`; keep a copy if you try.
- When a mod gets a new version, its authors say whether old saves still work. Back them up before you update.

## Updating

**A mod got a new version:** run the same `mod.sh` command again. On the card delete `Modules/Pendor/` and copy the new folder. Do not copy it over the old one: files the new version no longer has would stay.

**This port got a new version, or you have the first release:**

```sh
git pull
./build.sh /path/to/WARBAND_DIR --no-mesa
```

1. If your `out/` is from the first release, that is fine: the script notices what is out of date and makes it again.
2. Copy `out/sd/` over the files on the card. Saves (`home/`), launcher settings (`controls.txt`), your layouts (`controls/`) and the mods on the card stay.
3. `build.sh` empties `out/sd/`, so mods prepared earlier are gone **there**, not on the card. The script tells you their names. You need `mod.sh` again only if you want them in `out/sd/`, or for a mod with shaders of its own after such an update.

## When something goes wrong

| What you see | What to do |
|---|---|
| `module.ini is missing: not a Warband mod folder` | Give the folder that contains `module.ini`, not the one above it. |
| `run build.sh first` | `build.sh` has not finished, or it used another `--out`. Give `mod.sh` the same `--out`. |
| `the name "...": use Latin letters...` | Put a name without spaces after the path: `./mod.sh "/path" Pendor`. |
| `some shaders of this mod did not compile` | The mod still works; what uses these shaders is not drawn. Please send us `out/work/mods/NAME/shaders.log`. |
| No line **Module** in the launcher | No mod was found. `module.ini` must be at `/switch/warband/Modules/NAME/module.ini`, not one folder deeper. |
| Objects or parts of the menu are invisible | The mod was copied by hand. Prepare it with `mod.sh`, which compiles its shaders. |
| The mod starts very slowly every time | Without `mod.pack` that is normal for a big mod. With it: it may belong to another version of the mod. Run `mod.sh` again and copy the whole folder. |
| The game closes while loading a big mod | Start it in title mode (hold **R** on a game), not from the album. Then try HD textures off. |
| My saves are gone | The folder on the card has another name than before. Rename it back. |
| Anything else | [Open an issue](https://github.com/SazukinPavel/warband-nx/issues) with the mod's name and `/switch/warband/wn_log_dk.txt`. |

## What we have not tested

- Building or preparing mods on Windows with WSL2. It should work, because everything runs in Docker.
- Mods and versions other than the six above.
- `mod.pack` for A Clash of Kings, The Last Days and Star Wars on the console. Leave out `--no-pack` if you want to try it; it should make their start faster. If something is wrong, delete `mod.pack` on the card: the game then reads the mod's own files.
- Saves from the PC game.
