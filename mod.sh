#!/bin/bash
# mod.sh MOD_DIR [NAME] [--no-pack] [--out DIR]
#
# Prepares a Warband mod (module) for the SD card: run it once for each mod, after build.sh.
#
#   MOD_DIR   the mod's folder (the one with module.ini), for example from the Steam Workshop:
#             .../steamapps/workshop/content/48700/<number>
#   NAME      the folder's name on the card and in the launcher (default: MOD_DIR's own name)
#   --no-pack without mod.pack: the game reads the mod's own files, as we played A Clash of Kings, The Last Days and
#             Star Wars (docs/MODS.md); starts slower, takes less space
#   --out DIR the same output folder as build.sh (default ./out)
#
# Makes <out>/sd/switch/warband/Modules/NAME: the mod's files, mod.pack (its textures, models and sounds in one file,
# starts faster) and, for a mod with shaders of its own (GLShadersOptimized), dkshaders. Needs only Docker.
# Everything is made from your copy of the mod: don't publish it.
set -euo pipefail
ROOT=$(cd "$(dirname "$0")" && pwd)
OUT=$ROOT/out MOD= NAME= PACK=1
while [ $# -gt 0 ]; do
    case $1 in
        --out) OUT=$2; shift ;;
        --no-pack) PACK=0 ;;
        -h|--help) sed -n '2,16p' "$0"; exit 0 ;;
        -*) echo "unknown option $1" >&2; exit 2 ;;
        *) if [ -z "$MOD" ]; then MOD=$(cd "$1" && pwd); else NAME=$1; fi ;;
    esac
    shift
done
[ -n "$MOD" ] || { sed -n '2,16p' "$0"; exit 2; }
[ -f "$MOD/module.ini" ] || { echo "$MOD/module.ini is missing: not a Warband mod folder" >&2; exit 1; }
NAME=${NAME:-$(basename "$MOD")}
[[ $NAME =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ ]] && [ ${#NAME} -lt 64 ] || { echo "the name \"$NAME\": use Latin letters, digits, . _ - and no spaces, for example Pendor: ./mod.sh MOD_DIR NAME" >&2; exit 1; }
[ "${NAME,,}" != native ] || { echo "Native is the game itself: give the mod another name" >&2; exit 1; }
OUT=$(cd "$OUT" 2>/dev/null && pwd) || { echo "no output folder: run build.sh first" >&2; exit 1; }
[ -f "$OUT/work/shaders.done" ] && [ -d "$OUT/sd/switch/warband" ] || { echo "$OUT: run build.sh first" >&2; exit 1; }
D=$OUT/sd/switch/warband/Modules/$NAME W="$OUT/work/mods/$NAME"
tools() { docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -v "$ROOT:$ROOT:ro" -v "$OUT:$OUT" -v "$MOD:$MOD:ro" -w "$ROOT" warband-nx-tools "$@"; }

echo "== files -> $D"
rm -rf "$D" "$W"; mkdir -p "$D" "$W"
cp -rL "$MOD/." "$D/"
chmod -R u+w "$D"
if [ $PACK = 1 ]; then
    echo "== mod.pack"
    tools python3 tools/nxmodpack.py "$MOD" "$D/mod.pack" --name "$NAME"
else
    rm -f "$D/mod.pack"
fi
if [ -d "$MOD/GLShadersOptimized" ]; then
    echo "== shaders of the mod"
    tools python3 tools/dk/game_programs.py "$MOD" "$W/progs"
    tools env WN_UAM_BIN="$OUT/work/uam/build/uam" python3 tools/dk/glsl2dk.py --water-smooth "$W/progs" "$W/dkshaders" | tee "$W/shaders.log"
    grep -q ' 0 failed compiles' "$W/shaders.log" || echo "some shaders of this mod did not compile (see $W/shaders.log): what uses them will not be drawn" >&2
    tools python3 tools/dk/merge.py --only-new "$D/dkshaders" "$OUT/work/dkshaders" "$W/dkshaders"
fi
du -sh "$D" | sed 's/^/card: /'
echo "done: copy $D to switch/warband/Modules/ on the SD card, then choose \"$NAME\" in the launcher (Module)"
