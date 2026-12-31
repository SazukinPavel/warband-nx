#!/usr/bin/env bash
# Prepares the clean, ZERO-game-code browser toolchain bundle under web-installer/toolchain/:
#   - cc1.mjs + cc1.wasm.gz        (GCC 15.2.0 devkitA64 C compiler, AArch64 target)
#   - cc1plus.mjs + cc1plus.wasm.gz(GCC 15.2.0 devkitA64 C++ compiler, AArch64 target)
#   - as.mjs + as.wasm.gz          (GNU Binutils 2.45.1 devkitA64 AArch64 assembler)
#   - ld.mjs + ld.wasm.gz          (GNU Binutils 2.45.1 devkitA64 AArch64 linker, --nx-module-name)
#   - nx-sysroot.tar.gz            (clean devkitPro Switch headers, gcc-inc, PIC libs, libnx, deko3d, SDL2, zstd, switch.ld)
#   - runtime-lifter.tar.gz        (clean repo runtime/ sources + lifter/*.py + tools/par/*.py + pgo/*.gcda)
#   - pyelftools-0.33-py3-none-any.whl (201 KB pure-Python wheel)
# Zero bytes of Warband game code or assets anywhere in this bundle.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/.." && pwd)
OUT="${1:-$HERE/toolchain}"
GCC_WASM_DIR="${GCC_WASM_DIR:-$HERE/gcc-wasm-out}"
TMP=$(mktemp -d /tmp/wi-tc-XXXXXX)
trap 'sudo rm -rf "$TMP" 2>/dev/null || rm -rf "$TMP"' EXIT
mkdir -p "$OUT"

echo "== 1/4 Copy GCC 15.2.0 + GNU Binutils 2.45.1 WASM binaries =="
rm -f "$OUT/llvm.js" "$OUT/llvm.wasm.gz"
for f in cc1.mjs cc1.wasm.gz cc1plus.mjs cc1plus.wasm.gz as.mjs as.wasm.gz ld.mjs ld.wasm.gz; do
  if [ -f "$GCC_WASM_DIR/$f" ]; then
    cp "$GCC_WASM_DIR/$f" "$OUT/$f"
  elif [ ! -f "$OUT/$f" ]; then
    echo "ERROR: missing $GCC_WASM_DIR/$f (build GCC/Binutils WASM first or fetch from release)" >&2
    exit 1
  fi
done

echo "== 2/4 Build clean zero-game-code nx-sysroot.tar.gz =="
mkdir -p "$TMP/sysroot/include" "$TMP/sysroot/gcc-inc" "$TMP/sysroot/lib" "$TMP/sysroot/specs"
docker run --rm -v "$TMP/sysroot:/out" devkitpro/devkita64:latest bash -c '
set -e
cp -rL /opt/devkitpro/libnx/include/. /out/include/
cp -rL /opt/devkitpro/devkitA64/aarch64-none-elf/include/. /out/include/
[ -d /opt/devkitpro/portlibs/switch/include ] && cp -rL /opt/devkitpro/portlibs/switch/include/. /out/include/ || true
cp -rL /opt/devkitpro/devkitA64/aarch64-none-elf/include/c++/15.2.0 /out/include/c++/15.2.0 2>/dev/null || true
cp -rL /opt/devkitpro/devkitA64/lib/gcc/aarch64-none-elf/15.2.0/include/. /out/gcc-inc/
cp /opt/devkitpro/libnx/switch.ld /out/specs/switch.ld
for l in libnx.a libdeko3d.a; do cp "/opt/devkitpro/libnx/lib/$l" /out/lib/; done
for l in libSDL2.a libglad.a libEGL.a libglapi.a libdrm_nouveau.a libzstd.a; do cp "/opt/devkitpro/portlibs/switch/lib/$l" /out/lib/; done
for l in libc.a libm.a libsysbase.a libstdc++.a libsupc++.a libgcc.a crtbegin.o crtend.o crti.o crtn.o; do
  P=$(/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -print-file-name="$l")
  [ -f "$P" ] && cp "$P" "/out/lib/$l" || true
done
'
tar -C "$TMP/sysroot" -czf "$OUT/nx-sysroot.tar.gz" include gcc-inc lib specs

echo "== 3/4 Pack clean lifter + runtime + par/cursor/packorder + PGO profile (0 bytes game code) =="
mkdir -p "$TMP/srcpack/lifter" "$TMP/srcpack/tools/par" "$TMP/srcpack/tools/dk/cursor" "$TMP/srcpack/tools/pack" "$TMP/srcpack/runtime" "$TMP/srcpack/pgo"
cp "$REPO/lifter/"*.py "$TMP/srcpack/lifter/"
cp "$REPO/tools/par/"*.py "$TMP/srcpack/tools/par/"
cp "$REPO/tools/dk/cursor/"* "$TMP/srcpack/tools/dk/cursor/"
cp "$REPO/tools/pack/packorder.txt" "$TMP/srcpack/tools/pack/"
cp -a "$REPO/runtime/." "$TMP/srcpack/runtime/"
if [ -f "$REPO/pgo/profile.tar.gz" ]; then
  tar -xzf "$REPO/pgo/profile.tar.gz" -C "$TMP/srcpack/pgo"
fi
tar -C "$TMP/srcpack" -czf "$OUT/runtime-lifter.tar.gz" lifter tools runtime pgo

echo "== 4/4 Ensure pure-Python pyelftools-0.33 wheel =="
if [ ! -f "$OUT/pyelftools-0.33-py3-none-any.whl" ]; then
  python3 -c '
import json, urllib.request, sys
meta = json.loads(urllib.request.urlopen("https://pypi.org/pypi/pyelftools/0.33/json").read())
wurl = [u["url"] for u in meta["urls"] if u["filename"].endswith(".whl")][0]
urllib.request.urlretrieve(wurl, sys.argv[1])
' "$OUT/pyelftools-0.33-py3-none-any.whl"
fi

chmod -R a+rX "$OUT"
ls -lh "$OUT"
du -sh "$OUT"
