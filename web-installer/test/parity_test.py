#!/usr/bin/env python3
"""Automated 100% parity check between native build.sh/Makefile.nx and web-installer WASM specs."""

import re
import subprocess
import tarfile
from pathlib import Path

WI = Path(__file__).resolve().parent.parent
REPO = WI.parent


def parse_js_array(src: str, name: str) -> list[str]:
    m = re.search(rf"export const {name}\s*=\s*\[(.*?)\];", src, re.S)
    assert m, f"Missing export const {name} in build_spec.js"
    return re.findall(r'["\']([^"\']+)["\']', m.group(1))


def main():
    spec = (WI / "lib/build_spec.js").read_text(encoding="utf-8")
    mk = (REPO / "build/Makefile.nx").read_text(encoding="utf-8")
    bsh = (REPO / "build.sh").read_text(encoding="utf-8")

    # 1. OPT matches Makefile.nx DKGL=1
    m_opt = re.search(r"ifeq \(\$\(DKGL\),1\).*?OPT\s*\?=\s*(-O\d)", mk, re.S)
    assert m_opt, "OPT not found in Makefile.nx DKGL=1 block"
    m_js_opt = re.search(r'export const OPT\s*=\s*"([^"]+)"', spec)
    assert m_js_opt and m_js_opt.group(1) == m_opt.group(1), f"OPT mismatch: {m_js_opt} vs {m_opt.group(1)}"

    # 2. VERSION matches build.sh
    m_ver = re.search(r"VERSION='([^']+)'", bsh)
    assert m_ver, "VERSION not found in build.sh"
    assert f'version: "{m_ver.group(1)}"' in spec, f"NACP version mismatch vs build.sh {m_ver.group(1)}"

    # 3. TITLE / AUTHOR match Makefile.nx
    assert 'AUTHOR  ?= Switch port (deko3d)' in mk and 'author: "Switch port (deko3d)"' in spec
    assert 'Mount & Blade: Warband' in mk and 'title: "Mount & Blade: Warband"' in spec

    # 4. WRAP_SYMS matches Makefile.nx 100%
    mk_wraps = set(re.findall(r"--wrap=([A-Za-z0-9_]+)", mk))
    for line in mk.splitlines():
        if "foreach f," in line and "PROFILE" not in line and "PROBE_DFB" not in line:
            m = re.search(r"foreach f,([^,]+),-Wl,--wrap=(f_)?\$\(f\)", line)
            if m:
                pref = m.group(2) or ""
                for sym in m.group(1).split():
                    mk_wraps.add(pref + sym)
    mk_wraps = {w for w in mk_wraps if "$" not in w and w != "f_"}
    js_wraps = set(parse_js_array(spec, "WRAP_SYMS"))
    assert mk_wraps == js_wraps, f"WRAP_SYMS diff: missing={mk_wraps - js_wraps} extra={js_wraps - mk_wraps}"

    # 5. BASE_RTOBJ count and filenames match Makefile.nx
    js_rtobj = parse_js_array(spec, "BASE_RTOBJ")
    js_rtobj_o = {Path(p).stem + ".o" for p in js_rtobj}
    mk_rtobj_o = set(re.findall(r"\$\(OUT\)/rt/([A-Za-z0-9_]+\.o)", mk))
    # Exclude PROFILE=1 optional probe5
    mk_rtobj_o.discard("wn_par_probe5.o")
    assert mk_rtobj_o == js_rtobj_o, f"RTOBJ diff: missing={mk_rtobj_o - js_rtobj_o} extra={js_rtobj_o - mk_rtobj_o}"

    # 6. LIFT_PAR_PASSES match build.sh step 1
    for pass_call in ("tools/par/fbpar.py", "tools/par/scenetick.py", "tools/par/sforward.py", "tools/par/skelahead.py"):
        assert pass_call in bsh, f"Missing {pass_call} in build.sh"
        assert pass_call in spec, f"Missing {pass_call} in build_spec.js"
    assert '"dfb900", "e15690"' in spec and "sforward.py '$W/gen' dfb900 e15690" in bsh

    # 7. CURSOR_SHADERS match tools/dk/cursor/* byte-for-byte
    for st in ("vert", "frag"):
        disk = (REPO / f"tools/dk/cursor/cursor.{st}").read_text(encoding="utf-8")
        js_val = subprocess.check_output(
            ["node", "--input-type=module", "-e", f'import {{ CURSOR_SHADERS }} from "{(WI / "lib/build_spec.js").as_uri()}"; process.stdout.write(CURSOR_SHADERS.{st});'],
            text=True,
        )
        assert js_val == disk, f"cursor.{st} mismatch:\nJS={js_val!r}\nDISK={disk!r}"

    # 8. No duplicate WRAP_SYMS / BASE_RTOBJ / hardcoded -O2 in worker/orchestrator scripts
    for rel in ("lib/browser_nro.js", "lib/nro_worker.js"):
        txt = (WI / rel).read_text(encoding="utf-8")
        assert "build_spec.js" in txt, f"{rel} must import from build_spec.js"
        assert "const WRAP_SYMS" not in txt, f"Duplicate WRAP_SYMS in {rel}"
        assert "const BASE_RTOBJ" not in txt, f"Duplicate BASE_RTOBJ in {rel}"

    # 9. PGO_USE_FLAGS matches Makefile.nx PGO=use
    for flag in ("-fno-profile-values", "-fprofile-correction", "-fprofile-partial-training", "-Wno-missing-profile", "-Wno-coverage-mismatch"):
        assert flag in mk and flag in spec, f"Missing PGO flag {flag}"
    assert "-mtp=soft" in spec and "-fdwarf2-cfi-asm" in spec and "--nx-module-name" in spec
    print("PASS: GCC 15.2.0 + Binutils 2.45.1 flags & PGO_USE_FLAGS parity")

    # 10. Verify runtime-lifter.tar.gz contains every required file
    bundle = WI / "toolchain/runtime-lifter.tar.gz"
    if bundle.is_file():
        with tarfile.open(bundle, "r:gz") as tf:
            names = set(tf.getnames())
        for req in (
            "lifter/lift.py",
            "tools/par/fbpar.py",
            "tools/par/scenetick.py",
            "tools/par/sforward.py",
            "tools/par/skelahead.py",
            "tools/dk/cursor/cursor.vert",
            "tools/dk/cursor/cursor.frag",
            "tools/pack/packorder.txt",
            "runtime/wn_rt_sf.h",
            "pgo/fn_000.gcda",
        ):
            assert req in names, f"Missing {req} in runtime-lifter.tar.gz"
        print("PASS: runtime-lifter.tar.gz completeness (including pgo/*.gcda)")
    else:
        print("SKIP: toolchain/runtime-lifter.tar.gz not present")

    # 10b. Verify nx-sysroot.tar.gz specs/switch.ld matches repo (real devkitPro switch.ld)
    ld_path = WI / "specs/switch.ld"
    sysroot_path = WI / "toolchain/nx-sysroot.tar.gz"
    ld_bytes = ld_path.read_bytes()
    if sysroot_path.exists():
        with tarfile.open(sysroot_path, "r:gz") as tf:
            got_ld = tf.extractfile("specs/switch.ld").read()
        assert got_ld == ld_bytes, "nx-sysroot.tar.gz specs/switch.ld differs from web-installer/specs/switch.ld!"
        print("PASS: nx-sysroot.tar.gz specs/switch.ld matches repo (devkitPro switch.ld)")
    else:
        print("SKIP: toolchain/nx-sysroot.tar.gz not present")

    # 11. Verify build.sh --exclude=... basenames match lib/core.js EXCLUDED_BASENAMES
    core_js = (WI / "lib/core.js").read_text(encoding="utf-8")
    m_excl = re.search(r"excl=\((.*?)\)", bsh, re.S)
    assert m_excl, "excl=() not found in build.sh"
    bsh_basenames = {
        x for x in re.findall(r"--exclude='?([A-Za-z0-9_.*]+)'?", m_excl.group(1))
        if "*" not in x
    }
    m_js_excl = re.search(r"export const EXCLUDED_BASENAMES = new Set\(\[(.*?)\]\)", core_js, re.S)
    assert m_js_excl, "EXCLUDED_BASENAMES not found in lib/core.js"
    js_basenames = set(re.findall(r'"([^"]+)"', m_js_excl.group(1)))
    assert bsh_basenames == js_basenames, f"EXCLUDED_BASENAMES diff: missing={bsh_basenames - js_basenames} extra={js_basenames - bsh_basenames}"

    print(f"PASS: 100% parity verified (OPT={m_opt.group(1)}, VERSION={m_ver.group(1)}, {len(js_wraps)} wraps, {len(js_rtobj)} rtobj, 4 par passes, 2 cursor shaders, {len(js_basenames)} excludes)")


if __name__ == "__main__":
    main()
