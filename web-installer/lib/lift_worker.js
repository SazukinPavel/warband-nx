// Dedicated Web Worker running WarbandNX's lifter/lift.py + tools/par/fbpar.py
// via Pyodide + capstone_x86.wasm (with abi::__cxa_demangle).
// Keeps the browser main thread 100% responsive with live progress & instant cancellation.

const PYODIDE_INDEX = "https://cdn.jsdelivr.net/pyodide/v0.27.5/full/";

const DECODE_WASM_PY = `
import struct
from js import __wnCsBridge as _BR
GPR64 = ['rax', 'rcx', 'rdx', 'rbx', 'rsp', 'rbp', 'rsi', 'rdi'] + [f'r{i}' for i in range(8, 16)]
def _canon(n):
    legacy = {'a': 'rax', 'b': 'rbx', 'c': 'rcx', 'd': 'rdx'}
    if n.startswith('xmm'): return (n, 128, False)
    if n in GPR64: return (n, 64, False)
    if len(n) == 3 and n[0] == 'e' and n[1:] in ('ax','bx','cx','dx','si','di','bp','sp'):
        return ('r' + n[1:], 32, False)
    if n in ('ax','bx','cx','dx','si','di','bp','sp'): return ('r' + n, 16, False)
    if n in ('al','bl','cl','dl'): return (legacy[n[0]], 8, False)
    if n in ('ah','bh','ch','dh'): return (legacy[n[0]], 8, True)
    if n in ('sil','dil','bpl','spl'): return ('r' + n[:2], 8, False)
    if n.startswith('r') and n[1:].rstrip('dwb').isdigit():
        num = n[1:].rstrip('dwb'); suf = n[1+len(num):]
        return ('r' + num, {'':64,'d':32,'w':16,'b':8}[suf], False)
    return (n, 0, False)
REGBIT = {r: i for i, r in enumerate(GPR64)}
REGBIT.update({f'xmm{i}': 16 + i for i in range(16)})
XMM_ALL = 0xffff << 16
RSP_BIT = 1 << 4
ZERO_IDIOM = {'xor','sub','pxor','xorps','xorpd','pcmpeqd','pcmpeqb','pcmpeqw','psubd','psubq'}
_NAMES = list(_BR.regNames())
_REG = [(_canon(n) if n else ('', 0, False)) for n in _NAMES]
_RNAME = _NAMES
class Insn:
    __slots__ = ('addr', 'size', 'mn', 'ops', 'prefix', 'text', 'nxt', 'rd', 'wr')
    def __init__(self, addr, size, mn, ops, prefix, text, rd, wr):
        self.addr, self.size, self.mn, self.ops, self.prefix, self.text = addr, size, mn, ops, prefix, text
        self.nxt = addr + size
        self.rd, self.wr = rd, wr
    def __repr__(self): return f'{self.addr:x}: {self.text}'
class Decoder:
    def __init__(self): pass
    def decode(self, code, addr):
        from pyodide.ffi import to_js
        mv = memoryview(_BR.disasmFlat(to_js(bytes(code)), int(addr)).to_py())
        pos = 0
        count = struct.unpack_from('<I', mv, pos)[0]; pos += 4
        out, reg, rname, regbit, zi = [], _REG, _RNAME, REGBIT, ZERO_IDIOM
        for _ in range(count):
            iaddr, isize = struct.unpack_from('<QB', mv, pos); pos += 9
            mlen = mv[pos]; pos += 1; mn = bytes(mv[pos:pos+mlen]).decode('ascii'); pos += mlen
            olen = mv[pos]; pos += 1; op_str = bytes(mv[pos:pos+olen]).decode('ascii'); pos += olen
            npfx = mv[pos]; pos += 1; pfx = tuple(mv[pos:pos+npfx]); pos += npfx
            nops = mv[pos]; pos += 1; ops = []
            for _ in range(nops):
                kind, bits = mv[pos], mv[pos+1]; pos += 2
                if kind == 1:
                    rid = struct.unpack_from('<H', mv, pos)[0]; pos += 2
                    r, rb, hi = reg[rid]; ops.append(('r', r, rb, hi))
                elif kind == 2:
                    val = struct.unpack_from('<q', mv, pos)[0]; pos += 8
                    ops.append(('i', val, bits))
                elif kind == 3:
                    seg_id, base_id, idx_id, scale, disp = struct.unpack_from('<HHHBq', mv, pos); pos += 15
                    seg = rname[seg_id] if seg_id else None
                    base = reg[base_id][0] if base_id else None
                    index = reg[idx_id][0] if idx_id else None
                    if base == 'rip': disp = iaddr + isize + disp; base = 'abs'
                    ops.append(('m', seg, base, index, scale, disp, bits))
                else:
                    raise ValueError(f'operand kind {kind} at {iaddr:x}')
            nrd = mv[pos]; pos += 1; rd_ids = struct.unpack_from(f'<{nrd}H', mv, pos) if nrd else (); pos += 2*nrd
            nwr = mv[pos]; pos += 1; wr_ids = struct.unpack_from(f'<{nwr}H', mv, pos) if nwr else (); pos += 2*nwr
            rd = wr = 0
            for x in rd_ids:
                rb_i = regbit.get(reg[x][0])
                if rb_i is not None: rd |= 1 << rb_i
            for x in wr_ids:
                rb_i = regbit.get(reg[x][0])
                if rb_i is not None: wr |= 1 << rb_i
            if len(ops) == 2 and ops[0][0] == 'r' and ops[0] == ops[1] and mn in zi:
                rd &= ~(1 << regbit[ops[0][1]])
            out.append(Insn(iaddr, isize, mn, tuple(ops), pfx, f'{mn} {op_str}', rd, wr))
        return out
`;

