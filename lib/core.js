// Pure logic for the WarbandNX web installer companion.
// Zero network calls, zero game code, zero external dependencies.

import { sha256HexChunked } from "./sha256.js";

export const SHA_1174 =
  "ed567634aa6d1ed293e74917d9a23beac7d13e810cb7902e13d8f4fb9ae1849c";

export const REQUIRED_ENTRIES = [
  "mb_warband_linux",
  "Data",
  "Modules",
  "Textures",
  "CommonRes",
  "Sounds",
  "GLShadersOptimized",
  "languages",
];

// Files excluded when build.sh copies WARBAND_DIR -> out/sd/switch/warband/
export const EXCLUDED_BASENAMES = new Set([
  "installscript.vdf",
  "steam_appid.txt",
  "rgl_log.txt",
  "mbw_config_linux",
  "controls.txt",
  "waterdump",
]);

export function isExcludedGamePath(relPath) {
  const parts = relPath.split("/").filter(Boolean);
  if (parts.length === 0) return false;
  // Matches build.sh tar excludes:
  //   --exclude='*.so*' --exclude='*.sh' --exclude=installscript.vdf
  //   --exclude=steam_appid.txt --exclude=rgl_log.txt
  //   --exclude=mbw_config_linux --exclude=controls.txt --exclude=waterdump
  for (const seg of parts) {
    if (EXCLUDED_BASENAMES.has(seg)) return true;
    if (/\.so(\.|$)/.test(seg) || seg.endsWith(".sh")) return true;
  }
  return false;
}

// Known mods from docs/MODS.md (tested on console)
export const KNOWN_MODS = [
  {
    id: "875202420",
    name: "Pendor",
    title: "Prophesy of Pendor 3.9.5",
    packDefault: true,
    estBytes: Math.round(2.2 * 1024 * 1024 * 1024),
  },
  {
    id: "3456828841",
    name: "1429",
    title: "1429: La Guerre de Cent Ans",
    packDefault: true,
    estBytes: Math.round(2.2 * 1024 * 1024 * 1024),
  },
  {
    id: "2042621577",
    name: "DeusVult",
    title: "Crusader: Deus Vult",
    packDefault: true,
    estBytes: Math.round(1.9 * 1024 * 1024 * 1024),
  },
  {
    id: "1397121559",
    name: "ACOK",
    title: "A Clash of Kings",
    packDefault: false,
    estBytes: Math.round(3.0 * 1024 * 1024 * 1024),
  },
  {
    id: "299974223",
    name: "TLD",
    title: "The Last Days",
    packDefault: false,
    estBytes: Math.round(2.0 * 1024 * 1024 * 1024),
  },
  {
    id: "742671195",
    name: "StarWars",
    title: "Star Wars Conquest",
    packDefault: false,
    estBytes: Math.round(0.5 * 1024 * 1024 * 1024),
  },
];

export const ESTIMATED_OVERHEAD = {
  warbandDkNro: 26 * 1024 * 1024,
  warbandMesaNro: 27 * 1024 * 1024,
  dkshPack: 2 * 1024 * 1024,
  glslPack: 2 * 1024 * 1024,
  // dataz.pack is zstd-compressed copy of Textures/CommonRes/Sounds (+ TexturesHD if enabled)
  datazBase: 260 * 1024 * 1024,
  datazHdExtra: 220 * 1024 * 1024,
};

export function formatBytes(bytes) {
  if (!Number.isFinite(bytes) || bytes < 0) return "0 B";
  const units = ["B", "KB", "MB", "GB", "TB"];
  let val = bytes;
  let i = 0;
  while (val >= 1024 && i < units.length - 1) {
    val /= 1024;
    i += 1;
  }
  return `${val.toFixed(i === 0 ? 0 : val >= 100 ? 0 : 1)} ${units[i]}`;
}

/**
 * Normalizes a list of { relPath, size } by stripping a common top-level directory
 * (webkitdirectory includes the picked folder's name as the first segment).
 */
