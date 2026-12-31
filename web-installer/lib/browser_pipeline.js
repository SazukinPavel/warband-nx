// Client-side browser build engines for WarbandNX:
//   1. compileShadersInBrowser()  -> dksh.pack, programs.bin, glsl.pack using patched Mesa 20.1 uam.wasm
//   2. buildDatazInBrowser()      -> dataz.pack (WNPZ zstd lvl 19, 128 KiB independent frames) via Pyodide zstandard
//
// Zero uploads, zero prebuilt game code.

import createUamModule from "../wasm/uam.mjs";
import { translateGameShaders, buildWnpk } from "./shaders.js";
import { CURSOR_SHADERS, resolveToolchainBase } from "./build_spec.js";

const PYODIDE_INDEX = "https://cdn.jsdelivr.net/pyodide/v0.27.5/full/";

let cachedUamBytes = null;

async function getUamWasmBytes() {
  if (!cachedUamBytes) {
    const resp = await fetch(new URL("../wasm/uam.wasm", import.meta.url));
    if (!resp.ok) throw new Error(`Failed to fetch uam.wasm (HTTP ${resp.status})`);
    cachedUamBytes = new Uint8Array(await resp.arrayBuffer());
  }
  return cachedUamBytes;
}

/**
 * Compiles Warband's GLShadersOptimized (+ optional GLShaders for glsl.pack)
 * directly in the browser using the exact patched Mesa 20.1 uam.wasm.
 *
 * @param {Array<{relPath: string, file: File}>} gameFiles normalized game files list
 * @param {{ includeMesa?: boolean, waterSmooth?: boolean, signal?: AbortSignal, onProgress?: Function }} opts
 */
export async function compileShadersInBrowser(gameFiles, opts = {}) {
  const {
    includeMesa = false,
    waterSmooth = true,
    signal,
    onProgress,
  } = opts;
  const t0 = performance.now();

  const optMap = {};
  const glslEntries = [];
  for (const item of gameFiles) {
    const parts = item.relPath.split("/").filter(Boolean);
    if (parts.length !== 2) continue;
    const [dir, fname] = parts;
    if (!fname.toLowerCase().endsWith(".glsl")) continue;
    if (dir === "GLShadersOptimized") {
      const bytes = new Uint8Array(await item.file.arrayBuffer());
      optMap[fname] = bytes;
      if (includeMesa) glslEntries.push({ name: `${dir}/${fname}`, data: bytes });
    } else if (includeMesa && dir === "GLShaders") {
      const bytes = new Uint8Array(await item.file.arrayBuffer());
      glslEntries.push({ name: `${dir}/${fname}`, data: bytes });
    }
  }

  if (Object.keys(optMap).length === 0) {
    throw new Error("No GLShadersOptimized/*.glsl files found in selected folder.");
  }

  if (onProgress) onProgress({ stage: "translate", done: 0, total: 1, label: "Translating GLSL 1.10 → 4.50..." });
  const tr = translateGameShaders(optMap, {
    waterSmooth,
    waterNan: true,
    lateDiscard: true,
    floraEarly: true,
  });

  if (onProgress) onProgress({ stage: "wasm", done: 0, total: tr.programs.length * 2, label: "Loading patched Mesa 20.1 uam.wasm..." });
  const wasmBytes = await getUamWasmBytes();

  const dkshEntries = [];
  const errors = [];
  const jobs = [];
  for (const p of tr.programs) {
    jobs.push(["vert", "vert", `dkshaders/${p.keyHex}.vsh.dksh`, p.vert, `${p.keyHex}.vert`]);
    jobs.push(["frag", "frag", `dkshaders/${p.keyHex}.fsh.dksh`, p.frag, `${p.keyHex}.frag`]);
  }
  // Match build.sh step 3: compile the mouse cursor's two clean GLSL 4.50 shaders
  jobs.push(["vert", "vert", "dkshaders/cursor.vsh.dksh", CURSOR_SHADERS.vert, "cursor.vert"]);
  jobs.push(["frag", "frag", "dkshaders/cursor.fsh.dksh", CURSOR_SHADERS.frag, "cursor.frag"]);
  const totalJobs = jobs.length;
  let done = 0;

  for (const [stage, ext, outKey, src, labelName] of jobs) {
    if (signal?.aborted) {
      throw new DOMException("Shader compilation cancelled", "AbortError");
    }
    const stderrLines = [];
    const mod = await createUamModule({
      wasmBinary: wasmBytes,
      print: () => {},
      printErr: (line) => stderrLines.push(String(line)),
    });
    const inName = `/in.${ext}`;
    const outName = `/out.${stage === "vert" ? "vsh" : "fsh"}.dksh`;
    mod.FS.writeFile(inName, src);
    const rc = mod.callMain(["-s", stage, "-o", outName, inName]);
    if (rc !== 0) {
      errors.push(`${labelName}: ${stderrLines.join(" | ") || `exit ${rc}`}`);
    } else {
      const dksh = mod.FS.readFile(outName).slice();
      dkshEntries.push({ name: outKey, data: dksh });
    }
    done += 1;
    if (onProgress && (done % 4 === 0 || done === totalJobs)) {
      onProgress({
        stage: "compile",
        done,
        total: totalJobs,
        label: `Compiling shader ${done}/${totalJobs} (${labelName})...`,
      });
    }
    // Yield to UI thread periodically so cancel button & progress bar stay responsive
    if (done % 8 === 0) {
      await new Promise((r) => setTimeout(r, 0));
    }
  }

  dkshEntries.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
  const dkshPack = buildWnpk(dkshEntries);
  let glslPack = null;
  if (includeMesa && glslEntries.length > 0) {
    glslEntries.sort((a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0));
    glslPack = buildWnpk(glslEntries);
  }

  const elapsedSec = (performance.now() - t0) / 1000;
  return {
    techCount: tr.techCount,
    programCount: tr.programs.length,
    shaderCount: dkshEntries.length,
    failedCount: errors.length,
    errors,
    programsBin: tr.programsBin,
    dkshPack,
    glslPack,
    elapsedSec,
  };
}

