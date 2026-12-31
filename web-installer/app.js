import {
  SHA_1174,
  REQUIRED_ENTRIES,
  analyzeGameFolder,
  analyzeModFolder,
  validateModName,
  estimateSdBytes,
  buildCliCommand,
  generateBuildScript,
  buildInstallReadme,
  buildManifestJson,
  buildSdTreePreview,
  computeSha256Hex,
  formatBytes,
} from "./lib/core.js";
import { buildZipBlob } from "./lib/zip.js";
import {
  compileShadersInBrowser,
  buildDatazInBrowser,
  buildModPackInBrowser,
  mergeModShadersOnlyNew,
} from "./lib/browser_pipeline.js";
import { buildWarbandNroInBrowser } from "./lib/browser_nro.js";
import { OPT } from "./lib/build_spec.js";
import {
  isDirectoryPickerSupported,
  collectSdOutputPlan,
  writeBuildToSdDirectory,
} from "./lib/sd_writer.js";

const state = {
  game: null,
  hash: null, // { hex, match }
  mods: [], // [{ name, pack, hasShaders, wseHint, bytes, fileCount, files, sourcePath, known }]
  detectedModSelection: new Map(), // modName -> boolean (for mods inside game/Modules/)
  modOutputs: [], // [{ name, fromGameFolder, files, modPack, mergedShaders }]
  abortCtrl: null,
  wasmAbortCtrl: null,
  shaderOut: null,
  datazOut: null,
  nroOut: null,
  autoWarbandDir: "",
};

const $ = (id) => document.getElementById(id);

