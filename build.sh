#!/bin/bash
# build.sh WARBAND_DIR [--no-mesa] [--no-hd] [--jobs N] [--out DIR] [--no-pgo | --pgo-use DIR | --pgo-gen]
#
# Builds the Switch port from YOUR copy of Mount & Blade: Warband 1.174 for Linux (Steam) and lays out everything
# for the SD card in <out>/sd (default ./out/sd): copy the contents of <out>/sd to the root of the card.
# Needs only Docker (and network access for the images and uam's sources). Nothing made from the game leaves
# <out>: don't publish its contents.
#
#   WARBAND_DIR   the folder with mb_warband_linux, Data, Modules, Textures, GLShadersOptimized, ...
#   --no-mesa     only the deko3d build (switch/warband_dk.nro), not the Mesa one (switch/warband.nro)
#   --no-hd       TexturesHD neither packed nor copied (saves ~370 MB on the card)
#   --jobs N      parallel compile jobs (default: all cores)
#   --out DIR     work and output folder (default ./out)
#   By default the deko3d build is optimised with the profile recorded on a console for the release build
#   (pgo/profile.tar.gz: profile-guided optimisation, +7..9% fps in battles).
#   --no-pgo      without it (only needed when you changed the code and have no profile for it yet)
#   --pgo-use DIR with your own profile instead (the .gcda files from sdmc:/switch/warband/pgo/)
#   --pgo-gen     the deko3d build records a profile instead (switch/warband_dk.nro, runs slowly): put
#                 switch/warband/bench_dk.cfg with "armies=60,100;warmup=10;seconds=40" on the card, start the game
#                 once, then copy sdmc:/switch/warband/pgo/ back and use it with --pgo-use
#
# Steps (each is skipped while its output is there and its sources are the same; delete <out>/work/<step>.done to redo one):
#   1 lift     mb_warband_linux -> C (lifter/), plus the edits of tools/par/ (several cores, data fetched ahead)
#   2 uam      deko3d's shader compiler on Mesa 20.1's code generator (tools/uam)
#   3 shaders  GLShadersOptimized -> GLSL 4.50 -> DKSH (tools/dk/game_programs.py, tools/dk/glsl2dk.py)
#   4 packs    dataz.pack (textures, models, sounds), dksh.pack, glsl.pack (tools/nxpackz.py, tools/nxpack.py)
#   5 nro      warband_dk.nro (+ warband.nro) in devkitpro/devkita64 (build/Makefile.nx)
#   6 sd       <out>/sd/switch/... with the game's files (hard links where possible)
set -euo pipefail

SHA_1174=ed567634aa6d1ed293e74917d9a23beac7d13e810cb7902e13d8f4fb9ae1849c     # mb_warband_linux, 1.174 (Steam buildid 23983102)
# the compiler the release build and its profile were made with (a profile only fits the same GCC)
DKP_IMAGE=devkitpro/devkita64@sha256:1fc388c3a0d34bd2045a6dadcb1020e069d5f876a187fd705de14b4440c00282
ROOT=$(cd "$(dirname "$0")" && pwd)
GAME= OUT=$ROOT/out MESA=1 HD=1 JOBS=$(nproc) PGO=use PGODIR=
while [ $# -gt 0 ]; do
    case $1 in
        --no-mesa) MESA=0 ;;
        --no-hd) HD=0 ;;
        --jobs) JOBS=$2; shift ;;
        --out) OUT=$2; shift ;;
        --no-pgo) PGO= ;;
        --pgo-gen) PGO=gen ;;
        --pgo-use) PGO=use; PGODIR=$(cd "$2" && pwd); shift ;;
        -h|--help) sed -n '2,25p' "$0"; exit 0 ;;
        -*) echo "unknown option $1" >&2; exit 2 ;;
        *) GAME=$(cd "$1" && pwd) ;;
    esac
    shift
done
[ -n "$GAME" ] || { sed -n '2,25p' "$0"; exit 2; }
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd); W=$OUT/work; mkdir -p "$W"
log() { printf '\n== %s %s\n' "$(date +%H:%M:%S)" "$*"; }