let cachedPyodide = null;

async function ensurePyodideZstd(onProgress) {
  if (cachedPyodide) return cachedPyodide;
  if (onProgress) onProgress({ stage: "pyodide", done: 0, total: 1, label: "Loading Pyodide + zstandard WASM..." });
  if (typeof globalThis.loadPyodide !== "function") {
    await new Promise((resolve, reject) => {
      const s = document.createElement("script");
      s.src = `${PYODIDE_INDEX}pyodide.js`;
      s.onload = resolve;
      s.onerror = () => reject(new Error("Failed to load Pyodide from cdn.jsdelivr.net"));
      document.head.appendChild(s);
    });
  }
  const py = await globalThis.loadPyodide({ indexURL: PYODIDE_INDEX });
  await py.loadPackage("zstandard");
  cachedPyodide = py;
  return py;
}

/**
 * Packs Textures/*.dds, CommonRes/*.brf, Sounds/*.ogg|wav (+ optional TexturesHD/*.dds)
 * into a genuine WNPZ dataz.pack (zstd level 19, 128 KiB independent frames) in the browser.
 */
export async function buildDatazInBrowser(gameFiles, opts = {}) {
  const {
    includeHd = false,
    frameKiB = 128,
    level = 19,
    maxFiles = 0, // 0 = all files; >0 for quick sample test
    packOrderText = "", // optional tools/pack/packorder.txt content (matches build.sh)
    signal,
    onProgress,
  } = opts;
  const t0 = performance.now();

  const want = [
    ["Textures", ".dds"],
    ["CommonRes", ".brf"],
    ["Sounds", ".ogg"],
    ["Sounds", ".wav"],
  ];
  if (includeHd) want.push(["TexturesHD", ".dds"]);

  let targets = [];
  for (const item of gameFiles) {
    const parts = item.relPath.split("/").filter(Boolean);
    if (parts.length !== 2) continue;
    const [dir, fname] = parts;
    const low = fname.toLowerCase();
    if (want.some(([wd, we]) => dir === wd && low.endsWith(we))) {
      targets.push({ relPath: item.relPath, key: item.relPath.toLowerCase(), file: item.file });
    }
  }
  targets.sort((a, b) => (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
  let orderTxt = packOrderText;
  if (!orderTxt) {
    try {
      const r = await fetch(new URL("runtime-lifter.tar.gz", resolveToolchainBase()));
      if (r.ok) {
        const { gunzip, extractTar } = await import("./tar.js");
        const entries = extractTar(await gunzip(new Uint8Array(await r.arrayBuffer())));
        const po = entries.find((e) => e.name === "tools/pack/packorder.txt");
        if (po) orderTxt = new TextDecoder().decode(po.data);
      }
    } catch { /* fallback to alphabetical order if toolchain/ is not hosted */ }
  }
  if (orderTxt) {
    const first = new Map();
    for (const rawLine of orderTxt.split(/\r?\n/)) {
      const line = rawLine.trim();
      if (!line) continue;
      const sp = line.indexOf(" ");
      const n = sp > 0 && /^\d+$/.test(line.slice(0, sp)) ? line.slice(sp + 1).trim() : line;
      if (n && !first.has(n.toLowerCase())) first.set(n.toLowerCase(), first.size);
    }
    const byKey = new Map(targets.map((t) => [t.key, t]));
    const ordered = [];
    const seen = new Set();
    for (const k of first.keys()) {
      const item = byKey.get(k);
      if (item && !seen.has(k)) { ordered.push(item); seen.add(k); }
    }
    for (const t of targets) {
      if (!seen.has(t.key)) ordered.push(t);
    }
    targets = ordered;
  }
  if (maxFiles > 0) targets = targets.slice(0, maxFiles);
  if (targets.length === 0) {
    throw new Error("No Textures/CommonRes/Sounds files found in selected folder.");
  }

  const py = await ensurePyodideZstd(onProgress);
  py.runPython(`
import zstandard as _zstd
_FRAME = ${frameKiB * 1024}
_CCTX = _zstd.ZstdCompressor(level=${level}, write_content_size=True)
_DCTX = _zstd.ZstdDecompressor()
def _wn_pack_one(raw_bytes):
    raw = bytes(raw_bytes)
    if not raw:
        return raw, False
    out = bytearray()
    for o in range(0, len(raw), _FRAME):
        out += _CCTX.compress(raw[o:o+_FRAME])
    if len(out) >= len(raw) * 0.95:
        return raw, False
    dec = _DCTX.stream_reader(bytes(out), read_across_frames=True).read()
    if dec != raw:
        raise RuntimeError("zstd roundtrip verification failed")
    return bytes(out), True
`);
  const packOne = py.globals.get("_wn_pack_one");
  const enc = new TextEncoder();

  const keys = targets.map((t) => enc.encode(t.key));
  const tableEnd = 12 + keys.reduce((s, k) => s + 14 + k.length, 0);
  const blobs = [];
  const table = new Uint8Array(tableEnd);
  const tv = new DataView(table.buffer);
  table[0] = 0x57; table[1] = 0x4e; table[2] = 0x50; table[3] = 0x5a; // WNPZ
  tv.setUint32(4, targets.length, true);
  tv.setUint32(8, tableEnd, true);

  let tpos = 12;
  let off = tableEnd;
  let rawTotal = 0;
  let compressedCount = 0;

  for (let i = 0; i < targets.length; i += 1) {
    if (signal?.aborted) {
      throw new DOMException("dataz.pack build cancelled", "AbortError");
    }
    const t = targets[i];
    const raw = new Uint8Array(await t.file.arrayBuffer());
    rawTotal += raw.length;
    const pyRes = packOne(raw);
    const [blobPy, isComp] = pyRes.toJs({ create_proxies: false });
    pyRes.destroy();
    const blob = blobPy instanceof Uint8Array ? blobPy : new Uint8Array(blobPy);
    if (isComp) compressedCount += 1;

    tv.setUint32(tpos, off, true);
    tv.setUint32(tpos + 4, raw.length, true);
    tv.setUint32(tpos + 8, blob.length, true);
    tv.setUint16(tpos + 12, keys[i].length, true);
    table.set(keys[i], tpos + 14);
    tpos += 14 + keys[i].length;

    blobs.push(blob);
    off += blob.length;

    if (onProgress) {
      onProgress({
        stage: "dataz",
        done: i + 1,
        total: targets.length,
        label: `Packing ${i + 1}/${targets.length}: ${t.relPath}`,
      });
    }
    if ((i + 1) % 2 === 0) {
      await new Promise((r) => setTimeout(r, 0));
    }
  }

  const out = new Uint8Array(off);
  out.set(table, 0);
  let pos = tableEnd;
  for (const b of blobs) {
    out.set(b, pos);
    pos += b.length;
  }

  const elapsedSec = (performance.now() - t0) / 1000;
  return {
    datazPack: out,
    fileCount: targets.length,
    compressedCount,
    rawBytes: rawTotal,
    outBytes: out.length,
    elapsedSec,
  };
}

function parseProgramsBin(bin) {
  const dv = new DataView(bin.buffer, bin.byteOffset, bin.byteLength);
  const count = dv.getUint32(0, true);
  const recs = [];
  let p = 4;
  for (let i = 0; i < count; i += 1) {
    const key = dv.getBigUint64(p, true);
    const keyHex = key.toString(16).padStart(16, "0");
    const nu = dv.getUint32(p + 12, true);
    const ns = dv.getUint32(p + 16, true);
    const end = p + 20 + nu * 60 + ns * 52;
    recs.push({ keyHex, raw: bin.slice(p, end) });
    p = end;
  }
  return recs;
}

/**
 * Exact JS port of tools/dk/merge.py --only-new:
 * returns a mod's own dkshaders/ entries containing only programs NOT in the base game's programs.bin.
 */
export function mergeModShadersOnlyNew(baseProgramsBin, modShaderResult) {
  const baseKeys = new Set(parseProgramsBin(baseProgramsBin).map((r) => r.keyHex));
  const modRecs = parseProgramsBin(modShaderResult.programsBin);
  const modDkshMap = new Map();
  // Unpack WNPK to grab individual .dksh payloads
  const pk = modShaderResult.dkshPack;
  const pdv = new DataView(pk.buffer, pk.byteOffset, pk.byteLength);
  const pCount = pdv.getUint32(4, true);
  let tp = 12;
  const dec = new TextDecoder();
  for (let i = 0; i < pCount; i += 1) {
    const off = pdv.getUint32(tp, true);
    const sz = pdv.getUint32(tp + 4, true);
    const kl = pdv.getUint16(tp + 8, true);
    const name = dec.decode(pk.subarray(tp + 10, tp + 10 + kl));
    tp += 10 + kl;
    modDkshMap.set(name.toLowerCase(), pk.slice(off, off + sz));
  }

  const newRecs = [];
  const files = [];
  for (const r of modRecs) {
    if (baseKeys.has(r.keyHex)) continue;
    const v = modDkshMap.get(`dkshaders/${r.keyHex}.vsh.dksh`);
    const f = modDkshMap.get(`dkshaders/${r.keyHex}.fsh.dksh`);
    if (!v || !f) continue;
    baseKeys.add(r.keyHex);
    newRecs.push(r.raw);
    files.push({ name: `${r.keyHex}.vsh.dksh`, data: v });
    files.push({ name: `${r.keyHex}.fsh.dksh`, data: f });
  }
  const totalLen = 4 + newRecs.reduce((s, r) => s + r.length, 0);
  const merged = new Uint8Array(totalLen);
  new DataView(merged.buffer).setUint32(0, newRecs.length, true);
  let pos = 4;
  for (const r of newRecs) {
    merged.set(r, pos);
    pos += r.length;
  }
  return { newProgramCount: newRecs.length, programsBin: merged, files };
}

/**
 * Exact browser port of tools/nxmodpack.py:
 * builds Modules/<modName>/mod.pack (WNPZ zstd lvl 15, 128 KiB independent frames, :module.ini tie entry,
 * module.ini resource order, sounds.txt sound order).
 */
export async function buildModPackInBrowser(modName, modFiles, opts = {}) {
  const { frameKiB = 128, level = 15, signal, onProgress } = opts;
  const t0 = performance.now();
  const enc = new TextEncoder();

  const findSingle = (lowerName) =>
    modFiles.find((f) => f.relPath.toLowerCase() === lowerName) || null;
  const iniItem = findSingle("module.ini");
  if (!iniItem) throw new Error(`Mod "${modName}" is missing module.ini`);
  const iniText = await iniItem.file.text();
  const iniSize = iniItem.file.size;

  const listDir = (folderLower, exts) => {
    const out = [];
    for (const f of modFiles) {
      const parts = f.relPath.split("/").filter(Boolean);
      if (parts.length !== 2) continue;
      if (parts[0].toLowerCase() !== folderLower) continue;
      const low = parts[1].toLowerCase();
      if (exts.some((e) => low.endsWith(e))) out.push(f);
    }
    return out.sort((a, b) => a.relPath.toLowerCase().localeCompare(b.relPath.toLowerCase()));
  };

  const ordered = (items, orderList) => {
    const pos = new Map();
    orderList.forEach((o, i) => {
      const k = o.toLowerCase();
      if (!pos.has(k)) pos.set(k, i);
    });
    return [...items].sort((a, b) => {
      const ba = a.relPath.split("/")[1].toLowerCase();
      const bb = b.relPath.split("/")[1].toLowerCase();
      const pa = pos.has(ba) ? pos.get(ba) : pos.size;
      const pb = pos.has(bb) ? pos.get(bb) : pos.size;
      return pa !== pb ? pa - pb : ba.localeCompare(bb);
    });
  };

  const resOrder = [];
  for (const m of iniText.matchAll(/^\s*load_mod(?:ule)?_res\w*\s*=\s*([^\s#]+)/gm)) {
    resOrder.push(`${m[1]}.brf`);
  }
  const stItem = findSingle("sounds.txt");
  const sndOrder = [];
  if (stItem) {
    const stText = await stItem.file.text();
    for (const m of stText.matchAll(/^\s*(\S+\.\w{3,4})\s+\d+/gm)) {
      sndOrder.push(m[1]);
    }
  }

  const rawList = [
    ...ordered(listDir("resource", [".brf"]), resOrder),
    ...listDir("textures", [".dds"]),
    ...ordered(listDir("sounds", [".ogg", ".wav", ".flac", ".mp3"]), sndOrder),
  ];

  const seen = new Set();
  const targets = [];
  for (const f of rawList) {
    const k = `modules/${modName}/${f.relPath}`.toLowerCase();
    if (seen.has(k) || !/^[\x00-\x7f]*$/.test(k) || k.length > 190) continue;
    seen.add(k);
    targets.push({ key: k, keyBytes: enc.encode(k), file: f.file, relPath: f.relPath });
  }

  const py = await ensurePyodideZstd(onProgress);
  py.runPython(`
import zstandard as _zstd
_MFRAME = ${frameKiB * 1024}
_MCCTX = _zstd.ZstdCompressor(level=${level}, write_content_size=True)
_MDCTX = _zstd.ZstdDecompressor()
def _wn_modpack_one(raw_bytes):
    raw = bytes(raw_bytes)
    if not raw:
        return raw, False
    out = bytearray()
    for o in range(0, len(raw), _MFRAME):
        out += _MCCTX.compress(raw[o:o+_MFRAME])
    if len(out) >= len(raw) * 0.95:
        return raw, False
    dec = _MDCTX.stream_reader(bytes(out), read_across_frames=True).read()
    if dec != raw:
        raise RuntimeError("mod.pack zstd roundtrip failed")
    return bytes(out), True
`);
  const packOne = py.globals.get("_wn_modpack_one");
  const keyIni = enc.encode(":module.ini");
  const tableEnd = 12 + 14 + keyIni.length + targets.reduce((s, t) => s + 14 + t.keyBytes.length, 0);
  const table = new Uint8Array(tableEnd);
  const tv = new DataView(table.buffer);
  table[0] = 0x57; table[1] = 0x4e; table[2] = 0x50; table[3] = 0x5a;
  tv.setUint32(4, targets.length + 1, true);
  tv.setUint32(8, tableEnd, true);
  // First entry: :module.ini (size only)
  tv.setUint32(12, 0, true);
  tv.setUint32(16, iniSize, true);
  tv.setUint32(20, 0, true);
  tv.setUint16(24, keyIni.length, true);
  table.set(keyIni, 26);

  let tpos = 26 + keyIni.length;
  let off = tableEnd;
  let rawTotal = 0;
  let compressedCount = 0;
  const blobs = [];

  for (let i = 0; i < targets.length; i += 1) {
    if (signal?.aborted) throw new DOMException("mod.pack build cancelled", "AbortError");
    const t = targets[i];
    const raw = new Uint8Array(await t.file.arrayBuffer());
    rawTotal += raw.length;
    const pyRes = packOne(raw);
    const [blobPy, isComp] = pyRes.toJs({ create_proxies: false });
    pyRes.destroy();
    const blob = blobPy instanceof Uint8Array ? blobPy : new Uint8Array(blobPy);
    if (isComp) compressedCount += 1;

    tv.setUint32(tpos, off, true);
    tv.setUint32(tpos + 4, raw.length, true);
    tv.setUint32(tpos + 8, blob.length, true);
    tv.setUint16(tpos + 12, t.keyBytes.length, true);
    table.set(t.keyBytes, tpos + 14);
    tpos += 14 + t.keyBytes.length;

    blobs.push(blob);
    off += blob.length;
    if (onProgress) {
      onProgress({
        stage: "modpack",
        done: i + 1,
        total: targets.length,
        label: `mod.pack (${modName}) ${i + 1}/${targets.length}: ${t.relPath}`,
      });
    }
    if ((i + 1) % 4 === 0) await new Promise((r) => setTimeout(r, 0));
  }

  const out = new Uint8Array(off);
  out.set(table, 0);
  let pos = tableEnd;
  for (const b of blobs) {
    out.set(b, pos);
    pos += b.length;
  }
  return {
    modPack: out,
    fileCount: targets.length,
    compressedCount,
    rawBytes: rawTotal,
    outBytes: out.length,
    elapsedSec: (performance.now() - t0) / 1000,
  };
}
