// Single source of truth for WarbandNX browser/WASM builds (GCC 15.2.0 + GNU Binutils 2.45.1 devkitA64).
// Verified automatically against build.sh and build/Makefile.nx by test/parity_test.py.

export const OPT = "-O3"; // matches build/Makefile.nx DKGL=1 (OPT ?= -O3)

export const ARCH_FLAGS = [
  "-march=armv8-a+crc+crypto",
  "-mtune=cortex-a57",
  "-mtp=soft",
  "-mlittle-endian",
  "-mabi=lp64",
  "-fPIE",
];

export const DEFINES = [
  "-D__SWITCH__",
  "-DWN_DYNIMG",
  "-DWN_DKGL",
  "-DWN_FINAL",
  "-DWN_FASTALLOC",
  "-DWN_PAR_FB",
  '-DWN_NX_GAMEDIR="sdmc:/switch/warband/"',
];

export const COMMON_CFLAGS = [
  "-fno-strict-aliasing",
  "-ffp-contract=off",
  "-fno-math-errno",
  "-fwrapv",
  "-fexceptions",
  "-fdwarf2-cfi-asm",
  "--param=ggc-min-expand=100",
  "--param=ggc-min-heapsize=1048576",
  "-Wno-unused-label",
];

// Matches build/Makefile.nx PGO=use (GENFLAGS only — lifted code, not runtime)
export const PGO_USE_FLAGS = [
  "-dumpdir", "/pgo/",
  "-fprofile-use",
  "-fno-profile-values",
  "-fprofile-correction",
  "-fprofile-partial-training",
  "-Wno-missing-profile",
  "-Wno-coverage-mismatch",
];

export const AS_ARGS = [
  "-EL",
  "-march=armv8-a+crc+crypto",
  "-mabi=lp64",
];

export const CXX_ISYSTEM_FLAGS = [
  "-isystem", "/inc/c++/15.2.0",
  "-isystem", "/inc/c++/15.2.0/aarch64-none-elf/pic",
  "-isystem", "/inc/c++/15.2.0/aarch64-none-elf",
];

export const LINK_LIBS = [
  "-lSDL2", "-ldeko3d", "-lglad", "-lEGL", "-lglapi", "-ldrm_nouveau",
  "-lstdc++", "-lzstd", "-lnx", "-lm",
];

export function buildCc1Args({ isCpp, vfsSrc, dumpbase, dumpext, outAsm = "/out.s", opt = OPT, usePgo = false, extra = [] }) {
  return [
    "-quiet",
    ...(isCpp ? CXX_ISYSTEM_FLAGS : []),
    "-isystem", "/gcc-inc",
    "-isystem", "/inc",
    "-I/gen", "-I/rt", "-I/rt/nx",
    ...DEFINES,
    vfsSrc,
    "-dumpbase", dumpbase,
    "-dumpbase-ext", dumpext,
    ...ARCH_FLAGS,
    opt,
    ...COMMON_CFLAGS,
    ...(usePgo ? PGO_USE_FLAGS : []),
    ...extra,
    "-o", outAsm,
  ];
}

export function buildAsArgs(inAsm = "/out.s", outObj = "/out.o") {
  return [...AS_ARGS, "-o", outObj, inAsm];
}

export function buildLinkArgs(objArgs, outElf = "/warband_dk.elf") {
  return [
    "-EL", "-X", "-maarch64elf",
    "-T", "/specs/switch.ld",
    "-pie",
    "--no-dynamic-linker",
    "--spare-dynamic-tags=0",
    "--gc-sections",
    "-z", "text",
    "-z", "now",
    "-z", "nodynamic-undefined-weak",
    "-z", "pack-relative-relocs",
    "--build-id=sha1",
    "--nx-module-name",
    "-o", outElf,
    "/lib/crti.o",
    "/lib/crtbegin.o",
    "--require-defined=main",
    "-L/lib",
    ...WRAP_SYMS.map((s) => `--wrap=${s}`),
    ...objArgs,
    ...LINK_LIBS,
    "--start-group", "-lgcc", "-lc", "-lsysbase", "--end-group",
    "/lib/crtend.o",
    "/lib/crtn.o",
  ];
}

export function buildNacpArgs(title = NACP.title, author = NACP.author, version = NACP.version, outPath = "/warband.nacp") {
  return ["--create", title, author, version, outPath];
}

export function buildElf2NroArgs({ elf = "/warband_dk.elf", nro = "/warband_dk.nro", nacp = "/warband.nacp", icon = "" } = {}) {
  const args = [elf, nro, `--nacp=${nacp}`];
  if (icon) args.push(`--icon=${icon}`);
  return args;
}

export const NACP = {
  title: "Mount & Blade: Warband",
  author: "Switch port (deko3d)",
  version: "1.174", // matches build.sh VERSION='1.174'
};

// Base URL for the zero-game-code toolchain/ bundle (54 MB).
// Empty = same-origin "./toolchain/" (works on LAN preview and self-hosted sites).
// Can be overridden at runtime with "?toolchain=<url>" or at deploy time for GitHub Pages.
export const DEFAULT_TOOLCHAIN_BASE = "";