# ---------------------------------------------------------------- checks
for f in mb_warband_linux Data Modules Textures CommonRes Sounds GLShadersOptimized languages; do
    [ -e "$GAME/$f" ] || { echo "$GAME/$f is missing: not a Warband Linux folder" >&2; exit 1; }
done
sha=$(sha256sum "$GAME/mb_warband_linux" | cut -d' ' -f1)
[ "$sha" = "$SHA_1174" ] || { echo "mb_warband_linux is not the 1.174 Linux build this port is made for (sha256 $sha)" >&2; exit 1; }
[ $HD = 1 ] && [ ! -d "$GAME/TexturesHD" ] && { echo "no TexturesHD in $GAME: building without HD textures"; HD=0; }
command -v docker >/dev/null || { echo "docker is needed" >&2; exit 1; }

log "docker images"
docker build -q -t warband-nx-tools "$ROOT/tools/docker" >/dev/null
docker image inspect "$DKP_IMAGE" >/dev/null 2>&1 || docker pull "$DKP_IMAGE"
U="$(id -u):$(id -g)"
MOUNTS=(-v "$ROOT:$ROOT:ro" -v "$OUT:$OUT" -v "$GAME:$GAME:ro")
tools() { docker run --rm -u "$U" -e HOME=/tmp "${MOUNTS[@]}" -w "$ROOT" warband-nx-tools bash -c "$1"; }
dkp() { docker run --rm -u "$U" -e HOME=/tmp "${MOUNTS[@]}" -w "$ROOT" "$DKP_IMAGE" bash -c "$1"; }
# a step is skipped while its output was made from the same sources and options: after "git pull" what changed is made again
sum_of() {
    case $1 in
        lift) cat "$ROOT"/lifter/*.py "$ROOT"/tools/par/*.py "$ROOT"/build.sh ;;
        uam) cat "$ROOT"/tools/uam/* "$ROOT"/tools/docker/Dockerfile ;;
        shaders) sum_of uam; cat "$ROOT"/tools/dk/*.py "$ROOT"/tools/dk/cursor/* ;;
        packs) sum_of shaders; cat "$ROOT"/tools/nxpack.py "$ROOT"/tools/nxpackz.py "$ROOT"/tools/pack/packorder.txt; echo "hd $HD" ;;
    esac | sha256sum | cut -d' ' -f1
}
done_() { [ -f "$W/$1.done" ] && [ "$(cat "$W/$1.done")" = "$(sum_of "$1")" ]; }
mark() { sum_of "$1" > "$W/$1.done"; }

# ---------------------------------------------------------------- 1 lift
if ! done_ lift; then
    log "1/6 lift mb_warband_linux -> $W/gen"
    rm -rf "$W/gen"
    tools "python3 lifter/lift.py '$GAME/mb_warband_linux' '$W' && python3 tools/par/fbpar.py '$W/gen' &&
           python3 tools/par/scenetick.py '$W/gen' && python3 tools/par/sforward.py '$W/gen' dfb900 e15690 && python3 tools/par/skelahead.py '$W/gen'"
    mark lift
fi

# ---------------------------------------------------------------- 2 uam
if ! done_ uam; then
    log "2/6 uam (Mesa 20.1 code generator)"
    rm -rf "$W/uam"; mkdir -p "$W/uam"
    tools "set -e; cd '$W/uam'; for i in 1 2 3 4; do git clone -q https://github.com/devkitPro/uam.git src && break; rm -rf src; sleep \$((i * 5)); done; [ -d src ]; git -C src checkout -q v1.1.0;
           cd src && patch -s -p1 < '$ROOT/tools/uam/uam-mesa20.1.patch' && cd ..;
           meson setup build src --buildtype=release >/dev/null && ninja -C build >/dev/null"
    mark uam
fi

# ---------------------------------------------------------------- 3 shaders
if ! done_ shaders; then
    log "3/6 shaders: GLShadersOptimized -> DKSH"
    rm -rf "$W/progs" "$W/dkshaders"
    tools "python3 tools/dk/game_programs.py '$GAME' '$W/progs' && WN_UAM_BIN='$W/uam/build/uam' python3 tools/dk/glsl2dk.py --water-smooth '$W/progs' '$W/dkshaders'" | tee "$W/shaders.log"
    tools "for s in vert:vsh frag:fsh; do '$W/uam/build/uam' -s \${s%:*} -o '$W/dkshaders/cursor.'\${s#*:}.dksh tools/dk/cursor/cursor.\${s%:*} || exit 1; done"      # the mouse cursor's two shaders
    grep -q ' 0 failed compiles' "$W/shaders.log" || { echo "shader compiles failed (see $W/shaders.log)" >&2; exit 1; }
    mark shaders
fi

# ---------------------------------------------------------------- 4 packs
if ! done_ packs; then
    log "4/6 packs"
    tools "python3 tools/nxpack.py '$GAME' '$W' dksh.pack glsl.pack && WN_PACK_HD=$HD python3 tools/nxpackz.py '$GAME' '$W/dataz.pack' 128 tools/pack/packorder.txt"
    mark packs
fi

# ---------------------------------------------------------------- 5 nro
COMMON="-f build/Makefile.nx -j$JOBS MOPP_CACHE=1 FASTALLOC=1 FINAL=1 GEN=$W/gen"
DKOUT=$W/nxdk-${PGO:-nopgo}${PGODIR:+-own}
DK="$COMMON DKGL=1 PAR_SKEL=1 PAR_RENDER=1 PAR_FB=1 OUT=$DKOUT GENOUT=$DKOUT/gen"
if [ "$PGO" = gen ]; then
    DK="$DK PGO=gen"
else
    DK="$DK LTO=1"
    if [ "$PGO" = use ]; then      # the .gcda files next to the objects, where GCC looks for them
        mkdir -p "$DKOUT/gen"
        if [ -n "$PGODIR" ]; then cp "$PGODIR"/*.gcda "$DKOUT/gen/"; else tar -xzf "$ROOT/pgo/profile.tar.gz" -C "$DKOUT/gen"; fi
        DK="$DK PGO=use"
    fi
fi
log "5/6 warband_dk.nro (deko3d${PGO:+, PGO=$PGO})"
dkp "make $DK VERSION='1.174'" > "$W/nro-dk.log" 2>&1 || { tail -30 "$W/nro-dk.log"; exit 1; }
DKNRO=$DKOUT/warband.nro
if [ $MESA = 1 ]; then
    log "5/6 warband.nro (Mesa)"
    dkp "make $COMMON OUT=$W/nx GENOUT=$W/nx/gen VERSION='1.174'" > "$W/nro-mesa.log" 2>&1 || { tail -30 "$W/nro-mesa.log"; exit 1; }
fi

# ---------------------------------------------------------------- 6 sd
log "6/6 $OUT/sd"
SD=$OUT/sd; G=$SD/switch/warband
MODS=$(cd "$G/Modules" 2>/dev/null && ls -d */module.ini 2>/dev/null | sed 's|/module.ini||' | grep -vix native | tr '\n' ' ') || true
rm -rf "$SD"; mkdir -p "$G/dkshaders"
cp "$DKNRO" "$SD/switch/warband_dk.nro"
[ $MESA = 1 ] && cp "$W/nx/warband.nro" "$SD/switch/warband.nro"
# the game's files (as nx_package.sh): not the Linux libraries, launch scripts or Steam files
excl=(--exclude='*.so*' --exclude='*.sh' --exclude=installscript.vdf --exclude=steam_appid.txt --exclude=rgl_log.txt
      --exclude=mbw_config_linux --exclude=controls.txt --exclude=waterdump)
[ $HD = 0 ] && excl+=(--exclude=TexturesHD)
(cd "$GAME" && tar cf - "${excl[@]}" .) | (cd "$G" && tar xf -)
cp "$W/dataz.pack" "$W/dksh.pack" "$G/"
[ $MESA = 1 ] && cp "$W/glsl.pack" "$G/"
cp "$W/dkshaders/programs.bin" "$G/dkshaders/"
du -sh "$SD" | sed 's/^/card: /'
ls -l "$SD/switch/"*.nro
echo "done: copy the contents of $SD to the root of the SD card (switch/warband_dk.nro, switch/warband/)"
[ -z "${MODS// /}" ] || echo "the mods prepared before are not in the new $SD: run mod.sh again for: $MODS"
echo "next: a mod, for example ./mod.sh <the mod's folder> Pendor (docs/BUILDING.md, section 7)"