function escapeHtml(str) {
  return String(str)
    .replace(/&/g, "&amp;")
    .replace(/</g, "&lt;")
    .replace(/>/g, "&gt;")
    .replace(/"/g, "&quot;");
}

function getOptions() {
  const jobsRaw = $("opt-jobs").value.trim();
  const jobs = jobsRaw ? Math.max(1, Math.min(128, parseInt(jobsRaw, 10) || 0)) : 0;
  return {
    includeMesa: $("opt-mesa").checked,
    includeHd: $("opt-hd").checked,
    pgoMode: $("opt-pgo").value,
    jobs,
    warbandDir: $("opt-warband-dir").value.trim() || "/path/to/MountBlade Warband",
    outDir: $("opt-out-dir").value.trim() || "./out",
  };
}

function setAlert(elId, kind, html) {
  const el = $(elId);
  if (!html) {
    el.innerHTML = "";
    return;
  }
  el.innerHTML = `<div class="alert ${kind}">${html}</div>`;
}

function updateGlobalBadge() {
  const b = $("global-badge");
  b.className = "badge";
  if (!state.game && !state.hash) {
    b.textContent = "Waiting for game folder";
    return;
  }
  if (state.hash?.match && (!state.game || state.game.missing.length === 0)) {
    b.classList.add("ok");
    b.textContent = "Verified: Linux 1.174";
    return;
  }
  if (state.hash && !state.hash.match) {
    b.classList.add("err");
    b.textContent = "SHA-256 mismatch";
    return;
  }
  if (state.game && state.game.missing.length > 0) {
    b.classList.add("warn");
    b.textContent = `Missing ${state.game.missing.length} item(s)`;
    return;
  }
  b.classList.add("warn");
  b.textContent = "Needs verification";
}

function renderChecklist() {
  const list = $("req-checklist");
  if (!state.game) {
    list.hidden = true;
    list.innerHTML = "";
    return;
  }
  const missingSet = new Set(state.game.missing);
  list.innerHTML = REQUIRED_ENTRIES.map((entry) => {
    const ok = !missingSet.has(entry);
    return `<li class="${ok ? "ok" : "err"}"><span>${escapeHtml(entry)}</span><span>${ok ? "OK" : "MISSING"}</span></li>`;
  }).join("");
  list.hidden = false;
}

function renderGameStats() {
  const box = $("game-stats");
  if (!state.game) {
    box.hidden = true;
    box.innerHTML = "";
    return;
  }
  box.innerHTML = `
    <div class="stat"><div class="k">Files scanned</div><div class="v">${state.game.fileCount}</div></div>
    <div class="stat"><div class="k">Base game (copied)</div><div class="v">${formatBytes(state.game.copiedBaseBytes)}</div></div>
    <div class="stat"><div class="k">TexturesHD</div><div class="v">${state.game.hasTexturesHd ? formatBytes(state.game.hdBytes) : "Absent"}</div></div>
    <div class="stat"><div class="k">Excluded Linux/Steam</div><div class="v">${formatBytes(state.game.excludedBytes)}</div></div>
  `;
  box.hidden = false;
}

function getInFolderMods() {
  return (state.game?.modules || []).filter((m) => m.name.toLowerCase() !== "native");
}

function getSelectedInFolderMods() {
  return getInFolderMods().filter((m) => Boolean(state.detectedModSelection.get(m.name)));
}

function getUncheckedInFolderModNames() {
  return getInFolderMods()
    .filter((m) => !state.detectedModSelection.get(m.name))
    .map((m) => m.name);
}

function getSelectedBuildMods() {
  const out = [];
  for (const mod of getSelectedInFolderMods()) {
    const prefix = `Modules/${mod.name}/`;
    const files = (state.game?.files || [])
      .filter((f) => f.relPath.startsWith(prefix))
      .map((f) => ({ ...f, relPath: f.relPath.slice(prefix.length) }));
    out.push({
      name: mod.name,
      pack: true,
      hasShaders: mod.hasShaders,
      bytes: mod.bytes,
      fileCount: mod.fileCount,
      files,
      fromGameFolder: true,
    });
  }
  for (const mod of state.mods) {
    out.push({ ...mod, fromGameFolder: false });
  }
  return out;
}

function renderDetectedMods() {
  const panel = $("detected-mods-panel");
  if (!panel) return;
  if (!state.game) {
    panel.hidden = true;
    panel.innerHTML = "";
    return;
  }
  const inMods = getInFolderMods();
  const rows = [];
  rows.push(`
    <label class="opt" style="opacity:0.9;cursor:default;">
      <input type="checkbox" checked disabled />
      <div>
        <strong>Native</strong> <span class="badge ok">Always included</span>
        <div class="muted" style="font-size:0.8rem;">Base game module</div>
      </div>
    </label>`);
  for (const m of inMods) {
    const checked = Boolean(state.detectedModSelection.get(m.name));
    rows.push(`
    <label class="opt" style="cursor:pointer;">
      <input type="checkbox" class="detected-mod-toggle" data-mod-name="${escapeHtml(m.name)}" ${checked ? "checked" : ""} ${m.hasModuleIni ? "" : "disabled"} />
      <div>
        <strong>${escapeHtml(m.name)}</strong>
        <span class="muted">(${formatBytes(m.bytes)}, ${m.fileCount} files)</span>
        ${m.hasShaders ? `<span class="badge warn">Custom shaders</span>` : ""}
        ${m.hasModuleIni ? "" : `<span class="badge err">Missing module.ini</span>`}
        <div class="muted" style="font-size:0.8rem;">Detected in <code>Modules/${escapeHtml(m.name)}/</code> — ${checked ? "will build <code>mod.pack</code>" + (m.hasShaders ? " &amp; shaders" : "") : "skipped"}</div>
      </div>
    </label>`);
  }
  for (let i = 0; i < state.mods.length; i += 1) {
    const m = state.mods[i];
    rows.push(`
    <div class="opt" style="justify-content:space-between;align-items:center;">
      <div style="display:flex;gap:10px;align-items:flex-start;flex:1;min-width:0;">
        <input type="checkbox" checked disabled />
        <div style="min-width:0;overflow-wrap:anywhere;">
          <strong>${escapeHtml(m.name)}</strong>
          <span class="muted">(${formatBytes(m.bytes)}, ${m.fileCount} files)</span>
          <span class="badge ok">Added</span>
          ${m.hasShaders ? `<span class="badge warn">Custom shaders</span>` : ""}
          ${m.wseHint ? `<span class="badge err">Possible WSE</span>` : ""}
          <div class="muted" style="font-size:0.8rem;">${m.pack !== false ? `Will build <code>mod.pack</code>${m.hasShaders ? " &amp; shaders" : ""}` : "Files only (<code>mod.pack</code> off)"} &rarr; <code>switch/warband/Modules/${escapeHtml(m.name)}/</code></div>
        </div>
      </div>
      <button type="button" class="detected-mod-remove-btn" data-idx="${i}" style="flex-shrink:0;">Remove</button>
    </div>`);
  }
  panel.innerHTML = `
    <div style="display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:8px;margin-bottom:8px;">
      <div>
        <h3 style="margin:0;">Modules &amp; Mods</h3>
        <div class="muted" style="font-size:0.8rem;">
          ${inMods.length ? `Found ${inMods.length} extra mod(s) inside <code>Modules/</code>.` : `No extra mods found in <code>Modules/</code>.`}
          Pick a single mod folder or the whole <code>steamapps/workshop/content/48700/</code> folder.
        </div>
      </div>
      <label class="btn-label" for="mod-dir-input">+ Add Workshop / Mod Folder</label>
    </div>
    <div id="detected-mods-status"></div>
    <div style="display:grid;gap:8px;">${rows.join("")}</div>
  `;
  panel.hidden = false;

  panel.querySelectorAll(".detected-mod-toggle").forEach((cb) => {
    cb.addEventListener("change", (e) => {
      state.detectedModSelection.set(e.target.dataset.modName, e.target.checked);
      state.modOutputs = [];
      renderDetectedMods();
      renderEstimatesAndCmd();
    });
  });
  panel.querySelectorAll(".detected-mod-remove-btn").forEach((btn) => {
    btn.addEventListener("click", (e) => {
      const idx = Number(e.target.dataset.idx);
      state.mods.splice(idx, 1);
      state.modOutputs = [];
      setAlert("mod-status", "", "");
      refreshAll();
    });
  });
}

function renderMods() {
  const container = $("mods-list");
  if (!state.mods.length) {
    container.innerHTML = `<p class="muted" style="margin-top:8px;">No external mods added. (Base <code>Native</code> is always included.)</p>`;
    $("download-mods-zip-btn").disabled = true;
    return;
  }
  $("download-mods-zip-btn").disabled = false;
  container.innerHTML = state.mods
    .map(
      (mod, idx) => `
    <div class="mod-item" data-idx="${idx}">
      <div>
        <div>
          <input type="text" class="mod-name-input" data-idx="${idx}" value="${escapeHtml(mod.name)}" aria-label="Mod name" />
          <span class="muted">(${formatBytes(mod.bytes)}, ${mod.fileCount} files)</span>
          ${mod.known ? `<span class="badge ok">${escapeHtml(mod.known.title)}</span>` : ""}
          ${mod.hasShaders ? `<span class="badge warn">Custom shaders</span>` : ""}
          ${mod.wseHint ? `<span class="badge err">Possible WSE (unsupported)</span>` : ""}
        </div>
        <div class="muted" style="font-size:0.8rem;margin-top:4px;">
          Target: <code>sdmc:/switch/warband/Modules/${escapeHtml(mod.name)}/</code>
          ${mod.hasShaders ? " — note: custom shaders require <code>mod.sh</code> on PC." : ""}
        </div>
      </div>
      <div style="display:flex;align-items:center;gap:12px;">
        <label style="font-size:0.85rem;display:flex;align-items:center;gap:6px;cursor:pointer;">
          <input type="checkbox" class="mod-pack-toggle" data-idx="${idx}" ${mod.pack !== false ? "checked" : ""} />
          mod.pack
        </label>
        <button type="button" class="mod-remove-btn" data-idx="${idx}">Remove</button>
      </div>
    </div>`
    )
    .join("");

  container.querySelectorAll(".mod-name-input").forEach((inp) => {
    inp.addEventListener("change", (e) => {
      const idx = Number(e.target.dataset.idx);
      const others = state.mods.filter((_, i) => i !== idx).map((m) => m.name);
      const res = validateModName(e.target.value, others);
      if (!res.ok) {
        setAlert("mod-status", "err", escapeHtml(res.error));
        e.target.value = state.mods[idx].name;
        return;
      }
      state.mods[idx].name = res.value;
      setAlert("mod-status", "", "");
      refreshAll();
    });
  });

  container.querySelectorAll(".mod-pack-toggle").forEach((chk) => {
    chk.addEventListener("change", (e) => {
      const idx = Number(e.target.dataset.idx);
      state.mods[idx].pack = e.target.checked;
      refreshAll();
    });
  });

  container.querySelectorAll(".mod-remove-btn").forEach((btn) => {
    btn.addEventListener("click", (e) => {
      const idx = Number(e.target.dataset.idx);
      state.mods.splice(idx, 1);
      setAlert("mod-status", "", "");
      refreshAll();
    });
  });
}

function renderEstimatesAndCmd() {
  const opts = getOptions();
  $("est-mods-count").textContent = String(state.mods.length);
  $("est-sd-value").textContent = state.game
    ? `~${formatBytes(estimateSdBytes(state.game, opts, state.mods))}`
    : "—";
  $("cli-preview").textContent = buildCliCommand(opts);
  const tree = $("sd-tree-preview");
  if (tree) tree.textContent = buildSdTreePreview(opts, state.mods);
}

function renderBuildOutputs() {
  const panel = $("build-outputs-panel");
  if (!panel) return;
  const items = [];
  if (state.nroOut?.nroBytes) {
    items.push({
      id: "out-dl-nro",
      label: "warband_dk.nro",
      meta: `${formatBytes(state.nroOut.nroBytes.length)} · sdmc:/switch/warband_dk.nro`,
      action: () => downloadBlob("warband_dk.nro", new Blob([state.nroOut.nroBytes], { type: "application/octet-stream" })),
    });
  }
  if (state.shaderOut?.dkshPack && state.shaderOut?.programsBin) {
    items.push({
      id: "out-dl-shaders",
      label: "Shaders ZIP (dksh.pack + programs.bin)",
      meta: `${formatBytes(state.shaderOut.dkshPack.length + state.shaderOut.programsBin.length)} · sdmc:/switch/warband/`,
      action: () => {
        const entries = [
          { name: "switch/warband/dksh.pack", data: state.shaderOut.dkshPack },
          { name: "switch/warband/dkshaders/programs.bin", data: state.shaderOut.programsBin },
        ];
        if (state.shaderOut.glslPack) entries.push({ name: "switch/warband/glsl.pack", data: state.shaderOut.glslPack });
        downloadBlob("warband-nx-shaders-sd.zip", buildZipBlob(entries));
      },
    });
  }
  if (state.datazOut?.datazPack) {
    items.push({
      id: "out-dl-dataz",
      label: "dataz.pack",
      meta: `${formatBytes(state.datazOut.datazPack.length)} · sdmc:/switch/warband/dataz.pack`,
      action: () => downloadBlob("dataz.pack", new Blob([state.datazOut.datazPack], { type: "application/octet-stream" })),
    });
  }
  for (let i = 0; i < (state.modOutputs || []).length; i += 1) {
    const mo = state.modOutputs[i];
    if (mo.modPack) {
      items.push({
        id: `out-dl-modpack-${i}`,
        label: `${mo.name}/mod.pack`,
        meta: `${formatBytes(mo.modPack.length)} · sdmc:/switch/warband/Modules/${mo.name}/mod.pack`,
        action: () => downloadBlob(`${mo.name}-mod.pack`, new Blob([mo.modPack], { type: "application/octet-stream" })),
      });
    }
    if (mo.mergedShaders?.programsBin) {
      items.push({
        id: `out-dl-modsh-${i}`,
        label: `${mo.name}/dkshaders ZIP`,
        meta: `Custom shaders · sdmc:/switch/warband/Modules/${mo.name}/dkshaders/`,
        action: () => {
          const entries = [
            { name: `switch/warband/Modules/${mo.name}/dkshaders/programs.bin`, data: mo.mergedShaders.programsBin },
          ];
          for (const mf of mo.mergedShaders.files || []) {
            entries.push({ name: `switch/warband/Modules/${mo.name}/dkshaders/${mf.name}`, data: mf.data });
          }
          downloadBlob(`${mo.name}-dkshaders-sd.zip`, buildZipBlob(entries));
        },
      });
    }
  }
  if (!items.length) {
    panel.hidden = true;
    panel.innerHTML = "";
    return;
  }
  panel.innerHTML = `
    <h3 style="margin:0 0 8px;">Ready files (direct download — no ZIP limit)</h3>
    <div style="display:grid;gap:8px;">
      ${items
        .map(
          (it) => `
      <div class="opt" style="justify-content:space-between;align-items:center;">
        <div style="min-width:0;overflow-wrap:anywhere;">
          <strong><code>${escapeHtml(it.label)}</code></strong>
          <div class="muted" style="font-size:0.8rem;">${escapeHtml(it.meta)}</div>
        </div>
        <button type="button" id="${it.id}" style="flex-shrink:0;">Download</button>
      </div>`
        )
        .join("")}
    </div>
  `;
  panel.hidden = false;
  for (const it of items) {
    $(it.id)?.addEventListener("click", () => {
      try {
        it.action();
      } catch (err) {
        setAlert("wasm-status", "err", `Download failed: ${escapeHtml(err.message)}`);
      }
    });
  }
}

function refreshAll() {
  updateGlobalBadge();
  renderChecklist();
  renderGameStats();
  renderDetectedMods();
  renderMods();
  renderBuildOutputs();
  renderEstimatesAndCmd();
  $("clear-game-btn").disabled = !state.game && !state.hash;

  const hasShaders = Boolean(
    state.game?.files?.some((f) => f.relPath.startsWith("GLShadersOptimized/"))
  );
  const hasAssets = Boolean(
    state.game?.files?.some((f) =>
      /^(Textures|CommonRes|Sounds)\//.test(f.relPath)
    )
  );
  const hasValidBin = Boolean(state.hash?.match && state.game?.mainBinary?.file);
  const wasmBusy = Boolean(state.wasmAbortCtrl);
  const buildReady = Boolean(state.shaderOut && state.datazOut && state.nroOut);
  if ($("build-all-btn")) $("build-all-btn").disabled = !(hasShaders && hasAssets && hasValidBin) || wasmBusy;
  if ($("download-all-btn")) $("download-all-btn").disabled = !buildReady;
  if ($("save-sd-btn")) {
    const canPick = isDirectoryPickerSupported();
    $("save-sd-btn").hidden = !canPick;
    $("save-sd-btn").disabled = !buildReady || wasmBusy;
  }
  if ($("build-shaders-btn")) $("build-shaders-btn").disabled = !hasShaders || wasmBusy;
  if ($("build-dataz-btn")) $("build-dataz-btn").disabled = !hasAssets || wasmBusy;
  if ($("build-nro-btn")) $("build-nro-btn").disabled = !hasValidBin || wasmBusy;
  if ($("download-shaders-btn")) $("download-shaders-btn").disabled = !state.shaderOut;
  if ($("download-dataz-btn")) $("download-dataz-btn").disabled = !state.datazOut;
  if ($("download-nro-btn")) $("download-nro-btn").disabled = !state.nroOut;
  if ($("cancel-wasm-btn")) $("cancel-wasm-btn").disabled = !wasmBusy;
}

function setVerifyProgress(active, label = "", pct = 0) {
  const wrap = $("verify-progress-wrap");
  wrap.classList.toggle("active", active);
  $("verify-progress-label").textContent = label;
  $("verify-progress-fill").style.width = `${Math.max(0, Math.min(100, pct))}%`;
  $("cancel-verify-btn").disabled = !active;
}

async function handleVerifyBinary(file) {
  if (state.abortCtrl) state.abortCtrl.abort();
  const ctrl = new AbortController();
  state.abortCtrl = ctrl;
  setVerifyProgress(true, `Hashing ${file.name} (${formatBytes(file.size)}) locally...`, 15);
  try {
    const hex = await computeSha256Hex(file, {
      signal: ctrl.signal,
      onProgress: ({ loaded, total }) => {
        const pct = total ? Math.round((loaded / total) * 90) : 50;
        setVerifyProgress(true, `Hashing ${file.name}...`, pct);
      },
    });
    const match = hex === SHA_1174;
    state.hash = { hex, match };
    setVerifyProgress(false);
    if (match) {
      setAlert(
        "game-status",
        "ok",
        `<strong>Verified!</strong> <code>mb_warband_linux</code> matches Steam Linux 1.174.<br><span class="mono">${hex}</span>`
      );
    } else {
      setAlert(
        "game-status",
        "err",
        `<strong>Unsupported binary (SHA-256 mismatch).</strong> Only Steam Linux 1.174 is supported.<br>Got: <span class="mono">${hex}</span><br>Expected: <span class="mono">${SHA_1174}</span>`
      );
    }
  } catch (err) {
    setVerifyProgress(false);
    if (err.name === "AbortError") {
      setAlert("game-status", "warn", "Verification cancelled.");
    } else {
      setAlert("game-status", "err", `Failed to read file: ${escapeHtml(err.message)}`);
    }
  } finally {
    if (state.abortCtrl === ctrl) state.abortCtrl = null;
    refreshAll();
  }
}

async function handleGameFileList(fileList) {
  const files = [...fileList];
  if (!files.length) return;
  const items = files.map((f) => ({
    relPath: f.webkitRelativePath || f.name,
    size: f.size,
    file: f,
  }));
  state.game = analyzeGameFolder(items);
  state.hash = null;
  state.detectedModSelection = new Map();
  state.modOutputs = [];
  for (const m of state.game.modules) {
    if (m.name.toLowerCase() !== "native") {
      state.detectedModSelection.set(m.name, Boolean(m.hasModuleIni));
    }
  }

  if (state.game.rootName) {
    const cur = $("opt-warband-dir").value.trim();
    if (!cur || cur === state.autoWarbandDir) {
      $("opt-warband-dir").value = state.game.rootName;
      state.autoWarbandDir = state.game.rootName;
    }
  }
  $("opt-hd").checked = Boolean(state.game.hasTexturesHd);

  if (state.game.hasWindowsExe && !state.game.mainBinary) {
    setAlert(
      "game-status",
      "err",
      "<strong>Windows version detected (<code>mb_warband.exe</code>).</strong> Only the Steam <strong>Linux 1.174</strong> build works. See <code>docs/BUILDING.md</code> for SteamCMD instructions."
    );
    refreshAll();
    return;
  }

  if (!state.game.mainBinary) {
    setAlert(
      "game-status",
      "err",
      "<strong>Missing <code>mb_warband_linux</code>.</strong> Pick the root Mount &amp; Blade: Warband Linux folder."
    );
    refreshAll();
    return;
  }

  refreshAll();
  await handleVerifyBinary(state.game.mainBinary.file);
  if (state.game.missing.length > 0 && state.hash?.match) {
    setAlert(
      "game-status",
      "warn",
      `<code>mb_warband_linux</code> matches 1.174, but required entries are missing: <code>${escapeHtml(state.game.missing.join(", "))}</code>.`
    );
  }
}

async function readDroppedEntries(dataTransfer) {
  const items = [...(dataTransfer.items || [])];
  if (!items.length || !items[0].webkitGetAsEntry) {
    return [...(dataTransfer.files || [])].map((f) => ({
      relPath: f.webkitRelativePath || f.name,
      size: f.size,
      file: f,
    }));
  }
  const out = [];
  async function walk(entry, prefix = "") {
    if (entry.isFile) {
      await new Promise((resolve) => {
        entry.file(
          (f) => {
            out.push({ relPath: prefix + f.name, size: f.size, file: f });
            resolve();
          },
          () => resolve()
        );
      });
    } else if (entry.isDirectory) {
      const reader = entry.createReader();
      let batch;
      do {
        batch = await new Promise((resolve) => reader.readEntries(resolve, () => resolve([])));
        for (const child of batch) {
          await walk(child, `${prefix}${entry.name}/`);
        }
      } while (batch.length > 0);
    }
  }
  for (const item of items) {
    const entry = item.webkitGetAsEntry();
    if (entry) await walk(entry, "");
  }
  return out;
}

function downloadBlob(filename, blob) {
  const url = URL.createObjectURL(blob);
  const a = document.createElement("a");
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 5000);
}