export function stripRootFolder(items) {
  if (!items.length) return { rootName: "", files: [] };
  const firstSegments = new Set(
    items
      .map((f) => f.relPath.replace(/^\/+/, "").split("/")[0])
      .filter(Boolean)
  );
  const allHaveSlash = items.every((f) =>
    f.relPath.replace(/^\/+/, "").includes("/")
  );
  if (firstSegments.size === 1 && allHaveSlash) {
    const [rootName] = [...firstSegments];
    const prefix = `${rootName}/`;
    return {
      rootName,
      files: items.map((f) => {
        const clean = f.relPath.replace(/^\/+/, "");
        return {
          ...f,
          relPath: clean.startsWith(prefix) ? clean.slice(prefix.length) : clean,
        };
      }),
    };
  }
  return {
    rootName: "",
    files: items.map((f) => ({
      ...f,
      relPath: f.relPath.replace(/^\/+/, ""),
    })),
  };
}

/**
 * Inspects a normalized list of files from a Warband Linux folder.
 */
export function analyzeGameFolder(rawItems) {
  const { rootName, files } = stripRootFolder(rawItems);
  const topEntries = new Set();
  let totalBytes = 0;
  let copiedBaseBytes = 0;
  let hdBytes = 0;
  let excludedBytes = 0;
  let mainBinary = null;
  const modulesMap = new Map();

  for (const f of files) {
    const parts = f.relPath.split("/").filter(Boolean);
    if (!parts.length) continue;
    const top = parts[0];
    topEntries.add(top);
    const size = Number(f.size) || 0;
    totalBytes += size;

    if (f.relPath === "mb_warband_linux") {
      mainBinary = f;
    }

    if (isExcludedGamePath(f.relPath)) {
      excludedBytes += size;
      continue;
    }

    if (top === "TexturesHD") {
      hdBytes += size;
    } else {
      copiedBaseBytes += size;
    }

    if (top === "Modules" && parts.length >= 3) {
      const modName = parts[1];
      if (!modulesMap.has(modName)) {
        modulesMap.set(modName, {
          name: modName,
          hasModuleIni: false,
          hasShaders: false,
          fileCount: 0,
          bytes: 0,
        });
      }
      const mod = modulesMap.get(modName);
      mod.fileCount += 1;
      mod.bytes += size;
      if (parts.length === 3 && parts[2].toLowerCase() === "module.ini") {
        mod.hasModuleIni = true;
      }
      if (parts[2] === "GLShadersOptimized") {
        mod.hasShaders = true;
      }
    }
  }

  const missing = REQUIRED_ENTRIES.filter((entry) => !topEntries.has(entry));
  const hasTexturesHd = topEntries.has("TexturesHD") && hdBytes > 0;
  const hasWindowsExe = topEntries.has("mb_warband.exe");

  return {
    rootName,
    fileCount: files.length,
    files,
    mainBinary,
    missing,
    hasTexturesHd,
    hasWindowsExe,
    totalBytes,
    copiedBaseBytes,
    hdBytes,
    excludedBytes,
    modules: [...modulesMap.values()].sort((a, b) =>
      a.name.localeCompare(b.name)
    ),
  };
}

/**
 * Validates mod name using the exact rules from mod.sh.
 */
export function validateModName(name, existingNames = []) {
  const trimmed = String(name ?? "").trim();
  if (!trimmed) {
    return { ok: false, error: "Mod name is required." };
  }
  if (trimmed.length >= 64) {
    return { ok: false, error: "Mod name must be shorter than 64 characters." };
  }
  if (!/^[A-Za-z0-9][A-Za-z0-9._-]*$/.test(trimmed)) {
    return {
      ok: false,
      error:
        "Use only Latin letters, digits, '.', '_' or '-', with no spaces (e.g. Pendor).",
    };
  }
  if (trimmed.toLowerCase() === "native") {
    return {
      ok: false,
      error: '"Native" is reserved for the base game. Choose another name.',
    };
  }
  const lower = trimmed.toLowerCase();
  if (existingNames.some((n) => n.toLowerCase() === lower)) {
    return {
      ok: false,
      error: `A mod named "${trimmed}" is already in the list.`,
    };
  }
  return { ok: true, value: trimmed };
}

/**
 * Inspects a normalized list of files from a mod folder.
 */
