// Complete zero-piracy, zero-Docker, 100% in-browser WarbandNX NRO builder:
//   mb_warband_linux -> lift.py + 4 tools/par/*.py passes (Pyodide + capstone_x86.wasm)
//                    -> 153 objects (Web Worker pool running GCC 15.2.0 cc1/cc1plus.wasm + GNU as.wasm, PGO=use)
//                    -> GNU ld.wasm (Binutils 2.45.1 + devkitPro switch.ld + --nx-module-name)
//                    -> nacptool.wasm + icon.js (from user's Textures/main_menu_nord.dds)
//                    -> elf2nro.wasm -> warband_dk.nro (0-byte-diff identical code to devkitpro/devkita64!)
//
// Requires toolchain/ prepared locally by prepare_toolchain.sh (or hosted alongside the page).

import createElf2NroModule from "../wasm/elf2nro.mjs";
import createNacptoolModule from "../wasm/nacptool.mjs";
import { gunzip, extractTar } from "./tar.js";
import { makeSwitchIconJpeg } from "./icon.js";
import {
  OPT,
  NACP,
  BASE_RTOBJ,
  LIFT_PAR_PASSES,
  buildLinkArgs,
  buildNacpArgs,
  buildElf2NroArgs,
  preprocessSwitchThunkAsm,
  resolveToolchainBase,
} from "./build_spec.js";

let toolchainCache = null;

async function fetchBytes(url, label, onProgress) {
  if (onProgress) onProgress({ stage: "fetch", done: 0, total: 1, label });
  const r = await fetch(url);
  if (!r.ok) {
    throw new Error(
      `Missing ${label} (HTTP ${r.status}). Run "bash web-installer/prepare_toolchain.sh" once to populate toolchain/.`
    );
  }
  return new Uint8Array(await r.arrayBuffer());
}

export async function isToolchainAvailable() {
  try {
    const r = await fetch(new URL("cc1.wasm.gz", resolveToolchainBase()), { method: "HEAD" });
    return r.ok;
  } catch {
    return false;
  }
}

async function loadToolchain(onProgress) {
  if (toolchainCache) return toolchainCache;
  const base = resolveToolchainBase();
  const cc1JsUrl = new URL("cc1.mjs", base).href;
  const cc1plusJsUrl = new URL("cc1plus.mjs", base).href;
  const asJsUrl = new URL("as.mjs", base).href;
  const ldJsUrl = new URL("ld.mjs", base).href;

  const [
    cc1WasmGz, cc1plusWasmGz, asWasmGz, ldWasmGz,
    sysrootGz, rtLifterGz, whlBytes, csWasm, e2nWasm, ntWasm,
  ] = await Promise.all([
    fetchBytes(new URL("cc1.wasm.gz", base), "toolchain/cc1.wasm.gz", onProgress),
    fetchBytes(new URL("cc1plus.wasm.gz", base), "toolchain/cc1plus.wasm.gz", onProgress),
    fetchBytes(new URL("as.wasm.gz", base), "toolchain/as.wasm.gz", onProgress),
    fetchBytes(new URL("ld.wasm.gz", base), "toolchain/ld.wasm.gz", onProgress),
    fetchBytes(new URL("nx-sysroot.tar.gz", base), "toolchain/nx-sysroot.tar.gz", onProgress),
    fetchBytes(new URL("runtime-lifter.tar.gz", base), "toolchain/runtime-lifter.tar.gz", onProgress),
    fetchBytes(new URL("pyelftools-0.33-py3-none-any.whl", base), "toolchain/pyelftools-0.33-py3-none-any.whl", onProgress),
    fetchBytes(new URL("../wasm/capstone_x86.wasm", import.meta.url), "wasm/capstone_x86.wasm", onProgress),
    fetchBytes(new URL("../wasm/elf2nro.wasm", import.meta.url), "wasm/elf2nro.wasm", onProgress),
    fetchBytes(new URL("../wasm/nacptool.wasm", import.meta.url), "wasm/nacptool.wasm", onProgress),
  ]);

  if (onProgress) onProgress({ stage: "unpack", done: 0, total: 1, label: "Unpacking GCC 15.2.0 + Binutils 2.45.1 WASM & Switch sysroot..." });
  const [cc1Wasm, cc1plusWasm, asWasm, ldWasm, sysrootTar, rtLifterTar] = await Promise.all([
    gunzip(cc1WasmGz),
    gunzip(cc1plusWasmGz),
    gunzip(asWasmGz),
    gunzip(ldWasmGz),
    gunzip(sysrootGz),
    gunzip(rtLifterGz),
  ]);
  const [cc1Module, cc1plusModule, asModule, ldModule] = await Promise.all([
    WebAssembly.compile(cc1Wasm),
    WebAssembly.compile(cc1plusWasm),
    WebAssembly.compile(asWasm),
    WebAssembly.compile(ldWasm),
  ]);
  const sysrootEntries = extractTar(sysrootTar);
  const rtLifterEntries = extractTar(rtLifterTar);

  toolchainCache = {
    cc1JsUrl, cc1plusJsUrl, asJsUrl, ldJsUrl,
    cc1Module, cc1plusModule, asModule, ldModule,
    sysrootEntries, rtLifterEntries, whlBytes, csWasm, e2nWasm, ntWasm,
  };
  return toolchainCache;
}

