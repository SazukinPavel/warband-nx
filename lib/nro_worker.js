// ES6 Web Worker running GCC 15.2.0 (cc1.wasm / cc1plus.wasm) + GNU Binutils 2.45.1 (as.wasm).
// Produces 0-byte-diff identical AArch64 ELF objects to devkitpro/devkita64.

import {
  OPT,
  buildCc1Args,
  buildAsArgs,
} from "./build_spec.js";

let createCC1 = null;
let createCC1Plus = null;
let createAS = null;
let cc1Mod = null;
let cc1plusMod = null;
let asMod = null;
let hdrFiles = []; // [{ vp, data }]
let pgoFiles = []; // [{ vp, data }]

const mkInstantiate = (mod) => (info, cb) => {
  WebAssembly.instantiate(mod, info).then((inst) => cb(inst));
  return {};
};

function mountAll(fs, files, made) {
  for (const f of files) {
    const d = f.vp.slice(0, f.vp.lastIndexOf("/"));
    if (d && !made.has(d)) {
      fs.mkdirTree(d);
      made.add(d);
    }
    fs.writeFile(f.vp, f.data);
  }
}

self.onmessage = async (ev) => {
  const msg = ev.data;
  if (msg.type === "init") {
    try {
      const [m1, m2, m3] = await Promise.all([
        import(msg.cc1JsUrl),
        import(msg.cc1plusJsUrl),
        import(msg.asJsUrl),
      ]);
      createCC1 = m1.default;
      createCC1Plus = m2.default;
      createAS = m3.default;
      cc1Mod = msg.cc1Module;
      cc1plusMod = msg.cc1plusModule;
      asMod = msg.asModule;
      hdrFiles = msg.hdrFiles || [];
      pgoFiles = msg.pgoFiles || [];
      self.postMessage({ type: "ready" });
    } catch (err) {
      self.postMessage({ type: "init-error", error: String(err?.message || err) });
    }
    return;
  }

  if (msg.type === "compile") {
    const t0 = performance.now();
    const errs = [];
    try {
      let asmBytes = null;
      let rc = 0;

      if (msg.isAsm) {
        asmBytes = msg.srcBytes;
      } else {
        const isCpp = Boolean(msg.isCpp);
        const cc = await (isCpp ? createCC1Plus : createCC1)({
          instantiateWasm: mkInstantiate(isCpp ? cc1plusMod : cc1Mod),
          thisProgram: isCpp ? "cc1plus" : "cc1",
          print: () => {},
          printErr: (s) => errs.push(String(s)),
        });
        const made = new Set();
        mountAll(cc.FS, hdrFiles, made);
        if (msg.genHdrs?.length) mountAll(cc.FS, msg.genHdrs, made);
        if (msg.usePgo && pgoFiles.length) mountAll(cc.FS, pgoFiles, made);
        mountAll(cc.FS, [{ vp: msg.vfsSrc, data: msg.srcBytes }], made);

        const base = msg.vfsSrc.slice(msg.vfsSrc.lastIndexOf("/") + 1);
        const dot = base.lastIndexOf(".");
        const dumpext = dot >= 0 ? base.slice(dot) : "";
        const args = buildCc1Args({
          isCpp,
          vfsSrc: msg.vfsSrc,
          dumpbase: base,
          dumpext,
          outAsm: "/out.s",
          opt: msg.opt || OPT,
          usePgo: Boolean(msg.usePgo && pgoFiles.length),
          extra: msg.extra || [],
        });
        rc = cc.callMain(args);
        if (rc === 0) asmBytes = cc.FS.readFile("/out.s").slice();
      }

      let obj = null;
      if (rc === 0 && asmBytes) {
        const asm = await createAS({
          instantiateWasm: mkInstantiate(asMod),
          thisProgram: "as",
          print: () => {},
          printErr: (s) => errs.push(String(s)),
        });
        asm.FS.writeFile("/out.s", asmBytes);
        rc = asm.callMain(buildAsArgs("/out.s", "/out.o"));
        if (rc === 0) obj = asm.FS.readFile("/out.o").slice();
      }

      const dt = (performance.now() - t0) / 1000;
      if (rc !== 0 || !obj) {
        self.postMessage({
          type: "done",
          ok: false,
          id: msg.id,
          rc,
          dt,
          err: errs.slice(0, 12).join("\n"),
        });
      } else {
        self.postMessage(
          { type: "done", ok: true, id: msg.id, outRel: msg.outRel, dt, objBytes: obj },
          [obj.buffer]
        );
      }
    } catch (err) {
      self.postMessage({
        type: "done",
        ok: false,
        id: msg.id,
        rc: -1,
        dt: (performance.now() - t0) / 1000,
        err: String(err?.stack || err?.message || err),
      });
    }
  }
};