export function analyzeModFolder(rawItems) {
  const { rootName, files } = stripRootFolder(rawItems);
  let hasModuleIni = false;
  let hasShaders = false;
  let wseHint = false;
  let bytes = 0;

  for (const f of files) {
    const parts = f.relPath.split("/").filter(Boolean);
    if (!parts.length) continue;
    bytes += Number(f.size) || 0;
    if (parts.length === 1 && parts[0].toLowerCase() === "module.ini") {
      hasModuleIni = true;
    }
    if (parts[0] === "GLShadersOptimized") {
      hasShaders = true;
    }
    const lower = f.relPath.toLowerCase();
    if (lower.includes("wse_loader") || lower.includes("wse2")) {
      wseHint = true;
    }
  }

  const known = KNOWN_MODS.find((m) => m.id === rootName) || null;
  const suggestedName = known
    ? known.name
    : rootName.replace(/[^A-Za-z0-9._-]+/g, "_").replace(/^[^A-Za-z0-9]+/, "") ||
      "MyMod";

  return {
    rootName,
    fileCount: files.length,
    files,
    bytes,
    hasModuleIni,
    hasShaders,
    wseHint,
    known,
    suggestedName,
  };
}

export function estimateSdBytes(gameAnalysis, options, mods = []) {
  if (!gameAnalysis) return 0;
  let total = gameAnalysis.copiedBaseBytes;
  total += ESTIMATED_OVERHEAD.warbandDkNro;
  total += ESTIMATED_OVERHEAD.dkshPack;
  total += ESTIMATED_OVERHEAD.datazBase;
  if (options.includeMesa) {
    total += ESTIMATED_OVERHEAD.warbandMesaNro;
    total += ESTIMATED_OVERHEAD.glslPack;
  }
  if (options.includeHd && gameAnalysis.hasTexturesHd) {
    total += gameAnalysis.hdBytes;
    total += ESTIMATED_OVERHEAD.datazHdExtra;
  }
  for (const mod of mods) {
    total += mod.bytes || 0;
    if (mod.pack !== false) {
      // Approximate mod.pack overhead (~50-70% of raw assets)
      total += Math.round((mod.bytes || 0) * 0.55);
    }
  }
  return total;
}