self.onmessage = async (ev) => {
  const { csJsUrl, csWasm, whlBytes, lifterEntries, binBytes, parPasses } = ev.data;
  try {
    const progress = (label) => self.postMessage({ type: "progress", label });
    progress("Initializing capstone_x86.wasm in worker...");
    const { default: createCapstoneModule } = await import(csJsUrl);
    const cs = await createCapstoneModule({ wasmBinary: csWasm });
    cs._wn_cs_init();
    const regEnding = cs._wn_cs_reg_ending();
    const regNames = Array.from({ length: regEnding }, (_, i) => cs.UTF8ToString(cs._wn_cs_reg_name(i)) || null);
    globalThis.__wnCsBridge = {
      regNames: () => regNames,
      regEnding,
      demangle(s) {
        if (!s || !s.startsWith("_Z")) return s || "";
        const p = cs.stringToNewUTF8(s);
        const out = cs.UTF8ToString(cs._wn_demangle(p));
        cs._free(p);
        return out;
      },
      disasmFlat(codeUint8, addrArg) {
        const codePtr = cs._malloc(codeUint8.length || 1);
        if (codeUint8.length) cs.HEAPU8.set(codeUint8, codePtr);
        const outLenPtr = cs._malloc(4);
        const addrB = BigInt(addrArg);
        const addrLo = Number(addrB & 0xffffffffn) | 0;
        const addrHi = Number((addrB >> 32n) & 0xffffffffn) | 0;
        let bufPtr;
        try {
          bufPtr = cs._wn_cs_disasm_flat(codePtr, codeUint8.length, addrLo, addrHi, outLenPtr);
        } catch {
          bufPtr = cs._wn_cs_disasm_flat(codePtr, codeUint8.length, addrB, outLenPtr);
        }
        const outLen = cs.getValue(outLenPtr, "i32") >>> 0;
        const copy = new Uint8Array(cs.HEAPU8.buffer, bufPtr, outLen).slice();
        cs._free(codePtr);
        cs._free(outLenPtr);
        return copy;
      },
    };

    progress("Loading Pyodide runtime in worker...");
    importScripts(`${PYODIDE_INDEX}pyodide.js`);
    const py = await loadPyodide({
      indexURL: PYODIDE_INDEX,
      stdout: (line) => progress(`lift: ${line}`),
    });

    py.FS.mkdirTree("/tmp/wheels");
    py.FS.writeFile("/tmp/wheels/pyelftools.whl", whlBytes);
    py.runPython(`
import zipfile
with zipfile.ZipFile("/tmp/wheels/pyelftools.whl") as z:
    z.extractall("/lib/python3.12/site-packages")
`);
    for (const e of lifterEntries) {
      const vp = `/src/${e.name}`;
      py.FS.mkdirTree(vp.slice(0, vp.lastIndexOf("/")));
      py.FS.writeFile(vp, e.data);
    }
    py.FS.writeFile("/src/lifter/decode.py", DECODE_WASM_PY);
    py.FS.mkdirTree("/game");
    py.FS.mkdirTree("/out");
    py.FS.writeFile("/game/mb_warband_linux", binBytes);

    const passes = parPasses || [
      ["tools/par/fbpar.py", "/out/gen"],
      ["tools/par/scenetick.py", "/out/gen"],
      ["tools/par/sforward.py", "/out/gen", "dfb900", "e15690"],
      ["tools/par/skelahead.py", "/out/gen"],
    ];
    progress("Running lifter/lift.py (15,281 functions) + tools/par passes...");
    const passesJson = JSON.stringify(passes);
    await py.runPythonAsync(`
import sys, os, json, time
sys.path.insert(0, "/src/lifter")
import abi, emit
from js import __wnCsBridge as _BR
abi.demangle_all = lambda names: [_BR.demangle(n) for n in names]
# Report emit progress every 500 functions WITHOUT modifying lifter/lift.py itself.
_orig_emit_lift = emit.Fn.lift
_emit_count = [0]
_emit_total = [0]
_emit_t0 = [time.time()]
def _prog_emit_lift(self):
    i = _emit_count[0] + 1
    _emit_count[0] = i
    if i == 1:
        _emit_t0[0] = time.time()
        try:
            _emit_total[0] = len(self.X.P.funcs)
        except Exception:
            pass
    if i % 500 == 0 or (_emit_total[0] and i == _emit_total[0]):
        tot = f"/{_emit_total[0]}" if _emit_total[0] else ""
        print(f"emitting {i}{tot} functions ({time.time() - _emit_t0[0]:.0f}s)", flush=True)
    return _orig_emit_lift(self)
emit.Fn.lift = _prog_emit_lift
os.chdir("/src")
sys.argv = ["/src/lifter/lift.py", "/game/mb_warband_linux", "/out"]
exec(compile(open("/src/lifter/lift.py").read(), "/src/lifter/lift.py", "exec"), {"__name__": "__main__", "__file__": "/src/lifter/lift.py"})
for args in json.loads(${JSON.stringify(passesJson)}):
    script = "/src/" + args[0]
    sys.argv = [script] + args[1:]
    print("running " + " ".join(args))
    exec(compile(open(script).read(), script, "exec"), {"__name__": "__main__", "__file__": script})
`);

    const names = py.FS.readdir("/out/gen").filter((n) => n !== "." && n !== "..").sort();
    const files = [];
    const transfers = [];
    for (const name of names) {
      const data = py.FS.readFile(`/out/gen/${name}`).slice();
      files.push({ name, data });
      transfers.push(data.buffer);
    }
    self.postMessage({ type: "done", files }, transfers);
  } catch (err) {
    self.postMessage({ type: "error", error: String(err?.message || err) });
  }
};
