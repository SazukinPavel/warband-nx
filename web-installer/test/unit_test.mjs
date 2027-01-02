import assert from "node:assert/strict";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { execFileSync } from "node:child_process";
import os from "node:os";

import {
  SHA_1174,
  REQUIRED_ENTRIES,
  isExcludedGamePath,
  stripRootFolder,
  analyzeGameFolder,
  analyzeModFolder,
  validateModName,
  estimateSdBytes,
  buildCliCommand,
  generateBuildScript,
  buildManifestJson,
  buildSdTreePreview,
  computeSha256Hex,
} from "../lib/core.js";
import { sha256HexSync, sha256HexChunked } from "../lib/sha256.js";
import { buildZip, buildLargeZipBlob, crc32 } from "../lib/zip.js";
import { collectSdOutputPlan, writeBuildToSdDirectory } from "../lib/sd_writer.js";
import { resolveToolchainBase } from "../lib/build_spec.js";

function nodeSha256(buf) {
  return crypto.createHash("sha256").update(buf).digest("hex");
}

// 1. Pure-JS SHA-256 edge cases vs Node OpenSSL SHA-256
for (const len of [0, 1, 3, 55, 56, 57, 63, 64, 65, 119, 120, 128, 1024, 65539]) {
  const data = crypto.randomBytes(len);
  const expected = nodeSha256(data);
  const got = sha256HexSync(data);
  assert.equal(got, expected, `sha256HexSync mismatch at len=${len}`);
}

// Chunked pure-JS SHA-256 + abort signal
{
  const big = crypto.randomBytes(150_000);
  const blob = new Blob([big]);
  let ticks = 0;
  const got = await sha256HexChunked(blob, {
    chunkSize: 32_768,
    onProgress: () => {
      ticks += 1;
    },
  });
  assert.equal(got, nodeSha256(big));
  assert.ok(ticks >= 5, `expected multiple progress ticks, got ${ticks}`);

  const ctrl = new AbortController();
  ctrl.abort();
  await assert.rejects(
    () => computeSha256Hex(blob, { signal: ctrl.signal, forceJs: true }),
    (err) => err.name === "AbortError"
  );
}

// Real 27 MB Warband binary cross-check (pure-JS fallback AND WebCrypto)
const realBinPath = process.env.WARBAND_DIR ? path.join(process.env.WARBAND_DIR, "mb_warband_linux") : "";
if (realBinPath && fs.existsSync(realBinPath)) {
  const buf = fs.readFileSync(realBinPath);
  const blob = new Blob([buf]);
  const jsHex = await computeSha256Hex(blob, { forceJs: true });
  assert.equal(jsHex, SHA_1174, "pure-JS SHA-256 failed on real mb_warband_linux");
  if (globalThis.crypto?.subtle?.digest) {
    const wcHex = await computeSha256Hex(blob);
    assert.equal(wcHex, SHA_1174, "WebCrypto SHA-256 failed on real mb_warband_linux");
  }
}

console.log("PASS: SHA-256 pure-JS + WebCrypto + real 27 MB binary");

// 2. Excludes match build.sh tar patterns
assert.equal(isExcludedGamePath("libSDL2-2.0.so.0"), true);
assert.equal(isExcludedGamePath("sub/libfoo.so"), true);
assert.equal(isExcludedGamePath("sub/libfoo.so.1"), true);
assert.equal(isExcludedGamePath("mb_warband.sh"), true);
assert.equal(isExcludedGamePath("waterdump/frame0.ppm"), true);
assert.equal(isExcludedGamePath("steam_appid.txt"), true);
assert.equal(isExcludedGamePath("Data/actions.txt"), false);
assert.equal(isExcludedGamePath("Textures/sound_test.dds"), false);
assert.equal(isExcludedGamePath("Modules/Native/something.solid"), false); // must NOT match ".solid"

console.log("PASS: isExcludedGamePath");

// 3. stripRootFolder + analyzeGameFolder
{
  const items = [
    ...REQUIRED_ENTRIES.map((e) => ({
      relPath:
        e === "mb_warband_linux"
          ? `MountBlade Warband/${e}`
          : `MountBlade Warband/${e}/file.txt`,
      size: 1000,
    })),
    { relPath: "MountBlade Warband/TexturesHD/a.dds", size: 5000 },
    { relPath: "MountBlade Warband/libSDL2-2.0.so.0", size: 9000 },
    { relPath: "MountBlade Warband/Modules/Native/module.ini", size: 200 },
  ];
  const a = analyzeGameFolder(items);
  assert.equal(a.rootName, "MountBlade Warband");
  assert.equal(a.missing.length, 0);
  assert.equal(a.hasTexturesHd, true);
  assert.equal(a.hdBytes, 5000);
  assert.equal(a.excludedBytes, 9000);
  assert.equal(a.modules.length, 1);
  assert.equal(a.modules[0].name, "Native");
  assert.equal(a.modules[0].hasModuleIni, true);

  const win = analyzeGameFolder([
    { relPath: "WB/mb_warband.exe", size: 1234 },
    { relPath: "WB/Data/a.txt", size: 10 },
  ]);
  assert.equal(win.hasWindowsExe, true);
  assert.equal(win.mainBinary, null);
  assert.ok(win.missing.includes("mb_warband_linux"));

  const estNoHd = estimateSdBytes(a, { includeMesa: false, includeHd: false }, []);
  const estHdMesa = estimateSdBytes(a, { includeMesa: true, includeHd: true }, []);
  assert.ok(estHdMesa > estNoHd);
}