export function resolveToolchainBase(explicitBase = "") {
  if (explicitBase) return explicitBase.replace(/\/?$/, "/");
  try {
    const param = globalThis.location?.search
      ? new URLSearchParams(globalThis.location.search).get("toolchain")
      : "";
    if (param) return param.replace(/\/?$/, "/");
  } catch { /* non-browser environment */ }
  if (DEFAULT_TOOLCHAIN_BASE) return DEFAULT_TOOLCHAIN_BASE.replace(/\/?$/, "/");
  return new URL("../toolchain/", import.meta.url).href;
}

export const WRAP_SYMS = [
  "f_f2ccf0","f_ffc750","f_105c580","f_105c6f0","f_f03080","f_e35690","f_fdd5e0","f_102b050",
  "f_1054aa0","f_eb9ce0","f_102a820","f_107fa60","f_107fc40","f_1089060","f_10888a0","f_107ff60","f_1080380",
  "f_10ef220","f_e3fcc0","f_e39c10",
  "_read_r","_open_r","_lseek_r","_close_r",
  "f_e02f40","f_e1e420","f_e631d0",
  "f_e01170","f_dfb900","f_e26e10","f_e05120","f_ddcee0","f_e26af0","f_f1b0e0","f_e40eb0","f_df8580",
  "f_eb9c70","f_eb9cb0","f_e7d630","f_e14470","f_e67a40","f_ddcc50","f_e35d80","f_e0d5f0",
  "f_120cc00",
  "f_eba4c0","f_eba5b0","f_ec4da0","f_ec8ab0","f_dcfed0","f_10e1070","f_ec46b0",
  "_malloc_r","_calloc_r","_realloc_r","_memalign_r","_free_r","SDL_LockMutex","pthread_mutex_lock",
];

export const BASE_RTOBJ = [
  "wn_eh.cc", "wn_fstream_x86.cc", "wn_main.c", "wn_shims.c", "wn_native.c", "wn_native_sort.c",
  "wn_native_fixes.c", "wn_core_compat.c", "wn_dds_flip.c", "wn_native_ops.c", "wn_native_ai.c",
  "wn_lazy_deque.c", "wn_native_battle.c", "wn_split.c",
  "nx/wn_nx_main.c", "nx/wn_nx_libc.c", "nx/wn_nx_stubs.c", "nx/wn_nx_input.c", "nx/wn_nx_pad.c",
  "nx/wn_nx_setup.c", "nx/wn_nx_launcher.c", "nx/wn_nx_quality.c", "nx/wn_nx_post.c",
  "nx/wn_nx_glfilter.c", "nx/wn_fmod.c", "nx/wn_nx_prof.c", "nx/wn_nx_bench.c",
  "nx/wn_nx_shcache.c", "nx/wn_nx_gltime.c", "nx/wn_nx_gl.c", "nx/wn_thunk_aarch64.S",
  "nx/wn_nx_textfocus.c", "nx/wn_nx_iotime.c", "nx/wn_nx_filecache.c", "nx/wn_nx_pack.c",
  "nx/wn_nx_uinav.c", "nx/wn_nx_lazyopen.c", "wn_tex_loader.c",
  "nx/dkgl/wn_dkgl.c",
  "wn_par_skel.c", "wn_par_render.c", "nx/wn_nx_alloc.c", "wn_mopp_cache.c", "wn_par_fb.c",
  "nx/wn_nx_diag.c", "nx/wn_nx_playlog.c", "nx/wn_nx_frametl.c", "nx/wn_nx_tour.c",
];

// Exact post-lift passes from build.sh step 1 (run in this exact order)
export const LIFT_PAR_PASSES = [
  ["tools/par/fbpar.py", "/out/gen"],
  ["tools/par/scenetick.py", "/out/gen"],
  ["tools/par/sforward.py", "/out/gen", "dfb900", "e15690"],
  ["tools/par/skelahead.py", "/out/gen"],
];

// Exact cursor shaders from tools/dk/cursor/cursor.{vert,frag} (clean repo shaders, 0 bytes game code)
export const CURSOR_SHADERS = {
  vert: "#version 450\nlayout(location = 0) in vec2 inPos;\nlayout(location = 1) in vec3 inColor;\nlayout(location = 0) out vec3 color;\nvoid main() { gl_Position = vec4(inPos, 0.0, 1.0); color = inColor; }\n",
  frag: "#version 450\nlayout(location = 0) in vec3 color;\nlayout(location = 0) out vec4 outColor;\nvoid main() { outColor = vec4(color, 1.0); }\n",
};

/**
 * Strips the Linux #ifdef branch from runtime/nx/wn_thunk_aarch64.S so
 * GNU as.wasm assembles it identically to aarch64-none-elf-gcc -c on Switch.
 */
export function preprocessSwitchThunkAsm(txt) {
  return txt
    .replace(/#ifdef __linux__[\s\S]*?#else([\s\S]*?)#endif/g, "$1")
    .replace(/\bREAD_TP\b/g, "bl __aarch64_read_tp")
    .replace(/\bCNT\((\w+)\)/g, "mrs $1, cntpct_el0")
    .replace(/^#define\s+.*$/gm, "");
}