// Event bindings
$("game-dir-input").addEventListener("change", (e) => {
  handleGameFileList(e.target.files);
  e.target.value = "";
});

$("bin-only-input").addEventListener("change", (e) => {
  const f = e.target.files?.[0];
  if (f) {
    state.game = null;
    handleVerifyBinary(f);
  }
  e.target.value = "";
});

$("cancel-verify-btn").addEventListener("click", () => {
  if (state.abortCtrl) state.abortCtrl.abort();
});

$("clear-game-btn").addEventListener("click", () => {
  if (state.abortCtrl) state.abortCtrl.abort();
  if (state.wasmAbortCtrl) state.wasmAbortCtrl.abort();
  state.game = null;
  state.hash = null;
  state.detectedModSelection = new Map();
  state.modOutputs = [];
  state.shaderOut = null;
  state.datazOut = null;
  state.nroOut = null;
  if ($("opt-warband-dir").value.trim() === state.autoWarbandDir) {
    $("opt-warband-dir").value = "";
  }
  state.autoWarbandDir = "";
  setVerifyProgress(false);
  setWasmProgress(false);
  setAlert("game-status", "", "");
  setAlert("wasm-status", "", "");
  refreshAll();
});

let wasmStartMs = 0;
let wasmLastLabel = "";
let wasmTimerId = null;

