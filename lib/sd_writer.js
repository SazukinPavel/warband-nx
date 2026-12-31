// Direct SD-card / folder writer using the File System Access API (Chrome/Edge on HTTPS or localhost).
// Streams files one by one so ~1.5 GB game installs never blow up browser RAM.

import { isExcludedGamePath } from "./core.js";

export function isDirectoryPickerSupported() {
  return typeof globalThis.window !== "undefined" && typeof globalThis.window.showDirectoryPicker === "function";
}

async function getNestedDir(rootHandle, parts, dirCache) {
  let cur = rootHandle;
  let key = "";
  for (const part of parts) {
    key = key ? `${key}/${part}` : part;
    if (dirCache.has(key)) {
      cur = dirCache.get(key);
    } else {
      cur = await cur.getDirectoryHandle(part, { create: true });
      dirCache.set(key, cur);
    }
  }
  return cur;
}

async function writeFileAt(rootHandle, relPath, payload, dirCache) {
  const parts = relPath.split("/").filter(Boolean);
  const fileName = parts.pop();
  const dir = await getNestedDir(rootHandle, parts, dirCache);
  const fh = await dir.getFileHandle(fileName, { create: true });
  const w = await fh.createWritable();
  if (typeof payload.stream === "function") {
    await payload.stream().pipeTo(w);
  } else {
    await w.write(payload);
    await w.close();
  }
}

/**
 * Builds the exact list of files that belong at the root of the Switch SD card,
 * matching build.sh step 6:
 *   - switch/warband_dk.nro
 *   - switch/warband/dksh.pack
 *   - switch/warband/dkshaders/programs.bin
 *   - switch/warband/dataz.pack
 *   - switch/warband/glsl.pack (if Mesa fallback enabled)
 *   - all game files not excluded by build.sh (and excluding TexturesHD/ when includeHd is false)
 */
export function collectSdOutputPlan({
  gameFiles = [],
  shaderOut,
  datazOut,
  nroOut,
  includeHd = true,
  excludedMods = [],
  modOutputs = [],
}) {
  const plan = [];
  const excludedModSet = new Set(excludedMods.map((n) => n.toLowerCase()));
  if (nroOut?.nroBytes) {
    plan.push({ dest: "switch/warband_dk.nro", payload: nroOut.nroBytes });
  }
  if (shaderOut?.dkshPack) {
    plan.push({ dest: "switch/warband/dksh.pack", payload: shaderOut.dkshPack });
  }
  if (shaderOut?.programsBin) {
    plan.push({ dest: "switch/warband/dkshaders/programs.bin", payload: shaderOut.programsBin });
  }
  if (shaderOut?.glslPack) {
    plan.push({ dest: "switch/warband/glsl.pack", payload: shaderOut.glslPack });
  }
  if (datazOut?.datazPack) {
    plan.push({ dest: "switch/warband/dataz.pack", payload: datazOut.datazPack });
  }
  for (const item of gameFiles) {
    const rel = item.relPath.replace(/^\/+/, "");
    if (!rel || isExcludedGamePath(rel)) continue;
    const parts = rel.split("/");
    if (!includeHd && parts[0] === "TexturesHD") continue;
    if (parts[0] === "Modules" && parts.length >= 2 && excludedModSet.has(parts[1].toLowerCase())) {
      continue;
    }
    plan.push({ dest: `switch/warband/${rel}`, payload: item.file });
  }
  for (const mo of modOutputs) {
    if (!mo?.name) continue;
    if (!mo.fromGameFolder && Array.isArray(mo.files)) {
      for (const f of mo.files) {
        plan.push({ dest: `switch/warband/Modules/${mo.name}/${f.relPath}`, payload: f.file });
      }
    }
    if (mo.modPack) {
      plan.push({ dest: `switch/warband/Modules/${mo.name}/mod.pack`, payload: mo.modPack });
    }
    if (mo.mergedShaders?.programsBin) {
      plan.push({
        dest: `switch/warband/Modules/${mo.name}/dkshaders/programs.bin`,
        payload: mo.mergedShaders.programsBin,
      });
    }
    if (Array.isArray(mo.mergedShaders?.files)) {
      for (const mf of mo.mergedShaders.files) {
        plan.push({ dest: `switch/warband/Modules/${mo.name}/dkshaders/${mf.name}`, payload: mf.data });
      }
    }
  }
  return plan;
}

export async function writeBuildToSdDirectory(rootHandle, plan, { signal, onProgress } = {}) {
  const dirCache = new Map();
  for (let i = 0; i < plan.length; i += 1) {
    if (signal?.aborted) {
      throw new DOMException("SD card write cancelled", "AbortError");
    }
    const { dest, payload } = plan[i];
    await writeFileAt(rootHandle, dest, payload, dirCache);
    if (onProgress && (i % 10 === 0 || i + 1 === plan.length)) {
      onProgress({ done: i + 1, total: plan.length, label: `Writing ${i + 1}/${plan.length}: ${dest}` });
    }
  }
  return { fileCount: plan.length };
}