function dqEscape(str) {
  return String(str).replace(/([\\"$`])/g, "\\$1");
}

export function buildCliCommand(options) {
  const args = ["./build.sh", `"${dqEscape(options.warbandDir || "/path/to/WARBAND_DIR")}"`];
  if (!options.includeMesa) args.push("--no-mesa");
  if (!options.includeHd) args.push("--no-hd");
  if (options.pgoMode === "none") args.push("--no-pgo");
  if (options.pgoMode === "gen") args.push("--pgo-gen");
  if (options.jobs && Number(options.jobs) > 0) {
    args.push("--jobs", String(options.jobs));
  }
  if (options.outDir && options.outDir !== "./out") {
    args.push("--out", `"${dqEscape(options.outDir)}"`);
  }
  return args.join(" ");
}

function shQuote(str) {
  return `'${String(str).replace(/'/g, `'\\''`)}'`;
}

export function generateBuildScript(options, mods = []) {
  const buildArgs = [];
  if (!options.includeMesa) buildArgs.push("--no-mesa");
  if (!options.includeHd) buildArgs.push("--no-hd");
  if (options.pgoMode === "none") buildArgs.push("--no-pgo");
  if (options.pgoMode === "gen") buildArgs.push("--pgo-gen");
  if (options.jobs && Number(options.jobs) > 0) {
    buildArgs.push("--jobs", String(options.jobs));
  }
  const outDir = options.outDir || "./out";
  if (outDir !== "./out") {
    buildArgs.push("--out", shQuote(outDir));
  }

  const modLines = mods.map((m) => {
    const flags = [];
    if (m.pack === false) flags.push("--no-pack");
    if (outDir !== "./out") flags.push(`--out ${shQuote(outDir)}`);
    const pathArg = m.sourcePath ? shQuote(m.sourcePath) : shQuote(`/path/to/${m.name}`);
    return `./mod.sh ${pathArg} ${shQuote(m.name)}${flags.length ? " " + flags.join(" ") : ""}`;
  });

  const defaultDir = options.warbandDir ? dqEscape(options.warbandDir) : "";
  const lines = [
    "#!/usr/bin/env bash",
    "# Generated locally by WarbandNX Web Installer Companion.",
    "# Contains NO game code and NO prebuilt binaries.",
    "# Place and run inside your clone of https://github.com/SazukinPavel/warband-nx",
    "set -euo pipefail",
    "",
    `EXPECTED_SHA=${SHA_1174}`,
    `WARBAND_DIR="\${1:-${defaultDir}}"`,
    `if [ -z "$WARBAND_DIR" ]; then`,
    `  echo "Usage: $0 /path/to/WARBAND_DIR" >&2`,
    `  exit 2`,
    `fi`,
    `if [ ! -f "$WARBAND_DIR/mb_warband_linux" ]; then`,
    `  echo "Missing $WARBAND_DIR/mb_warband_linux" >&2`,
    `  exit 1`,
    `fi`,
    `ACTUAL_SHA=$(sha256sum "$WARBAND_DIR/mb_warband_linux" | awk '{print $1}')`,
    `if [ "$ACTUAL_SHA" != "$EXPECTED_SHA" ]; then`,
    `  echo "SHA-256 mismatch: got $ACTUAL_SHA, expected $EXPECTED_SHA (Steam Linux 1.174)" >&2`,
    `  exit 1`,
    `fi`,
    `command -v docker >/dev/null || { echo "Docker is required. See docs/BUILDING.md." >&2; exit 1; }`,
    "",
    `./build.sh "$WARBAND_DIR"${buildArgs.length ? " " + buildArgs.join(" ") : ""}`,
  ];

  if (modLines.length > 0) {
    lines.push("", "# Optional mods (edit paths if needed):");
    for (const ml of modLines) lines.push(ml);
  }

  if (options.pgoMode === "gen") {
    lines.push(
      "",
      "# PGO recording config",
      `mkdir -p ${shQuote(`${outDir}/sd/switch/warband`)}`,
      `printf 'armies=60,100;warmup=10;seconds=40\\n' > ${shQuote(`${outDir}/sd/switch/warband/bench_dk.cfg`)}`
    );
  }

  lines.push(
    "",
    `echo "Done. Copy the contents of ${outDir}/sd/ to the root of your Switch SD card."`
  );
  return `${lines.join("\n")}\n`;
}

export function buildInstallReadme(gameAnalysis, hashResult, options, mods = []) {
  const est = formatBytes(estimateSdBytes(gameAnalysis, options, mods));
  const lines = [
    "WarbandNX Companion Package",
    "===========================",
    "",
    "This archive was generated 100% locally in your browser.",
    "It contains NO game code, NO prebuilt .nro, and NO Warband assets.",
    "",
    "Verified game folder:",
    `- mb_warband_linux SHA-256: ${hashResult?.hex || "(not verified)"}`,
    `- Status: ${hashResult?.match ? "MATCH (Steam Linux 1.174)" : "UNVERIFIED / MISMATCH"}`,
    `- TexturesHD present: ${gameAnalysis?.hasTexturesHd ? "yes" : "no"}`,
    `- Estimated SD card usage: ~${est}`,
    "",
    "Selected build options:",
    `- deko3d (warband_dk.nro): yes`,
    `- Mesa fallback (warband.nro): ${options.includeMesa ? "yes" : "no (--no-mesa)"}`,
    `- HD textures: ${options.includeHd ? "included" : "excluded (--no-hd)"}`,
    `- PGO mode: ${options.pgoMode}`,
    `- Jobs: ${options.jobs || "auto"}`,
    `- Output dir: ${options.outDir || "./out"}`,
    "",
    "How to build:",
    "1. Clone https://github.com/SazukinPavel/warband-nx",
    "2. Copy warband-nx-build.sh into the repo folder and run:",
    `   bash warband-nx-build.sh "/path/to/MountBlade Warband"`,
    `3. Copy the contents of ${options.outDir || "./out"}/sd/ to your Switch SD card root:`,
    "   sdmc:/switch/warband_dk.nro",
    "   sdmc:/switch/warband/",
  ];

  if (mods.length) {
    lines.push("", "Configured mods:");
    for (const m of mods) {
      lines.push(
        `- ${m.name} (${m.pack === false ? "--no-pack" : "with mod.pack"})${
          m.hasShaders ? " [has GLShadersOptimized]" : ""
        }`
      );
    }
  }
  return `${lines.join("\n")}\n`;
}

export function buildManifestJson(gameAnalysis, hashResult, options, mods = []) {
  return {
    schema: "warband-nx-installer-manifest/v1",
    generatedAt: new Date().toISOString(),
    game: {
      expectedSha256: SHA_1174,
      actualSha256: hashResult?.hex || null,
      shaMatch: Boolean(hashResult?.match),
      missingEntries: gameAnalysis?.missing || [],
      hasTexturesHd: Boolean(gameAnalysis?.hasTexturesHd),
      fileCount: gameAnalysis?.fileCount || 0,
      copiedBaseBytes: gameAnalysis?.copiedBaseBytes || 0,
      hdBytes: gameAnalysis?.hdBytes || 0,
    },
    options: {
      includeMesa: Boolean(options.includeMesa),
      includeHd: Boolean(options.includeHd),
      pgoMode: options.pgoMode,
      jobs: options.jobs || null,
      outDir: options.outDir || "./out",
    },
    mods: mods.map((m) => ({
      name: m.name,
      pack: m.pack !== false,
      hasShaders: Boolean(m.hasShaders),
      bytes: m.bytes || 0,
      fileCount: m.fileCount || 0,
    })),
    estimatedSdBytes: estimateSdBytes(gameAnalysis, options, mods),
    containsGameCode: false,
  };
}

/**
 * Computes SHA-256 hex digest locally.
 * Uses Web Crypto in secure contexts (https / localhost), and automatically falls back
 * to chunked pure-JS SHA-256 on plain HTTP LAN URLs (where crypto.subtle is unavailable).
 */
export async function computeSha256Hex(fileOrBlob, { signal, onProgress, forceJs = false } = {}) {
  if (signal?.aborted) {
    throw new DOMException("Verification cancelled", "AbortError");
  }
  const canUseWebCrypto =
    !forceJs &&
    typeof globalThis.crypto !== "undefined" &&
    typeof globalThis.crypto.subtle?.digest === "function";

  if (!canUseWebCrypto) {
    return sha256HexChunked(fileOrBlob, { signal, onProgress });
  }

  if (onProgress) onProgress({ loaded: 0, total: fileOrBlob.size || 0 });
  const buf = await fileOrBlob.arrayBuffer();
  if (signal?.aborted) {
    throw new DOMException("Verification cancelled", "AbortError");
  }
  if (onProgress) onProgress({ loaded: buf.byteLength, total: buf.byteLength });
  const digest = await globalThis.crypto.subtle.digest("SHA-256", buf);
  if (signal?.aborted) {
    throw new DOMException("Verification cancelled", "AbortError");
  }
  const bytes = new Uint8Array(digest);
  let hex = "";
  for (let i = 0; i < bytes.length; i += 1) {
    hex += bytes[i].toString(16).padStart(2, "0");
  }
  return hex;
}

export function buildSdTreePreview(options, mods = []) {
  const lines = [
    "sdmc:/switch/",
    "  warband_dk.nro              (deko3d, primary)",
  ];
  if (options.includeMesa) {
    lines.push("  warband.nro                 (Mesa/OpenGL fallback)");
  }
  lines.push(
    "  warband/",
    "    mb_warband_linux, Data/, languages/, music/, CommonRes/, Textures/, Sounds/",
    "    dataz.pack                (zstd packed textures/models/sounds)",
    "    dksh.pack                 (deko3d shaders)",
    "    dkshaders/programs.bin"
  );
  if (options.includeMesa) {
    lines.push("    glsl.pack                 (Mesa shaders)");
  }
  if (options.includeHd) {
    lines.push("    TexturesHD/               (HD textures)");
  }
  if (options.pgoMode === "gen") {
    lines.push("    bench_dk.cfg              (PGO recording config)");
  }
  lines.push("    Modules/", "      Native/");
  for (const m of mods) {
    lines.push(
      `      ${m.name}/${m.pack !== false ? " (with mod.pack)" : " (raw files, --no-pack)"}${
        m.hasShaders ? " + dkshaders/" : ""
      }`
    );
  }
  return lines.join("\n");
}