function formatElapsed(ms) {
  const sec = Math.max(0, Math.floor(ms / 1000));
  const m = String(Math.floor(sec / 60)).padStart(2, "0");
  const s = String(sec % 60).padStart(2, "0");
  return `${m}:${s}`;
}

function setWasmProgress(active, label = "", pct = 0) {
  const wrap = $("wasm-progress-wrap");
  if (!wrap) return;
  wrap.classList.toggle("active", active);
  if (active) {
    if (!wasmStartMs) wasmStartMs = Date.now();
    wasmLastLabel = label;
    $("wasm-progress-label").textContent = `[${formatElapsed(Date.now() - wasmStartMs)}] ${label}`;
    $("wasm-progress-fill").style.width = `${Math.max(0, Math.min(100, pct))}%`;
    if (!wasmTimerId) {
      wasmTimerId = setInterval(() => {
        if (!wasmStartMs) return;
        $("wasm-progress-label").textContent = `[${formatElapsed(Date.now() - wasmStartMs)}] ${wasmLastLabel}`;
      }, 1000);
    }
  } else {
    wasmStartMs = 0;
    wasmLastLabel = "";
    if (wasmTimerId) {
      clearInterval(wasmTimerId);
      wasmTimerId = null;
    }
    $("wasm-progress-label").textContent = label;
    $("wasm-progress-fill").style.width = `${Math.max(0, Math.min(100, pct))}%`;
  }
}

$("cancel-wasm-btn")?.addEventListener("click", () => {
  if (state.wasmAbortCtrl) state.wasmAbortCtrl.abort();
});