console.log("PASS: analyzeGameFolder + estimateSdBytes");

// 4. Mod validation matches mod.sh
assert.equal(validateModName("Pendor").ok, true);
assert.equal(validateModName("1429_v2.1-rc1").ok, true);
assert.equal(validateModName("").ok, false);
assert.equal(validateModName("My Mod").ok, false);
assert.equal(validateModName("Native").ok, false);
assert.equal(validateModName("native").ok, false);
assert.equal(validateModName("-bad").ok, false);
assert.equal(validateModName("a".repeat(64)).ok, false);
assert.equal(validateModName("Pendor", ["pendor"]).ok, false);

{
  const mod = analyzeModFolder([
    { relPath: "875202420/module.ini", size: 100 },
    { relPath: "875202420/GLShadersOptimized/s.glsl", size: 50 },
    { relPath: "875202420/WSE_Loader.exe", size: 10 },
  ]);
  assert.equal(mod.hasModuleIni, true);
  assert.equal(mod.hasShaders, true);
  assert.equal(mod.wseHint, true);
  assert.equal(mod.known?.name, "Pendor");
  assert.equal(mod.suggestedName, "Pendor");
}

console.log("PASS: validateModName + analyzeModFolder");

// 5. CLI command & generated bash script escaping + bash -n + negative dry-runs
{
  const trickyDir = `/tmp/Warband "$1" \`test\``;
  const cmd = buildCliCommand({
    warbandDir: trickyDir,
    includeMesa: false,
    includeHd: false,
    pgoMode: "gen",
    jobs: 4,
    outDir: "./out custom",
  });
  assert.ok(cmd.includes("--no-mesa"));
  assert.ok(cmd.includes("--no-hd"));
  assert.ok(cmd.includes("--pgo-gen"));
  assert.ok(cmd.includes("--jobs 4"));

  const script = generateBuildScript(
    {
      warbandDir: trickyDir,
      includeMesa: false,
      includeHd: true,
      pgoMode: "gen",
      jobs: 4,
      outDir: "./out custom",
    },
    [{ name: "Pendor", pack: false, sourcePath: "/tmp/my 'mod' dir" }]
  );
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-sh-test-"));
  try {
    const shPath = path.join(tmpDir, "warband-nx-build.sh");
    fs.writeFileSync(shPath, script, { mode: 0o755 });
    // Syntax check
    execFileSync("bash", ["-n", shPath]);
    // Missing binary check
    let failed = false;
    try {
      execFileSync("bash", [shPath, tmpDir], { stdio: "pipe" });
    } catch (e) {
      failed = true;
      assert.match(e.stderr.toString(), /Missing .*mb_warband_linux/);
    }
    assert.equal(failed, true);

    // Wrong SHA-256 check
    fs.writeFileSync(path.join(tmpDir, "mb_warband_linux"), "not warband");
    failed = false;
    try {
      execFileSync("bash", [shPath, tmpDir], { stdio: "pipe" });
    } catch (e) {
      failed = true;
      assert.match(e.stderr.toString(), /SHA-256 mismatch/);
    }
    assert.equal(failed, true);

    // SD tree preview + manifest sanity
    const tree = buildSdTreePreview(
      { includeMesa: true, includeHd: false, pgoMode: "gen" },
      [{ name: "TLD", pack: false, hasShaders: true }]
    );
    assert.ok(tree.includes("warband.nro"));
    assert.ok(tree.includes("bench_dk.cfg"));
    assert.ok(tree.includes("TLD/ (raw files, --no-pack) + dkshaders/"));

    const manifest = buildManifestJson(null, { hex: SHA_1174, match: true }, { includeMesa: false, includeHd: true, pgoMode: "use" }, []);
    assert.equal(manifest.containsGameCode, false);
    assert.equal(manifest.game.shaMatch, true);
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

console.log("PASS: CLI escaping, bash -n, negative dry-runs, SD tree, manifest");

// 6. ZIP builder + Python zipfile integrity verification
{
  const utf8Data = new TextEncoder().encode("Привет, WarbandNX!\n");
  assert.equal(crc32(new TextEncoder().encode("123456789")), 0xcbf43926);
  const zipBytes = buildZip([
    { name: "hello.txt", data: "world" },
    { name: "switch/warband/Modules/TestMod/тест.txt", data: utf8Data },
    { name: "empty.bin", data: new Uint8Array(0) },
  ]);
  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "wb-zip-test-"));
  try {
    const zp = path.join(tmpDir, "test.zip");
    fs.writeFileSync(zp, zipBytes);
    execFileSync("python3", [
      "-c",
      `import zipfile, sys
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.testzip() is None, "CRC error"
    assert z.read("hello.txt") == b"world"
    assert z.read("switch/warband/Modules/TestMod/тест.txt").decode("utf-8") == "Привет, WarbandNX!\\n"
    assert z.read("empty.bin") == b""
`,
      zp,
    ]);
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

{
  const blob = await buildLargeZipBlob([
    { name: "switch/a.bin", data: new Uint8Array([1, 2, 3]) },
    { name: "switch/warband/тест.txt", data: new Blob(["from a file"]) },
  ]);
  const zp = path.join(os.tmpdir(), `wb-large-zip-${process.pid}.zip`);
  fs.writeFileSync(zp, new Uint8Array(await blob.arrayBuffer()));
  execFileSync("python3", ["-c", `import zipfile, sys
with zipfile.ZipFile(sys.argv[1]) as z:
    assert z.testzip() is None and z.namelist() == ["switch/a.bin", "switch/warband/тест.txt"]
    assert z.read("switch/warband/тест.txt") == b"from a file"`, zp]);
  fs.rmSync(zp);
}

console.log("PASS: buildZip CRC-32 & Python zipfile roundtrip");

// 7. SD writer output plan & mock FileSystemDirectoryHandle streaming
{
  const plan = collectSdOutputPlan({
    gameFiles: [
      { relPath: "Data/font_data.xml", file: new Uint8Array([1, 2]) },
      { relPath: "TexturesHD/sky.dds", file: new Uint8Array([3]) },
      { relPath: "libSDL2.so.0", file: new Uint8Array([4]) },
      { relPath: "mb_warband.sh", file: new Uint8Array([5]) },
      { relPath: "rgl_log.txt", file: new Uint8Array([6]) },
      { relPath: "Modules/Native/module.ini", file: new Uint8Array([7]) },
    ],
    shaderOut: { dkshPack: new Uint8Array([10]), programsBin: new Uint8Array([11]) },
    datazOut: { datazPack: new Uint8Array([12]) },
    nroOut: { nroBytes: new Uint8Array([13]) },
    includeHd: false,
  });
  const dests = plan.map((p) => p.dest);
  assert.ok(dests.includes("switch/warband_dk.nro"));
  assert.ok(dests.includes("switch/warband/dksh.pack"));
  assert.ok(dests.includes("switch/warband/dkshaders/programs.bin"));
  assert.ok(dests.includes("switch/warband/dataz.pack"));
  assert.ok(dests.includes("switch/warband/Data/font_data.xml"));
  assert.ok(dests.includes("switch/warband/Modules/Native/module.ini"));
  assert.ok(!dests.includes("switch/warband/TexturesHD/sky.dds"));
  assert.ok(!dests.includes("switch/warband/libSDL2.so.0"));
  assert.ok(!dests.includes("switch/warband/mb_warband.sh"));
  assert.ok(!dests.includes("switch/warband/rgl_log.txt"));

  const written = new Map();
  const mkDir = (prefix) => ({
    async getDirectoryHandle(name) { return mkDir(prefix ? `${prefix}/${name}` : name); },
    async getFileHandle(name) {
      const full = prefix ? `${prefix}/${name}` : name;
      return {
        async createWritable() {
          const chunks = [];
          return {
            async write(d) { chunks.push(d); },
            async close() { written.set(full, chunks); },
          };
        },
      };
    },
  });
  const res = await writeBuildToSdDirectory(mkDir(""), plan);
  assert.equal(res.fileCount, plan.length);
  assert.equal(written.size, plan.length);
  assert.ok(written.has("switch/warband_dk.nro"));
  assert.ok(written.has("switch/warband/Modules/Native/module.ini"));

  const ac = new AbortController();
  ac.abort();
  await assert.rejects(() => writeBuildToSdDirectory(mkDir(""), plan, { signal: ac.signal }), { name: "AbortError" });
  assert.equal(resolveToolchainBase("https://example.com/tc"), "https://example.com/tc/");
  assert.ok(resolveToolchainBase().endsWith("/toolchain/"));
}
console.log("PASS: sd_writer plan, exclusions, HD toggle, mock write, abort & resolveToolchainBase\n\nALL UNIT TESTS PASSED.");
