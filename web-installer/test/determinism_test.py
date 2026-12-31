#!/usr/bin/env python3
"""Verify 0-byte SHA-256 parity between Node.js/Docker devkitA64 build and Chromium GCC 15.2.0 WASM build.

Compares:
  1. Compiled objects (.cc, .c with TLS, .S thunk asm, lifted gen/*.c with PGO=use) from
     real Chromium nro_worker.js vs build_warband_nro_wasm.mjs (which itself matches devkitA64 0 B diff).
  2. Full 153-object GNU ld.wasm link (warband_dk.elf) in Chromium vs Node.js.
  3. Final nacptool.wasm + elf2nro.wasm output (warband_dk.nro) in Chromium vs Node.js.

Usage:
  python3 web-installer/test/determinism_test.py [genDir] [nodeOutDir] [opt]
"""
import hashlib
import os
import sys
import threading
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]
WI = ROOT / "web-installer"

GEN = Path(sys.argv[1] if len(sys.argv) > 1 else "/tmp/gate1_native_gen/gen")
OUT = Path(sys.argv[2] if len(sys.argv) > 2 else "/tmp/wi-nro-gcc-wasm")
OPT = sys.argv[3] if len(sys.argv) > 3 else "-O3"


def sha256_file(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()


def main():
    assert (OUT / "warband_dk.elf").exists(), f"Missing {OUT}/warband_dk.elf"
    assert (OUT / "warband_dk.nro").exists(), f"Missing {OUT}/warband_dk.nro"

    expected_elf_sha = sha256_file(OUT / "warband_dk.elf")
    expected_nro_sha = sha256_file(OUT / "warband_dk.nro")

    gen_c = sorted(f for f in os.listdir(GEN) if f.endswith(".c"))
    gen_cc = sorted(f for f in os.listdir(GEN) if f.endswith(".cc"))
    gen_list = gen_c + gen_cc
    gen_hdrs = sorted(f for f in os.listdir(GEN) if f.endswith((".h", ".inc")))
    first_gen_c = gen_c[0]
    first_gen_o = first_gen_c[:-2] + ".o"

    samples = [
        ("rt/wn_eh.cc", OUT / "rt/wn_eh.o", True, False, False, []),
        ("rt/wn_par_render.c", OUT / "rt/wn_par_render.o", False, False, False, []),
        ("rt/nx/wn_thunk_aarch64.S", OUT / "rt/wn_thunk_aarch64.o", False, True, False, []),
        (f"gen/{first_gen_c}", OUT / "gen" / first_gen_o, False, False, True, []),
    ]
    expected_obj_sha = {s[0]: sha256_file(s[1]) for s in samples}

    class Handler(SimpleHTTPRequestHandler):
        def __init__(self, *a, **k):
            super().__init__(*a, directory=str(WI), **k)

        def do_GET(self):
            for prefix, base in (("/__obj/", OUT), ("/__gen/", GEN)):
                if self.path.startswith(prefix):
                    p = base / self.path[len(prefix):]
                    if p.is_file():
                        b = p.read_bytes()
                        self.send_response(200)
                        self.send_header("Content-Type", "application/octet-stream")
                        self.send_header("Content-Length", str(len(b)))
                        self.end_headers()
                        self.wfile.write(b)
                        return
            return super().do_GET()

        def log_message(self, *a):
            pass

    srv = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    threading.Thread(target=srv.serve_forever, daemon=True).start()

    sample_meta = [
        {
            "id": s[0],
            "vfsSrc": "/" + s[0],
            "isCpp": s[2],
            "isAsm": s[3],
            "usePgo": s[4],
            "extra": s[5],
            "url": ("/__gen/" + s[0][4:]) if s[0].startswith("gen/") else None,
        }
        for s in samples
    ]

    with sync_playwright() as p:
        browser = p.chromium.launch(headless=True)
        page = browser.new_context().new_page()
        page.goto(f"http://127.0.0.1:{port}/index.html")
        res = page.evaluate(
            """async ({ genList, genHdrs, sampleMeta, opt }) => {
              const { gunzip, extractTar } = await import("/lib/tar.js");
              const {
                BASE_RTOBJ, NACP, buildLinkArgs, buildNacpArgs, buildElf2NroArgs, preprocessSwitchThunkAsm
              } = await import("/lib/build_spec.js");
              const { default: createNacptool } = await import("/wasm/nacptool.mjs");
              const { default: createElf2Nro } = await import("/wasm/elf2nro.mjs");
              const sha = async (u8) =>
                Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", u8)))
                  .map((x) => x.toString(16).padStart(2, "0"))
                  .join("");

              const [cc1Gz, cc1pGz, asGz, ldGz, sysGz, rtGz, ntWasm, e2nWasm] = await Promise.all([
                fetch("/toolchain/cc1.wasm.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/toolchain/cc1plus.wasm.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/toolchain/as.wasm.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/toolchain/ld.wasm.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/toolchain/nx-sysroot.tar.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/toolchain/runtime-lifter.tar.gz").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/wasm/nacptool.wasm").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
                fetch("/wasm/elf2nro.wasm").then((r) => r.arrayBuffer()).then((b) => new Uint8Array(b)),
              ]);
              const [cc1Wasm, cc1pWasm, asWasm, ldWasm, sysTar, rtTar] = await Promise.all([
                gunzip(cc1Gz), gunzip(cc1pGz), gunzip(asGz), gunzip(ldGz), gunzip(sysGz), gunzip(rtGz),
              ]);
              const [cc1Mod, cc1pMod, asMod, ldMod] = await Promise.all([
                WebAssembly.compile(cc1Wasm),
                WebAssembly.compile(cc1pWasm),
                WebAssembly.compile(asWasm),
                WebAssembly.compile(ldWasm),
              ]);
              const sysEntries = extractTar(sysTar);
              const rtEntries = extractTar(rtTar);

              const hdrFiles = [];
              const pgoFiles = [];
              const rtSrcMap = new Map();
              for (const e of sysEntries) {
                if (e.name.startsWith("include/")) hdrFiles.push({ vp: `/inc/${e.name.slice(8)}`, data: e.data });
                else if (e.name.startsWith("gcc-inc/")) hdrFiles.push({ vp: `/gcc-inc/${e.name.slice(8)}`, data: e.data });
              }
              for (const e of rtEntries) {
                if (e.name.startsWith("pgo/") && e.name.endsWith(".gcda")) {
                  pgoFiles.push({ vp: `/pgo/${e.name.slice(4)}`, data: e.data });
                  continue;
                }
                if (!e.name.startsWith("runtime/")) continue;
                const rel = e.name.slice(8);
                if (/\\.(h|hpp|hh|inc|def)$/i.test(rel) || rel === "third_party/stb_vorbis.c") {
                  hdrFiles.push({ vp: `/rt/${rel}`, data: e.data });
                }
                rtSrcMap.set(rel, e.data);
              }
              const gHdrs = await Promise.all(
                genHdrs.map(async (f) => ({
                  vp: `/gen/${f}`,
                  data: new Uint8Array(await (await fetch(`/__gen/${f}`)).arrayBuffer()),
                }))
              );

              // 1. Compile 4 representative files inside real Chromium nro_worker.js
              const w = new Worker("/lib/nro_worker.js", { type: "module" });
              await new Promise((resolve, reject) => {
                w.onmessage = (e) => (e.data.type === "ready" ? resolve() : reject(new Error(e.data.error)));
                w.postMessage({
                  type: "init",
                  cc1JsUrl: "/toolchain/cc1.mjs",
                  cc1plusJsUrl: "/toolchain/cc1plus.mjs",
                  asJsUrl: "/toolchain/as.mjs",
                  cc1Module: cc1Mod,
                  cc1plusModule: cc1pMod,
                  asModule: asMod,
                  hdrFiles,
                  pgoFiles,
                });
              });
              const objShas = {};
              for (const s of sampleMeta) {
                let srcBytes = s.url
                  ? new Uint8Array(await (await fetch(s.url)).arrayBuffer())
                  : rtSrcMap.get(s.id.slice(3));
                if (s.isAsm) {
                  srcBytes = new TextEncoder().encode(preprocessSwitchThunkAsm(new TextDecoder().decode(srcBytes)));
                }
                const r = await new Promise((resolve) => {
                  w.onmessage = (e) => resolve(e.data);
                  w.postMessage({
                    type: "compile",
                    id: s.id,
                    isCpp: s.isCpp,
                    isAsm: s.isAsm,
                    usePgo: s.usePgo,
                    opt,
                    vfsSrc: s.vfsSrc,
                    srcBytes,
                    outRel: s.id + ".o",
                    extra: s.extra,
                    genHdrs: gHdrs,
                  });
                });
                if (!r.ok) throw new Error(`Worker failed on ${s.id}: ${r.err}`);
                objShas[s.id] = await sha(r.objBytes);
              }
              w.terminate();

              // 2. Link ALL 153 objects in exact deterministic browser_nro.js order with GNU ld.wasm
              const objRels = [
                ...genList.map((f) => `gen/${f.replace(/\\.(c|cc)$/, ".o")}`),
                ...BASE_RTOBJ.map((r) => `rt/${r.split("/").pop().replace(/\\.(c|cc|S)$/, ".o")}`),
              ];
              const { default: createLD } = await import("/toolchain/ld.mjs");
              const linker = await createLD({
                instantiateWasm: (info, cb) => {
                  WebAssembly.instantiate(ldMod, info).then(cb);
                  return {};
                },
                thisProgram: "ld",
                print: () => {},
                printErr: () => {},
              });
              const mkW = (vp, data) => {
                linker.FS.mkdirTree(vp.slice(0, vp.lastIndexOf("/")));
                linker.FS.writeFile(vp, data);
              };
              for (const e of sysEntries) {
                if (e.name.startsWith("lib/")) mkW(`/lib/${e.name.slice(4)}`, e.data);
                else if (e.name.startsWith("specs/")) mkW(`/specs/${e.name.slice(6)}`, e.data);
              }
              const objArgs = [];
              for (const rel of objRels) {
                const b = new Uint8Array(await (await fetch(`/__obj/${rel}`)).arrayBuffer());
                const vp = `/obj/${rel}`;
                mkW(vp, b);
                objArgs.push(vp);
              }
              const rcLink = linker.callMain(buildLinkArgs(objArgs, "/warband_dk.elf"));
              if (rcLink !== 0) throw new Error(`ld.wasm rc=${rcLink}`);
              const elfBytes = linker.FS.readFile("/warband_dk.elf").slice();

              // 3. nacptool.wasm + elf2nro.wasm
              const nt = await createNacptool({ wasmBinary: ntWasm, print: () => {}, printErr: () => {} });
              if (nt.callMain(buildNacpArgs(NACP.title, NACP.author, NACP.version, "/warband.nacp")) !== 0) {
                throw new Error("nacptool failed");
              }
              const nacpBytes = nt.FS.readFile("/warband.nacp").slice();
              const e2n = await createElf2Nro({ wasmBinary: e2nWasm, print: () => {}, printErr: () => {} });
              e2n.FS.writeFile("/warband_dk.elf", elfBytes);
              e2n.FS.writeFile("/warband.nacp", nacpBytes);
              if (e2n.callMain(buildElf2NroArgs({ elf: "/warband_dk.elf", nro: "/warband_dk.nro", nacp: "/warband.nacp" })) !== 0) {
                throw new Error("elf2nro failed");
              }
              const nroBytes = e2n.FS.readFile("/warband_dk.nro").slice();

              return {
                objShas,
                elfSha: await sha(elfBytes),
                elfLen: elfBytes.length,
                nroSha: await sha(nroBytes),
                nroLen: nroBytes.length,
                count: objArgs.length,
              };
            }""",
            {"genList": gen_list, "genHdrs": gen_hdrs, "sampleMeta": sample_meta, "opt": OPT},
        )
        browser.close()
    srv.shutdown()

    cnt = res["count"]
    print(f"=== NODE vs CHROMIUM 0-BYTE PARITY ({cnt} objs, opt={OPT}) ===")
    ok = True
    for k, exp in expected_obj_sha.items():
        got = res["objShas"][k]
        status = "EXACT MATCH (0 B diff)" if got == exp else "MISMATCH!!"
        print(f"  OBJ {k}: {status}")
        print(f"      node={exp}")
        print(f"      brow={got}")
        ok = ok and (got == exp)

    elf_len = res["elfLen"]
    elf_sha = res["elfSha"]
    elf_ok = elf_sha == expected_elf_sha
    print(f"  ELF ({elf_len} B): {'EXACT MATCH (0 B diff)' if elf_ok else 'MISMATCH!!'}")
    print(f"      node={expected_elf_sha}")
    print(f"      brow={elf_sha}")
    ok = ok and elf_ok

    nro_len = res["nroLen"]
    nro_sha = res["nroSha"]
    nro_ok = nro_sha == expected_nro_sha
    print(f"  NRO ({nro_len} B): {'EXACT MATCH (0 B diff)' if nro_ok else 'MISMATCH!!'}")
    print(f"      node={expected_nro_sha}")
    print(f"      brow={nro_sha}")
    ok = ok and nro_ok

    assert ok, "NODE vs CHROMIUM PARITY MISMATCH!"
    print("PASS: ALL NODE vs CHROMIUM 0-BYTE PARITY CHECKS PASSED!")


if __name__ == "__main__":
    main()