$("build-all-btn")?.addEventListener("click", async () => {
  if (!state.game?.files?.length || !state.game?.mainBinary?.file || !state.hash?.match) return;
  if (state.nroOut && typeof window.confirm === "function") {
    if (!window.confirm("A finished build is already in memory. Rebuild from scratch and discard it?")) {
      return;
    }
  }
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  state.shaderOut = null;
  state.datazOut = null;
  state.nroOut = null;
  state.modOutputs = [];
  refreshAll();
  const opts = getOptions();
  const selectedMods = getSelectedBuildMods();
  try {
    setWasmProgress(true, "Step 1/3: Compiling shaders (dksh.pack)...", 2);
    const shaderRes = await compileShadersInBrowser(state.game.files, {
      includeMesa: opts.includeMesa,
      waterSmooth: true,
      signal: ctrl.signal,
      onProgress: ({ done, total, label }) => {
        const pct = 2 + Math.round((done / Math.max(1, total)) * 10);
        setWasmProgress(true, `Step 1/3: ${label}`, pct);
      },
    });
    state.shaderOut = shaderRes;

    setWasmProgress(true, "Step 2/3: Packing game assets (dataz.pack)...", 12);
    const datazRes = await buildDatazInBrowser(state.game.files, {
      includeHd: opts.includeHd && Boolean(state.game.hasTexturesHd),
      signal: ctrl.signal,
      onProgress: ({ done, total, label }) => {
        const pct = 12 + Math.round((done / Math.max(1, total)) * 20);
        setWasmProgress(true, `Step 2/3: ${label}`, pct);
      },
    });
    state.datazOut = datazRes;

    const iconDdsFile =
      state.game?.files?.find((f) => /^textures\/main_menu_nord\.dds$/i.test(f.relPath))?.file || null;
    setWasmProgress(true, "Step 3/3: Lifting & compiling warband_dk.nro...", 32);
    const nroRes = await buildWarbandNroInBrowser(state.game.mainBinary.file, {
      opt: OPT,
      iconDdsFile,
      signal: ctrl.signal,
      onProgress: ({ stage, done, total, label }) => {
        let pct = 34;
        if (stage === "lift") pct = 40;
        else if (stage === "compile") pct = 48 + Math.round((done / Math.max(1, total)) * 44);
        else if (stage === "link") pct = 93;
        else if (stage === "nro") pct = 95;
        setWasmProgress(true, `Step 3/3: ${label}`, pct);
      },
    });
    state.nroOut = nroRes;

    const builtMods = [];
    for (let i = 0; i < selectedMods.length; i += 1) {
      const mod = selectedMods[i];
      let modPack = null;
      let mergedShaders = null;
      if (mod.pack !== false) {
        setWasmProgress(true, `Packing mod ${i + 1}/${selectedMods.length}: ${mod.name}...`, 96);
        const mp = await buildModPackInBrowser(mod.name, mod.files, {
          signal: ctrl.signal,
          onProgress: ({ label }) => setWasmProgress(true, `[${mod.name}] ${label}`, 97),
        });
        modPack = mp.modPack;
      }
      const hasGlslShaders =
        mod.hasShaders &&
        mod.files.some(
          (f) =>
            f.relPath.startsWith("GLShadersOptimized/") &&
            f.relPath.toLowerCase().endsWith(".glsl")
        );
      if (hasGlslShaders) {
        setWasmProgress(true, `Compiling shaders for mod ${mod.name}...`, 98);
        const modSh = await compileShadersInBrowser(mod.files, {
          includeMesa: false,
          waterSmooth: true,
          signal: ctrl.signal,
          onProgress: ({ label }) => setWasmProgress(true, `[${mod.name}] ${label}`, 98),
        });
        mergedShaders = mergeModShadersOnlyNew(shaderRes.programsBin, modSh);
      }
      builtMods.push({
        name: mod.name,
        fromGameFolder: mod.fromGameFolder,
        files: mod.files,
        modPack,
        mergedShaders,
      });
    }
    state.modOutputs = builtMods;

    setWasmProgress(false);
    setAlert(
      "wasm-status",
      shaderRes.failedCount === 0 ? "ok" : "warn",
      `<strong>Done! Ready for your Switch SD card.</strong> ` +
        `Shaders: ${shaderRes.shaderCount} (${shaderRes.failedCount} failed) · ` +
        `<code>dataz.pack</code>: ${formatBytes(datazRes.datazPack.length)} · ` +
        `<code>warband_dk.nro</code>: ${formatBytes(nroRes.nroBytes.length)} (${nroRes.hasIcon ? "with icon" : "NACP only"})` +
        (builtMods.length ? ` · Mods prepared: ${builtMods.length}` : "") +
        `.`
    );
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("wasm-status", "warn", "Build cancelled.");
    } else {
      setAlert("wasm-status", "err", `Build failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

$("save-sd-btn")?.addEventListener("click", async () => {
  if (!state.shaderOut || !state.datazOut || !state.nroOut || !state.game?.files?.length) return;
  let rootHandle;
  try {
    rootHandle = await window.showDirectoryPicker({ mode: "readwrite" });
  } catch (err) {
    if (err.name !== "AbortError") setAlert("wasm-status", "err", `Folder picker failed: ${escapeHtml(err.message)}`);
    return;
  }
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  refreshAll();
  const opts = getOptions();
  const plan = collectSdOutputPlan({
    gameFiles: state.game.files,
    shaderOut: state.shaderOut,
    datazOut: state.datazOut,
    nroOut: state.nroOut,
    includeHd: opts.includeHd && Boolean(state.game.hasTexturesHd),
    excludedMods: getUncheckedInFolderModNames(),
    modOutputs: state.modOutputs,
  });
  setWasmProgress(true, `Writing ${plan.length} files to SD card...`, 2);
  try {
    const res = await writeBuildToSdDirectory(rootHandle, plan, {
      signal: ctrl.signal,
      onProgress: ({ done, total, label }) => {
        setWasmProgress(true, label, Math.round((done / Math.max(1, total)) * 100));
      },
    });
    setWasmProgress(false);
    setAlert(
      "wasm-status",
      "ok",
      `<strong>Saved complete Switch install!</strong> Wrote <strong>${res.fileCount}</strong> files to <code>switch/warband_dk.nro</code> &amp; <code>switch/warband/</code>. Safely eject your SD card and launch from Homebrew Menu.`
    );
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("wasm-status", "warn", "SD card write cancelled.");
    } else {
      setAlert("wasm-status", "err", `SD card write failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

$("download-all-btn")?.addEventListener("click", async () => {
  if (!state.shaderOut || !state.datazOut || !state.nroOut) return;
  try {
    const entries = [
      { name: "switch/warband_dk.nro", data: state.nroOut.nroBytes },
      { name: "switch/warband/dksh.pack", data: state.shaderOut.dkshPack },
      { name: "switch/warband/dkshaders/programs.bin", data: state.shaderOut.programsBin },
      { name: "switch/warband/dataz.pack", data: state.datazOut.datazPack },
    ];
    if (state.shaderOut.glslPack) {
      entries.push({ name: "switch/warband/glsl.pack", data: state.shaderOut.glslPack });
    }
    const skippedExtRaw = [];
    for (const mo of state.modOutputs || []) {
      if (mo.modPack) {
        entries.push({ name: `switch/warband/Modules/${mo.name}/mod.pack`, data: mo.modPack });
      }
      if (mo.mergedShaders?.programsBin) {
        entries.push({
          name: `switch/warband/Modules/${mo.name}/dkshaders/programs.bin`,
          data: mo.mergedShaders.programsBin,
        });
      }
      if (Array.isArray(mo.mergedShaders?.files)) {
        for (const mf of mo.mergedShaders.files) {
          entries.push({ name: `switch/warband/Modules/${mo.name}/dkshaders/${mf.name}`, data: mf.data });
        }
      }
      if (!mo.fromGameFolder && Array.isArray(mo.files)) {
        const modRawBytes = mo.files.reduce((s, f) => s + (f.size || 0), 0);
        if (modRawBytes <= 400 * 1024 * 1024) {
          for (const f of mo.files) {
            entries.push({
              name: `switch/warband/Modules/${mo.name}/${f.relPath}`,
              data: new Uint8Array(await f.file.arrayBuffer()),
            });
          }
        } else {
          skippedExtRaw.push(mo.name);
        }
      }
    }
    const zipBlob = buildZipBlob(entries);
    downloadBlob("warband-nx-switch-build.zip", zipBlob);
    setAlert(
      "wasm-status",
      "ok",
      `Downloaded <code>warband-nx-switch-build.zip</code> (${formatBytes(zipBlob.size)}). Extract to the root of your SD card.` +
        (skippedExtRaw.length
          ? ` Note: copy raw files for large external mod(s) (${skippedExtRaw.map(escapeHtml).join(", ")}) manually or via <strong>Save Everything to SD Card</strong>.`
          : "")
    );
  } catch (err) {
    setAlert(
      "wasm-status",
      "err",
      `ZIP download failed: ${escapeHtml(err.message)}. Use the individual <strong>Download</strong> buttons below instead.`
    );
  }
});

$("build-shaders-btn")?.addEventListener("click", async () => {
  if (!state.game?.files?.length) return;
  if (state.shaderOut && !window.confirm("Shaders are already built. Rebuild shaders?")) return;
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  state.shaderOut = null;
  refreshAll();
  setWasmProgress(true, "Preparing shader translator...", 2);
  try {
    const opts = getOptions();
    const res = await compileShadersInBrowser(state.game.files, {
      includeMesa: opts.includeMesa,
      waterSmooth: true,
      signal: ctrl.signal,
      onProgress: ({ done, total, label }) => {
        const pct = total ? Math.round((done / total) * 100) : 5;
        setWasmProgress(true, label, pct);
      },
    });
    state.shaderOut = res;
    setWasmProgress(false);
    setAlert(
      "wasm-status",
      res.failedCount === 0 ? "ok" : "warn",
      `<strong>Shaders compiled in browser!</strong> ${res.shaderCount} DKSH files (${res.programCount} programs, ${res.failedCount} failed) in <strong>${res.elapsedSec.toFixed(1)} s</strong>. ` +
        `<code>dksh.pack</code>: ${formatBytes(res.dkshPack.length)}, <code>programs.bin</code>: ${formatBytes(res.programsBin.length)}` +
        (res.glslPack ? `, <code>glsl.pack</code>: ${formatBytes(res.glslPack.length)}` : "") +
        "."
    );
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("wasm-status", "warn", "Shader compilation cancelled.");
    } else {
      setAlert("wasm-status", "err", `Shader compile failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

$("download-shaders-btn")?.addEventListener("click", () => {
  if (!state.shaderOut) return;
  try {
    const entries = [
      { name: "switch/warband/dksh.pack", data: state.shaderOut.dkshPack },
      { name: "switch/warband/dkshaders/programs.bin", data: state.shaderOut.programsBin },
    ];
    if (state.shaderOut.glslPack) {
      entries.push({ name: "switch/warband/glsl.pack", data: state.shaderOut.glslPack });
    }
    const zipBlob = buildZipBlob(entries);
    downloadBlob("warband-nx-shaders-sd.zip", zipBlob);
    setAlert("wasm-status", "ok", `Downloaded <code>warband-nx-shaders-sd.zip</code> (${formatBytes(zipBlob.size)}).`);
  } catch (err) {
    setAlert("wasm-status", "err", `Shader ZIP download failed: ${escapeHtml(err.message)}`);
  }
});

$("build-dataz-btn")?.addEventListener("click", async () => {
  if (!state.game?.files?.length) return;
  if (state.datazOut && !window.confirm("dataz.pack is already built. Rebuild it?")) return;
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  state.datazOut = null;
  refreshAll();
  setWasmProgress(true, "Loading Pyodide + zstandard WASM...", 2);
  try {
    const opts = getOptions();
    const res = await buildDatazInBrowser(state.game.files, {
      includeHd: opts.includeHd && Boolean(state.game.hasTexturesHd),
      signal: ctrl.signal,
      onProgress: ({ done, total, label }) => {
        const pct = total ? Math.round((done / total) * 100) : 5;
        setWasmProgress(true, label, pct);
      },
    });
    state.datazOut = res;
    setWasmProgress(false);
    setAlert(
      "wasm-status",
      "ok",
      `<strong>Built <code>dataz.pack</code> in browser!</strong> ${res.fileCount} files (${res.compressedCount} compressed, ` +
        `${formatBytes(res.rawBytes)} → ${formatBytes(res.outBytes)}) in <strong>${res.elapsedSec.toFixed(1)} s</strong>. ` +
        `Every compressed entry passed roundtrip verification.`
    );
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("wasm-status", "warn", "dataz.pack build cancelled.");
    } else {
      setAlert("wasm-status", "err", `dataz.pack build failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

$("download-dataz-btn")?.addEventListener("click", () => {
  if (!state.datazOut) return;
  downloadBlob("dataz.pack", new Blob([state.datazOut.datazPack], { type: "application/octet-stream" }));
  setAlert("wasm-status", "ok", `Downloaded <code>dataz.pack</code> (${formatBytes(state.datazOut.datazPack.length)}). Place at <code>sdmc:/switch/warband/dataz.pack</code>.`);
});

$("build-nro-btn")?.addEventListener("click", async () => {
  if (!state.game?.mainBinary?.file || !state.hash?.match) return;
  if (state.nroOut && !window.confirm("warband_dk.nro is already built. Rebuild it?")) return;
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  state.nroOut = null;
  refreshAll();
  setWasmProgress(true, "Loading GCC 15.2.0 WASM toolchain (54 MB)...", 2);
  try {
    const iconDdsFile =
      state.game?.files?.find((f) => /^textures\/main_menu_nord\.dds$/i.test(f.relPath))?.file || null;
    const res = await buildWarbandNroInBrowser(state.game.mainBinary.file, {
      opt: OPT,
      iconDdsFile,
      signal: ctrl.signal,
      onProgress: ({ stage, done, total, label }) => {
        let pct = 5;
        if (stage === "fetch") pct = 8;
        else if (stage === "unpack") pct = 14;
        else if (stage === "lift") pct = 22;
        else if (stage === "compile") pct = 35 + Math.round((done / Math.max(1, total)) * 58);
        else if (stage === "link") pct = 95;
        else if (stage === "nro") pct = 98;
        setWasmProgress(true, label, pct);
      },
    });
    state.nroOut = res;
    setWasmProgress(false);
    setAlert(
      "wasm-status",
      "ok",
      `<strong>Built <code>warband_dk.nro</code> in browser!</strong> ${res.fileCount} files compiled, linked, and packaged in <strong>${res.elapsedSec.toFixed(1)} s</strong>. ` +
        `Size: <strong>${formatBytes(res.nroBytes.length)}</strong> (<code>NRO0</code> + NACP${res.hasIcon ? " + icon" : ""}). Zero Docker, zero server.`
    );
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("wasm-status", "warn", "NRO build cancelled.");
    } else {
      setAlert("wasm-status", "err", `NRO build failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

$("download-nro-btn")?.addEventListener("click", () => {
  if (!state.nroOut) return;
  downloadBlob("warband_dk.nro", new Blob([state.nroOut.nroBytes], { type: "application/octet-stream" }));
  setAlert("wasm-status", "ok", `Downloaded <code>warband_dk.nro</code> (${formatBytes(state.nroOut.nroBytes.length)}). Place at <code>sdmc:/switch/warband_dk.nro</code>.`);
});

const dz = $("game-dropzone");
dz.addEventListener("dragover", (e) => {
  e.preventDefault();
  dz.classList.add("dragover");
});
dz.addEventListener("dragleave", () => dz.classList.remove("dragover"));
dz.addEventListener("drop", async (e) => {
  e.preventDefault();
  dz.classList.remove("dragover");
  const dropped = await readDroppedEntries(e.dataTransfer);
  if (!dropped.length) {
    setAlert("game-status", "warn", "No readable files were dropped. Use the Select Game Folder button instead.");
    return;
  }
  if (dropped.length === 1 && dropped[0].file.name === "mb_warband_linux") {
    state.game = null;
    await handleVerifyBinary(dropped[0].file);
    return;
  }
  state.game = analyzeGameFolder(dropped);
  state.hash = null;
  state.detectedModSelection = new Map();
  state.modOutputs = [];
  for (const m of state.game.modules) {
    if (m.name.toLowerCase() !== "native") {
      state.detectedModSelection.set(m.name, Boolean(m.hasModuleIni));
    }
  }
  if (state.game.rootName) {
    const cur = $("opt-warband-dir").value.trim();
    if (!cur || cur === state.autoWarbandDir) {
      $("opt-warband-dir").value = state.game.rootName;
      state.autoWarbandDir = state.game.rootName;
    }
  }
  $("opt-hd").checked = Boolean(state.game.hasTexturesHd);
  if (state.game.hasWindowsExe && !state.game.mainBinary) {
    setAlert(
      "game-status",
      "err",
      "<strong>Windows version detected (<code>mb_warband.exe</code>).</strong> Only the Steam <strong>Linux 1.174</strong> build works. See <code>docs/BUILDING.md</code> for SteamCMD instructions."
    );
    refreshAll();
    return;
  }
  if (state.game.mainBinary) {
    refreshAll();
    await handleVerifyBinary(state.game.mainBinary.file);
    if (state.game.missing.length > 0 && state.hash?.match) {
      setAlert(
        "game-status",
        "warn",
        `<code>mb_warband_linux</code> matches 1.174, but required entries are missing: <code>${escapeHtml(state.game.missing.join(", "))}</code>.`
      );
    }
  } else {
    setAlert(
      "game-status",
      "err",
      "<strong>Missing <code>mb_warband_linux</code>.</strong> Drop the full Mount &amp; Blade: Warband Linux folder."
    );
    refreshAll();
  }
});

["opt-mesa", "opt-hd", "opt-pgo", "opt-jobs", "opt-warband-dir", "opt-out-dir"].forEach((id) => {
  $(id).addEventListener("input", renderEstimatesAndCmd);
  $(id).addEventListener("change", renderEstimatesAndCmd);
});

function setModAlert(kind, html) {
  setAlert("mod-status", kind, html);
  if ($("detected-mods-status")) setAlert("detected-mods-status", kind, html);
}

$("mod-dir-input").addEventListener("change", (e) => {
  const files = [...(e.target.files || [])];
  e.target.value = "";
  if (!files.length) return;
  const items = files.map((f) => ({
    relPath: f.webkitRelativePath || f.name,
    size: f.size,
    file: f,
  }));

  const pushAnalyzedMod = (analysis) => {
    let name = analysis.suggestedName;
    const existing = state.mods.map((m) => m.name);
    let check = validateModName(name, existing);
    if (!check.ok) {
      name = `${name}_${state.mods.length + 1}`;
      check = validateModName(name, existing);
    }
    if (!check.ok) return { ok: false, error: check.error };
    state.mods.push({
      name: check.value,
      pack: analysis.known ? analysis.known.packDefault : true,
      hasShaders: analysis.hasShaders,
      wseHint: analysis.wseHint,
      bytes: analysis.bytes,
      fileCount: analysis.fileCount,
      files: analysis.files,
      known: analysis.known,
      sourcePath: "",
    });
    return { ok: true, name: check.value, analysis };
  };

  // Case A: single mod folder (module.ini at root)
  const analysis = analyzeModFolder(items);
  if (analysis.hasModuleIni) {
    const res = pushAnalyzedMod(analysis);
    if (!res.ok) {
      setModAlert("err", escapeHtml(res.error));
      return;
    }
    state.modOutputs = [];
    refreshAll();
    setModAlert(
      res.analysis.wseHint ? "warn" : "ok",
      res.analysis.wseHint
        ? `Added <strong>${escapeHtml(res.name)}</strong>, but WSE files were detected — WSE-dependent mods do not work on Switch.`
        : `Added mod <strong>${escapeHtml(res.name)}</strong> (${formatBytes(res.analysis.bytes)}).`
    );
    return;
  }

  // Case B: parent/container folder (e.g. steamapps/workshop/content/48700/ or Modules/)
  const groups = new Map();
  for (const item of analysis.files) {
    const parts = item.relPath.split("/").filter(Boolean);
    if (parts.length < 2) continue;
    const sub = parts[0];
    if (!groups.has(sub)) groups.set(sub, []);
    groups.get(sub).push({ ...item, relPath: `${sub}/${parts.slice(1).join("/")}` });
  }
  const added = [];
  const skipped = [];
  const warnedWse = [];
  for (const [subName, subItems] of [...groups.entries()].sort((a, b) => a[0].localeCompare(b[0]))) {
    if (subName.toLowerCase() === "native") {
      skipped.push(`${subName} (base game)`);
      continue;
    }
    const subAnalysis = analyzeModFolder(subItems);
    if (!subAnalysis.hasModuleIni) {
      skipped.push(`${subName} (no module.ini)`);
      continue;
    }
    const res = pushAnalyzedMod(subAnalysis);
    if (res.ok) {
      added.push(res.name);
      if (subAnalysis.wseHint) warnedWse.push(res.name);
    } else {
      skipped.push(`${subName} (${res.error})`);
    }
  }

  if (added.length > 0) {
    state.modOutputs = [];
    refreshAll();
    const skipNote = skipped.length
      ? ` Skipped: ${skipped.slice(0, 4).map(escapeHtml).join(", ")}${skipped.length > 4 ? ` +${skipped.length - 4} more` : ""}.`
      : "";
    const wseNote = warnedWse.length
      ? ` WSE detected in: ${warnedWse.map(escapeHtml).join(", ")}.`
      : "";
    setModAlert(
      warnedWse.length ? "warn" : "ok",
      `Added <strong>${added.length}</strong> mod(s) from <code>${escapeHtml(analysis.rootName || "folder")}</code>: ${added.map(escapeHtml).join(", ")}.${skipNote}${wseNote}`
    );
    return;
  }

  // Case C: neither a valid mod nor a container with valid mods
  setModAlert(
    "err",
    `<strong>Not a valid mod folder:</strong> <code>module.ini</code> was not found in <code>${escapeHtml(analysis.rootName || "selected folder")}</code> or its subfolders.`
  );
});

$("copy-cmd-btn").addEventListener("click", async () => {
  try {
    await navigator.clipboard.writeText(buildCliCommand(getOptions()));
    setAlert("export-status", "ok", "Command copied to clipboard.");
  } catch {
    setAlert("export-status", "warn", "Clipboard unavailable — select and copy the command above manually.");
  }
});

$("download-script-btn").addEventListener("click", () => {
  const script = generateBuildScript(getOptions(), state.mods);
  downloadBlob("warband-nx-build.sh", new Blob([script], { type: "text/x-shellscript;charset=utf-8" }));
  setAlert("export-status", "ok", "Downloaded <code>warband-nx-build.sh</code>. Run it inside your <code>warband-nx</code> clone.");
});

$("download-kit-btn").addEventListener("click", () => {
  const opts = getOptions();
  const entries = [
    { name: "warband-nx-build.sh", data: generateBuildScript(opts, state.mods) },
    { name: "README.txt", data: buildInstallReadme(state.game, state.hash, opts, state.mods) },
    {
      name: "warband-nx-manifest.json",
      data: JSON.stringify(buildManifestJson(state.game, state.hash, opts, state.mods), null, 2) + "\n",
    },
  ];
  if (opts.pgoMode === "gen") {
    entries.push({
      name: "switch/warband/bench_dk.cfg",
      data: "armies=60,100;warmup=10;seconds=40\n",
    });
  }
  try {
    const zipBlob = buildZipBlob(entries);
    downloadBlob("warband-nx-companion-kit.zip", zipBlob);
    setAlert("export-status", "ok", `Downloaded <code>warband-nx-companion-kit.zip</code> (${formatBytes(zipBlob.size)}).`);
  } catch (err) {
    setAlert("export-status", "err", `Companion kit download failed: ${escapeHtml(err.message)}`);
  }
});

$("download-mods-zip-btn").addEventListener("click", async () => {
  if (!state.mods.length) return;
  const totalBytes = state.mods.reduce((s, m) => s + m.bytes, 0);
  if (totalBytes > 1.2 * 1024 * 1024 * 1024) {
    setAlert(
      "export-status",
      "warn",
      `Selected mods total ${formatBytes(totalBytes)}. Browser in-memory ZIP export is best under 1.2 GB; for larger mods use the generated <code>mod.sh</code> script.`
    );
    return;
  }
  const ctrl = new AbortController();
  state.wasmAbortCtrl = ctrl;
  refreshAll();
  try {
    setAlert("export-status", "warn", "Building mods locally (mod.pack + custom shaders if present)...");
    const entries = [];
    for (const mod of state.mods) {
      for (const f of mod.files) {
        const buf = await f.file.arrayBuffer();
        entries.push({
          name: `switch/warband/Modules/${mod.name}/${f.relPath}`,
          data: new Uint8Array(buf),
        });
      }
      if (mod.pack !== false) {
        setWasmProgress(true, `Building mod.pack for ${mod.name}...`, 10);
        const mp = await buildModPackInBrowser(mod.name, mod.files, {
          signal: ctrl.signal,
          onProgress: ({ done, total, label }) =>
            setWasmProgress(true, label, total ? Math.round((done / total) * 100) : 10),
        });
        entries.push({
          name: `switch/warband/Modules/${mod.name}/mod.pack`,
          data: mp.modPack,
        });
      }
      const hasGlslShaders =
        mod.hasShaders &&
        mod.files.some(
          (f) =>
            f.relPath.startsWith("GLShadersOptimized/") &&
            f.relPath.toLowerCase().endsWith(".glsl")
        );
      if (hasGlslShaders) {
        setWasmProgress(true, `Compiling custom shaders for ${mod.name}...`, 10);
        const modSh = await compileShadersInBrowser(mod.files, {
          includeMesa: false,
          waterSmooth: true,
          signal: ctrl.signal,
          onProgress: ({ done, total, label }) =>
            setWasmProgress(true, `[${mod.name}] ${label}`, total ? Math.round((done / total) * 100) : 10),
        });
        if (state.shaderOut?.programsBin) {
          const merged = mergeModShadersOnlyNew(state.shaderOut.programsBin, modSh);
          entries.push({
            name: `switch/warband/Modules/${mod.name}/dkshaders/programs.bin`,
            data: merged.programsBin,
          });
          for (const mf of merged.files) {
            entries.push({
              name: `switch/warband/Modules/${mod.name}/dkshaders/${mf.name}`,
              data: mf.data,
            });
          }
        } else {
          entries.push({
            name: `switch/warband/Modules/${mod.name}/dkshaders/programs.bin`,
            data: modSh.programsBin,
          });
          entries.push({
            name: `switch/warband/Modules/${mod.name}/dksh.pack`,
            data: modSh.dkshPack,
          });
        }
      }
    }
    setWasmProgress(false);
    const zipBlob = buildZipBlob(entries);
    downloadBlob("warband-nx-mods-sd.zip", zipBlob);
    setAlert("export-status", "ok", `Exported <code>warband-nx-mods-sd.zip</code> (${formatBytes(zipBlob.size)}). Extract to your SD card root.`);
  } catch (err) {
    setWasmProgress(false);
    if (err.name === "AbortError") {
      setAlert("export-status", "warn", "Mods export cancelled.");
    } else {
      setAlert("export-status", "err", `ZIP export failed: ${escapeHtml(err.message)}`);
    }
  } finally {
    state.wasmAbortCtrl = null;
    refreshAll();
  }
});

const hasWebCrypto =
  typeof globalThis.crypto !== "undefined" &&
  typeof globalThis.crypto.subtle?.digest === "function";
if (!hasWebCrypto && $("secure-ctx-note")) {
  setAlert(
    "secure-ctx-note",
    "warn",
    "Plain HTTP origin detected (<code>crypto.subtle</code> unavailable): using built-in pure-JS SHA-256 fallback. Everything still runs 100% locally in your browser."
  );
}

window.addEventListener("beforeunload", (e) => {
  if (state.wasmAbortCtrl || (state.nroOut && state.datazOut && state.shaderOut)) {
    e.preventDefault();
    e.returnValue = "";
  }
});

refreshAll();