export async function buildWarbandNroInBrowser(binFile, opts = {}) {
  const { opt = OPT, signal, onProgress, workers: maxWorkers, iconDdsFile = null } = opts;
  const t0 = performance.now();
  const tc = await loadToolchain(onProgress);
  if (signal?.aborted) throw new DOMException("NRO build cancelled", "AbortError");

  // 1. Lift mb_warband_linux in a dedicated Web Worker (keeps UI 100% responsive!)
  if (onProgress) onProgress({ stage: "lift", done: 0, total: 1, label: "Starting lift worker..." });
  const binBytes = new Uint8Array(await binFile.arrayBuffer());
  const lifterEntries = tc.rtLifterEntries.filter(
    (e) => e.name.startsWith("lifter/") || e.name.startsWith("tools/")
  );
  const csJsUrl = new URL("../wasm/capstone_x86.mjs", import.meta.url).href;

  const genFiles = await new Promise((resolve, reject) => {
    const w = new Worker(new URL("./lift_worker.js", import.meta.url));
    const abortHandler = () => {
      w.terminate();
      reject(new DOMException("NRO build cancelled", "AbortError"));
    };
    signal?.addEventListener("abort", abortHandler, { once: true });
    w.onmessage = (ev) => {
      const m = ev.data;
      if (m.type === "progress") {
        if (onProgress) onProgress({ stage: "lift", done: 0, total: 1, label: m.label });
      } else if (m.type === "done") {
        signal?.removeEventListener("abort", abortHandler);
        w.terminate();
        resolve(m.files);
      } else if (m.type === "error") {
        signal?.removeEventListener("abort", abortHandler);
        w.terminate();
        reject(new Error(`Lift failed: ${m.error}`));
      }
    };
    w.onerror = (e) => {
      signal?.removeEventListener("abort", abortHandler);
      w.terminate();
      reject(new Error(`Lift worker error: ${e.message}`));
    };
    w.postMessage(
      {
        csJsUrl,
        csWasm: tc.csWasm.slice(),
        whlBytes: tc.whlBytes.slice(),
        lifterEntries: lifterEntries.map((e) => ({ name: e.name, data: e.data.slice() })),
        parPasses: LIFT_PAR_PASSES,
        binBytes,
      },
      [binBytes.buffer]
    );
  });
  if (signal?.aborted) throw new DOMException("NRO build cancelled", "AbortError");

  // Match build/Makefile.nx exact object order: sorted gen/*.c first, then sorted gen/*.cc, then BASE_RTOBJ
  const genHdrs = [];
  const genC = [];
  const genCC = [];
  for (const { name, data } of genFiles) {
    if (name.endsWith(".h") || name.endsWith(".inc")) {
      genHdrs.push({ vp: `/gen/${name}`, data });
    } else if (name.endsWith(".c")) {
      genC.push({ name, data });
    } else if (name.endsWith(".cc")) {
      genCC.push({ name, data });
    }
  }
  genC.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  genCC.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));

  const tasks = [];
  for (const { name, data } of genC) {
    tasks.push({
      id: `gen/${name}`,
      isCpp: false,
      isAsm: false,
      usePgo: true,
      opt,
      vfsSrc: `/gen/${name}`,
      srcBytes: data,
      outRel: `gen/${name.replace(/\.c$/, ".o")}`,
      extra: [],
    });
  }
  for (const { name, data } of genCC) {
    tasks.push({
      id: `gen/${name}`,
      isCpp: true,
      isAsm: false,
      usePgo: true,
      opt,
      vfsSrc: `/gen/${name}`,
      srcBytes: data,
      outRel: `gen/${name.replace(/\.cc$/, ".o")}`,
      extra: ["-fpermissive", "-w"],
    });
  }

  // Runtime sources, headers, and PGO profile (.gcda) from clean bundle
  const rtSrcMap = new Map();
  const hdrFiles = [];
  const pgoFiles = [];
  for (const e of tc.sysrootEntries) {
    if (e.name.startsWith("include/")) hdrFiles.push({ vp: `/inc/${e.name.slice(8)}`, data: e.data });
    else if (e.name.startsWith("gcc-inc/")) hdrFiles.push({ vp: `/gcc-inc/${e.name.slice(8)}`, data: e.data });
  }
  for (const e of tc.rtLifterEntries) {
    if (e.name.startsWith("pgo/") && e.name.endsWith(".gcda")) {
      pgoFiles.push({ vp: `/pgo/${e.name.slice(4)}`, data: e.data });
      continue;
    }
    if (!e.name.startsWith("runtime/")) continue;
    const rel = e.name.slice(8);
    if (/\.(h|hpp|hh|inc|def)$/i.test(rel) || rel === "third_party/stb_vorbis.c") {
      hdrFiles.push({ vp: `/rt/${rel}`, data: e.data });
    }
    rtSrcMap.set(rel, e.data);
  }
  for (const rel of BASE_RTOBJ) {
    let data = rtSrcMap.get(rel);
    if (!data) throw new Error(`Missing runtime source in bundle: runtime/${rel}`);
    const isAsm = rel.endsWith(".S");
    const isCpp = rel.endsWith(".cc");
    if (isAsm) {
      data = new TextEncoder().encode(preprocessSwitchThunkAsm(new TextDecoder().decode(data)));
    }
    tasks.push({
      id: `rt/${rel}`,
      isCpp,
      isAsm,
      usePgo: false,
      opt,
      vfsSrc: `/rt/${rel}`,
      srcBytes: data,
      outRel: `rt/${rel.split("/").pop().replace(/\.(c|cc|S)$/, ".o")}`,
      extra: [],
    });
  }

  // 2. Compile all 153 files in parallel Web Workers (collect in a Map so link order is 100% deterministic!)
  const nWorkers = maxWorkers || Math.min(Math.max(2, (navigator.hardwareConcurrency || 4) - 1), 4);
  const workers = [];
  const objByRel = new Map();
  const queue = [...tasks];
  let done = 0;
  let failed = null;

  await new Promise((resolve, reject) => {
    const abortHandler = () => {
      workers.forEach((w) => w.terminate());
      reject(new DOMException("NRO build cancelled", "AbortError"));
    };
    signal?.addEventListener("abort", abortHandler, { once: true });

    const finish = (err) => {
      signal?.removeEventListener("abort", abortHandler);
      workers.forEach((w) => w.terminate());
      if (err) reject(err);
      else resolve();
    };

    let active = 0;
    const dispatch = (w) => {
      if (failed) return;
      const next = queue.shift();
      if (!next) {
        if (active === 0) finish(null);
        return;
      }
      active += 1;
      w.postMessage({ type: "compile", ...next, genHdrs });
    };

    for (let i = 0; i < nWorkers; i += 1) {
      const w = new Worker(new URL("./nro_worker.js", import.meta.url), { type: "module" });
      workers.push(w);
      w.onmessage = (ev) => {
        const msg = ev.data;
        if (msg.type === "ready") {
          dispatch(w);
        } else if (msg.type === "init-error") {
          failed = new Error(`Worker init failed: ${msg.error}`);
          finish(failed);
        } else if (msg.type === "done") {
          active -= 1;
          done += 1;
          if (!msg.ok) {
            failed = new Error(`Compile failed on ${msg.id}: ${msg.err}`);
            finish(failed);
            return;
          }
          objByRel.set(msg.outRel, msg.objBytes);
          if (onProgress) {
            onProgress({
              stage: "compile",
              done,
              total: tasks.length,
              label: `Compiled ${done}/${tasks.length}: ${msg.id} (${msg.dt.toFixed(1)}s)`,
            });
          }
          dispatch(w);
        }
      };
      w.onerror = (e) => {
        failed = new Error(`Worker error: ${e.message}`);
        finish(failed);
      };
      w.postMessage({
        type: "init",
        cc1JsUrl: tc.cc1JsUrl,
        cc1plusJsUrl: tc.cc1plusJsUrl,
        asJsUrl: tc.asJsUrl,
        cc1Module: tc.cc1Module,
        cc1plusModule: tc.cc1plusModule,
        asModule: tc.asModule,
        hdrFiles,
        pgoFiles,
      });
    }
  });

  // 3. Link with GNU ld.wasm (Binutils 2.45.1 + devkitPro switch.ld)
  if (onProgress) onProgress({ stage: "link", done: 0, total: 1, label: "Linking warband_dk.elf with GNU ld.wasm..." });
  const { default: createLD } = await import(tc.ldJsUrl);
  const errs = [];
  const linker = await createLD({
    instantiateWasm: (info, cb) => {
      WebAssembly.instantiate(tc.ldModule, info).then((inst) => cb(inst));
      return {};
    },
    thisProgram: "ld",
    print: () => {},
    printErr: (s) => errs.push(String(s)),
  });
  const mkW = (vp, data) => {
    linker.FS.mkdirTree(vp.slice(0, vp.lastIndexOf("/")));
    linker.FS.writeFile(vp, data);
  };
  for (const e of tc.sysrootEntries) {
    if (e.name.startsWith("lib/")) mkW(`/lib/${e.name.slice(4)}`, e.data);
    else if (e.name.startsWith("specs/")) mkW(`/specs/${e.name.slice(6)}`, e.data);
  }
  // Link in exact deterministic `tasks` order (sorted gen/*.c, sorted gen/*.cc, then BASE_RTOBJ)
  const objArgs = tasks.map((t) => {
    const vp = `/obj/${t.outRel}`;
    const data = objByRel.get(t.outRel);
    if (!data) throw new Error(`Missing compiled object for ${t.outRel}`);
    mkW(vp, data);
    return vp;
  });
  const rcLink = linker.callMain(buildLinkArgs(objArgs, "/warband_dk.elf"));
  if (rcLink !== 0) throw new Error(`ld.wasm failed (rc=${rcLink}): ${errs.slice(0, 15).join("\n")}`);
  const elfBytes = linker.FS.readFile("/warband_dk.elf").slice();

  // 4. Create NACP (nacptool.wasm) + optional 256x256 JPEG icon from user's main_menu_nord.dds
  if (onProgress) onProgress({ stage: "nro", done: 0, total: 1, label: "Packaging warband_dk.nro (nacptool + elf2nro.wasm)..." });
  const nt = await createNacptoolModule({ wasmBinary: tc.ntWasm, print: () => {}, printErr: () => {} });
  const rcNacp = nt.callMain(buildNacpArgs(NACP.title, NACP.author, NACP.version, "/warband.nacp"));
  if (rcNacp !== 0) throw new Error(`nacptool.wasm failed (rc=${rcNacp})`);
  const nacpBytes = nt.FS.readFile("/warband.nacp").slice();

  let iconJpg = null;
  if (iconDdsFile) {
    try {
      iconJpg = await makeSwitchIconJpeg(iconDdsFile);
    } catch {
      iconJpg = null; // fallback to icon-less NRO if DDS is missing/unreadable
    }
  }

  const e2n = await createElf2NroModule({ wasmBinary: tc.e2nWasm, print: () => {}, printErr: () => {} });
  e2n.FS.writeFile("/warband_dk.elf", elfBytes);
  e2n.FS.writeFile("/warband.nacp", nacpBytes);
  if (iconJpg) e2n.FS.writeFile("/icon.jpg", iconJpg);
  const rcNro = e2n.callMain(buildElf2NroArgs({
    elf: "/warband_dk.elf",
    nro: "/warband_dk.nro",
    nacp: "/warband.nacp",
    icon: iconJpg ? "/icon.jpg" : "",
  }));
  if (rcNro !== 0) throw new Error(`elf2nro.wasm failed (rc=${rcNro})`);
  const nroBytes = e2n.FS.readFile("/warband_dk.nro").slice();

  return {
    nroBytes,
    hasIcon: Boolean(iconJpg),
    elapsedSec: (performance.now() - t0) / 1000,
    objectCount: tasks.length,
    genCount: genC.length + genCC.length,
  };
}
