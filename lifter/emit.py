"""C code generation: one C function per x86 function.

Registers are C locals (uint64_t / v4f), rsp is a parameter, the guest stack is ordinary memory.
Calls between lifted functions pass exactly the argument registers the callee reads (analysis.Summary.ins)
and return exactly what callers read (Summary.outs).  Indirect calls use the uniform wrapper i_<addr>."""
import struct

import analysis
import decode
import flags as FL
import imports

GPR_ORDER = ['rdi', 'rsi', 'rdx', 'rcx', 'r8', 'r9']
UNI_INT = GPR_ORDER + ['rsp', 'rax']
OUT_ORDER = ['rax', 'rdx', 'xmm0', 'xmm1']
UT = {8: 'uint8_t', 16: 'uint16_t', 32: 'uint32_t', 64: 'uint64_t', 128: 'v4f'}
ST = {8: 'int8_t', 16: 'int16_t', 32: 'int32_t', 64: 'int64_t'}
MASK = {8: 0xff, 16: 0xffff, 32: 0xffffffff, 64: 0xffffffffffffffff}
B = decode.REGBIT


X_SCALAR = True      # scalar float typing of xmm registers
X_FRAME = True       # stack slot promotion (frames.py)



# read-modify-writes of memory made atomic (as if they had a lock prefix): counters that runtime/wn_par_render.c
# lets several threads update at once. 0xdfc10d: rglStrategic_entity::render, ++scene->rendered_entities (+0xd8),
# which the next rglScene::render compares to a limit to set the level of detail (+0xdc): it must not lose a count.
ATOMIC_RMW = {0xdfc10d}

class Unsupported(Exception):
    pass


def hx(v):
    return f'0x{v:x}ull'


def sig_params(ins_mask):
    """ordered list of parameter register names for an input mask (rsp always present)"""
    out = [r for r in GPR_ORDER if ins_mask >> B[r] & 1]
    out.append('rsp')
    if ins_mask >> B['rax'] & 1:
        out.append('rax')
    out += [f'xmm{i}' for i in range(8) if ins_mask >> B[f'xmm{i}'] & 1]
    return out


def ret_fields(outs):
    return [r for r in OUT_ORDER if outs >> B[r] & 1]


def ret_type(outs):
    fl = ret_fields(outs)
    if not fl:
        return 'void'
    if fl == ['rax']:
        return 'uint64_t'
    if fl == ['xmm0']:
        return 'v4f'
    return 'wn_ret_' + '_'.join(fl)


def ctype(r):
    return 'v4f' if r.startswith('xmm') else 'uint64_t'


class Program:
    """lifting context shared by all functions"""

    def __init__(self, P, A):
        self.P, self.A = P, A
        self.im = P.im
        self.ret_types = set()
        self.import_used = set()
        self.copy_used = set()
        self.typedefs = set()
        self.problems = []
        self.blktrace = set()

    def in_symbol(self, v):
        import bisect
        if not hasattr(self, '_syms'):
            P = self.P
            self._syms = sorted((a, self.im.sym_size.get(a, 0)) for a in self.im.syms if P.data_lo <= a < P.data_hi)
            self._starts = [x[0] for x in self._syms]
        i = bisect.bisect_right(self._starts, v) - 1
        return i >= 0 and (self._syms[i][0] == v or v < self._syms[i][0] + self._syms[i][1])

    def fname(self, a):
        return f'f_{a:x}'

    def proto(self, a, body=False):
        s = self.A.S[a]
        rt = ret_type(s.outs)
        if rt.startswith('wn_ret_'):
            self.ret_types.add(rt)
        ps = ', '.join(f'{ctype(r)} {r}' for r in sig_params(s.ins))
        nm = f'WN_BODY({self.fname(a)})' if body else self.fname(a)
        return f'{rt} {nm}({ps})'

    # ---------------------------------------------------------- static addresses
    def static(self, v):
        """C expression for guest static address v (already known to be an address)"""
        P = self.P
        if v in THREAD_LOCAL:
            # per-thread copies of globals that code running on several threads writes (stage C): the game's
            # random seed (an inlined LCG at 614 sites)
            return f'((uint64_t)(uintptr_t)&{THREAD_LOCAL[v]})'
        if P.data_lo <= v < P.data_hi:
            c = self.im.copy_at(v)
            if c:
                self.copy_used.add(c[2])
                cn = 'wnc_' + c[2].split('@')[0]
                return f'((uint64_t)&{cn} + {v - c[0]})' if v != c[0] else f'((uint64_t)&{cn})'
            return f'S({hx(v)})'
        if v in P.funcs:
            return f'WN_FPTR({hx(v)}, i_{v:x})'
        if P.plt_lo <= v < P.plt_hi:
            name = P.import_at(v)
            self.import_used.add(name)
            return f'WN_IPTR({hx(v)}, {imp_cname(name)})'
        raise Unsupported(f'static address {v:x} outside image data')


THREAD_LOCAL = {0x19dc940: 'wn_rand_seed'}     # vc_rand_seed
# C code put at the head of a block (after its label), for a loop the lifted code runs too slowly on the console.
# 0xfa9bf0, Game::build_map_mesh: for each of 13 kinds, every face of the map mesh (144 bytes) is tested: is the
#   first vertex (36 bytes, by the index at face+4) inside a box (x in [fr+8, fr+44), y in [fr+72, fr+116))? On
#   the console that scan was 83% of build_map_mesh (~1.6 s of the save load, two cache misses a face, 12-12
#   sampler). Here the rejected faces are skipped by a native loop that prefetches ahead; [rsp+8] becomes the first
#   face that passes (or the last face, when none does) and the original code runs that iteration from the loop
#   head as before: it passes (or fails and ends the loop) the same way, leaving the same registers and stack.
BLOCK_PREFIX = {
  # 0xe61f90 (native noise, wn_noise_native): measured on the console 12-18, no gain (0.25 s either way): not used
  0xfa8ae0: ['{ extern unsigned wn_bmm_gen; wn_bmm_gen++; }     /* build_map_mesh entered: its face index is built anew (runtime/wn_native.c wn_bmm_next) */'],
  0xfa9bf0: [
    '{ extern int wn_block_prefix_off; if (!wn_block_prefix_off) {   /* native scan (lifter/emit.py BLOCK_PREFIX): skip the faces whose first vertex is outside the box */',
    '    extern uint64_t wn_bmm_next(const uint8_t *, const uint8_t *, uint64_t, uint64_t, float, float, float, float);',
    '    uint64_t i_ = LD64((rsp + 0x8ull));',
    '    const uint8_t *fb_ = (const uint8_t *)(uintptr_t)rdi, *vb_ = (const uint8_t *)(uintptr_t)LD64(rcx);',
    '    uint64_t n_ = ((LD64((rcx + 0x20ull)) - LD64((rcx + 0x18ull))) >> 4) * 0x8e38e38e38e38e39ull;',
    '    float xlo_ = LDF(((uint64_t)(uintptr_t)(fr_ + 8))), xhi_ = LDF(((uint64_t)(uintptr_t)(fr_ + 44)));',
    '    float ylo_ = LDF(((uint64_t)(uintptr_t)(fr_ + 72))), yhi_ = LDF(((uint64_t)(uintptr_t)(fr_ + 116)));',
    '    i_ = wn_bmm_next(fb_, vb_, n_, i_, xlo_, xhi_, ylo_, yhi_);   /* faces of this box indexed once (12-18) */',
    '    ST64((rsp + 0x8ull), i_ < n_ ? i_ : n_ - 1);     /* the original code then runs that one iteration */',
    '} }']}
# calls replaced by a result of 0 (the call is not made) when a condition (C, of the lifted state) holds
# 0xdfe8a7: rglTexture::init_Imp opens the TexturesHD path of a texture (rbp-0xc40, "%sTexturesHD/%s", written at
#   0xdfea2e) and, found, takes that file. A texture with numbered frames ([rbp-0x12d4] != 0: waterbump_0..19) takes
#   the other branch (0xdfe800), which never writes that buffer: in the game it held garbage and the open failed (40
#   opens of a garbage name in the game's strace); in the lifted code it held the previous texture's HD path, so the
#   20 frames of the battle water's ripples were that texture (the grain on the water). So: not called for those,
#   as in the game; called for every other texture (the TexturesHD versions, as the game takes them).
CALL_ZERO = {0xdfe8a7: ('LD32((rbp + (uint64_t)-4820ll)) != 0', 'fcaseopen of an unwritten buffer (rglTexture::init_Imp, a texture with numbered frames)')}
# allocations made bigger (an OR to the size). The bone matrix buffers of rglRenderer::process_render_record_main and
#   render_rc_hlsl are allocated once, for the bone count of the first skinned mesh drawn (count * 256 bytes), then
#   count * 64 bytes of every mesh are copied in: a first mesh of 7 bones and a later one of 32 write past the end
#   (AddressSanitizer with Prophesy of Pendor; the original game's heap is damaged the same way). 16 KB = 256 bones.
GROW = {0xe289ff: 0x4000, 0xe2a417: 0x4000}
# functions replaced by native code (runtime/wn_native.c), called with the same register parameters
NATIVE = {
    0x10eeed0: 'wn_native_dds_swap',                # nv_dds::CDDSImage::swap(void*, void*, unsigned) (rsi, rdx, rcx)
    0x10ef120: 'wn_native_dds_flip_dxtc1',          # flip_blocks_dxtc1(DXTColBlock*, unsigned) (rdi, rsi, rdx)
    0x10ef180: 'wn_native_dds_flip_dxtc3',          # flip_blocks_dxtc3
    0x10ef6c0: 'wn_native_dds_flip_dxtc5',          # flip_blocks_dxtc5
    0x10ef570: 'wn_native_dds_flip_dxt5_alpha',     # flip_dxt5_alpha(DXT5AlphaBlock*) (rsi)
}


def imp_cname(name):
    base = name.split('@')[0]
    return ('wns_' if base in imports.SHIM else 'wni_') + base


class Fn:
    def __init__(self, X, f):
        self.X, self.f = X, f
        self.P, self.A = X.P, X.A
        self.S = self.A.S[f.start]
        self.lines = []
        self.locals = set()
        self.flocals = {}          # name -> C type
        self.labels_used = set()

    # ---------------------------------------------------------------- operands
    def classify_imm(self, ins, v):
        """immediate operand value v of insn: returns C expr if it is a relocatable address, else None.
        Non-PIE GCC code materialises static addresses with 32-bit `mov r32, imm` or 64-bit stores/
        compares/adds; 32-bit ALU ops, masks and multiplications with values in the image range are
        integers (bitfields, hash constants)."""
        P = self.P
        mn = ins.mn
        d = ins.ops[0]
        w = d[2] if d[0] in ('r', 'i') else d[6]
        is_addr_ctx = (mn in ('mov', 'movabs') and (d[0] == 'r' or w == 64)) or mn == 'push' or \
                      (mn in ('cmp', 'add', 'sub') and w == 64)
        if not is_addr_ctx:
            return None
        if P.data_lo <= v < P.data_hi:
            if bin(v).count('1') <= 2 or bin(v + 1).count('1') == 1:
                if not self.X.in_symbol(v):
                    self.X.problems.append(f'{ins.addr:x}: round constant {v:x} kept as integer')
                    return None
            return self.X.static(v)
        if v in P.funcs or P.plt_lo <= v < P.plt_hi:
            if mn in ('mov', 'movabs', 'push', 'cmp'):
                return self.X.static(v)
        return None

    def ea(self, ins, o):
        """address expression (uint64_t) of memory operand o"""
        _, seg, base, index, scale, disp, bits = o
        P = self.P
        if seg == 'fs':
            parts = ['wn_tp()']
            if base:
                parts.append(self.reg64(base))
            if index:
                parts.append(f'{self.reg64(index)}*{scale}' if scale != 1 else self.reg64(index))
            if disp:
                parts.append(f'(uint64_t){disp}ll')
            return '(' + ' + '.join(parts) + ')'
        if seg:
            raise Unsupported(f'segment {seg}')
        if self.frame is not None and base in ('rsp', 'rbp') and index is None:
            try:
                k = (ins.addr, ins.ops.index(o))
            except ValueError:
                k = None
            off = self.frame['promoted'].get(k)
            if off is not None:
                self.uses_frame = True
                return f'((uint64_t)(uintptr_t)(fr_ + {off - self.frame["base"]}))'
        if base == 'abs' or (base is None and index is None):
            if not (P.data_lo <= disp < P.data_hi or P.code_lo <= disp < P.code_hi):
                return hx(disp & MASK[64])        # absolute low address (deliberate null-page access)
            return self.X.static(disp)
        parts = []
        if base:
            parts.append(self.reg64(base))
        if index:
            parts.append(f'{self.reg64(index)}*{scale}' if scale != 1 else self.reg64(index))
        if P.data_lo <= disp < P.data_hi:
            parts.append(self.X.static(disp))
        elif disp:
            parts.append(f'(uint64_t){disp}ll' if disp < 0 else hx(disp))
        return '(' + ' + '.join(parts) + ')' if len(parts) > 1 else parts[0]

    def reg64(self, r):
        self.locals.add(r)
        return r

    def rd(self, ins, o, bits=None):
        """read operand o as unsigned expression of its width"""
        k = o[0]
        if k == 'r':
            r, w, hi = o[1], o[2], o[3]
            self.locals.add(r)
            if r.startswith('xmm'):
                raise Unsupported('xmm as gpr')
            if hi:
                return f'(uint8_t)({r} >> 8)'
            return r if w == 64 else f'({UT[w]}){r}'
        if k == 'i':
            w = bits or o[2]
            v = o[1] & MASK[w]
            return hx(v) if w == 64 else f'({UT[w]}){hx(v)}'
        if k == 'm':
            w = bits or o[6]
            if o[1] == 'fs' and o[2] is None and o[3] is None and o[5] == 0x28:
                return '(uint64_t)WN_CANARY'
            return f'LD{w}({self.ea(ins, o)})'
        raise Unsupported(f'operand {o}')

    def wr(self, ins, o, val, bits=None):
        """write unsigned expression val (of width bits) into operand o"""
        k = o[0]
        if k == 'r':
            r, w, hi = o[1], o[2], o[3]
            self.locals.add(r)
            if hi:
                return f'{r} = ({r} & ~0xff00ull) | ((uint64_t)(uint8_t)({val}) << 8);'
            if w == 64:
                return f'{r} = {val};'
            if w == 32:
                return f'{r} = (uint32_t)({val});'
            m = MASK[w]
            return f'{r} = ({r} & ~{hx(m)}) | ({UT[w]})({val});'
        if k == 'm':
            w = bits or o[6]
            return f'ST{w}({self.ea(ins, o)}, ({UT[w]})({val}));'
        raise Unsupported(f'write operand {o}')

    # ---- scalar float typing of xmm registers (see classify_xmm)
    def uf(self, r):
        """is the value of xmm register r read by the current instruction an f32 web?"""
        if self.webs is None or not self.webs.use_f32(self.cur.addr, r):
            return False
        self.fx.add(r)
        return True

    def df(self, r):
        """is the value written to xmm register r by the current instruction an f32 web?"""
        if self.webs is None or not self.webs.def_f32(self.cur.addr, r):
            return False
        self.fx.add(r)
        return True

    def xv(self, r):
        """vector view of register r"""
        self.locals.add(r)
        return f'((v4f){{{r}_f}})' if self.uf(r) else r

    def setf(self, o, expr, merge=True):
        """write float expr to lane 0 of register operand o (merge keeps the upper lanes of vec registers)"""
        r = o[1]
        self.locals.add(r)
        if self.df(r):
            return f'{r}_f = {expr};'
        if merge:
            return f'{r} = SETF0({r}, {expr});'
        return f'{r} = (v4f){{{expr}, 0, 0, 0}};'

    def xr(self, ins, o, bits=128):
        """read xmm operand as v4f (memory: bits-wide load into lane 0, zero upper)"""
        if o[0] == 'r':
            return self.xv(o[1])
        a = self.ea(ins, o)
        if bits == 128:
            return f'LDV({a})'
        if bits == 64:
            return f'VQ2F((v2q){{LD64({a}), 0}})'
        if bits == 32:
            return f'VU2F((v4u){{LD32({a}), 0, 0, 0}})'
        raise Unsupported('xmm read size')

    def width(self, ins):
        for o in ins.ops:
            if o[0] in ('r', 'm'):
                return o[2] if o[0] == 'r' else o[6]
        return 64

    # ---------------------------------------------------------------- flags
    def fl(self, kind, w, a, b, r, extra=None):
        """record a flags producer at the current instruction"""
        ins = self.cur
        live = self.flive.get(ins.addr, 0) & self.fdef(ins)
        if not live:
            return []
        n = f'{ins.addr:x}'
        out = []
        t = UT[w] if w in UT else w
        self.prods[ins.addr] = (kind, w, n)
        if a is not None:
            self.flocals[f'fa_{n}'] = t
            out.append(f'fa_{n} = {a};')
        if b is not None:
            self.flocals[f'fb_{n}'] = t
            out.append(f'fb_{n} = {b};')
        if r is not None:
            self.flocals[f'fr_{n}'] = t
            out.append(f'fr_{n} = {r};')
        if extra:
            for nm, ty, ex in extra:
                self.flocals[f'{nm}_{n}'] = ty
                out.append(f'{nm}_{n} = {ex};')
        mat = self.fmat.get(ins.addr, 0) & self.fdef(ins)
        for fbit in (FL.CF, FL.PF, FL.ZF, FL.SF, FL.OF):
            if mat & fbit:
                self.flocals[FL.NAMES[fbit]] = 'int'
                out.append(f'{FL.NAMES[fbit]} = {self.flagexpr(ins.addr, fbit)};')
        return out

    def fdef(self, ins):
        return FL.use_def(ins)[1]

    def flagexpr(self, pa, fbit):
        kind, w, n = self.prods[pa]
        a, b, r = f'fa_{n}', f'fb_{n}', f'fr_{n}'
        s = ST.get(w)
        sign = f'(({s}){r} < 0)' if s else None
        par = f'wn_parity((uint8_t){r})'
        if kind in ('sub', 'dec', 'neg', 'sbb'):
            if fbit == FL.CF:
                if kind == 'sbb':
                    return f'(fc_{n} ? {a} <= {b} : {a} < {b})'
                return f'({a} < {b})'
            if fbit == FL.ZF: return f'({r} == 0)'
            if fbit == FL.SF: return sign
            if fbit == FL.OF: return f'(({s})(({a} ^ {b}) & ({a} ^ {r})) < 0)'
            if fbit == FL.PF: return par
        if kind in ('add', 'inc', 'adc'):
            if fbit == FL.CF:
                if kind == 'adc':
                    return f'(fc_{n} ? {r} <= {a} : {r} < {a})'
                return f'({r} < {a})'
            if fbit == FL.ZF: return f'({r} == 0)'
            if fbit == FL.SF: return sign
            if fbit == FL.OF: return f'(({s})(({a} ^ {r}) & ({b} ^ {r})) < 0)'
            if fbit == FL.PF: return par
        if kind == 'logic':
            if fbit in (FL.CF, FL.OF): return '0'
            if fbit == FL.ZF: return f'({r} == 0)'
            if fbit == FL.SF: return sign
            if fbit == FL.PF: return par
        if kind in ('shl', 'shr', 'sar'):
            # a = value, b = count (1..w-1), r = result
            if fbit == FL.CF:
                if kind == 'shl': return f'(int)(({a} >> ({w} - {b})) & 1)'
                if kind == 'shr': return f'(int)(({a} >> ({b} - 1)) & 1)'
                return f'(int)((({s}){a} >> ({b} - 1)) & 1)'
            if fbit == FL.OF:
                if kind == 'shl': return f'(int)((({r} >> {w - 1}) ^ ({a} >> ({w} - {b}))) & 1)'
                if kind == 'shr': return f'(int)(({a} >> {w - 1}) & 1)'
                return '0'
            if fbit == FL.ZF: return f'({r} == 0)'
            if fbit == FL.SF: return sign
            if fbit == FL.PF: return par
        if kind in ('rol', 'ror'):
            if fbit == FL.CF:
                return f'(int)({r} & 1)' if kind == 'rol' else f'(int)(({r} >> {w - 1}) & 1)'
            if fbit == FL.OF:
                if kind == 'rol': return f'(int)((({r} >> {w - 1}) ^ {r}) & 1)'
                return f'(int)((({r} >> {w - 1}) ^ ({r} >> {w - 2})) & 1)'
        if kind == 'mul':
            if fbit in (FL.CF, FL.OF): return f'fo_{n}'
            if fbit == FL.ZF: return f'({r} == 0)'
            if fbit == FL.SF: return sign
            if fbit == FL.PF: return par
        if kind == 'bt':
            if fbit == FL.CF: return f'fc_{n}'
            return '0'
        if kind == 'bsf':
            if fbit == FL.ZF: return f'({a} == 0)'
            return '0'
        if kind == 'fcmp':
            if fbit == FL.ZF: return f'(!({a} < {b} || {a} > {b}))'
            if fbit == FL.PF: return f'__builtin_isunordered({a}, {b})'
            if fbit == FL.CF: return f'(!({a} >= {b}))'
            return '0'
        if kind == 'mat':
            return FL.NAMES[fbit]
        raise Unsupported(f'flag {fbit} of {kind}')

    def cond(self, ins, cc):
        """C boolean expression for condition code cc at consumer ins"""
        p = self.fsingle.get(ins.addr)
        if p is None or p not in self.prods:
            if p is not None and p not in self.prods:
                raise Unsupported(f'flags producer {p:x} not emitted')
            fe = lambda fb: FL.NAMES[fb]
            for fb in (FL.CF, FL.PF, FL.ZF, FL.SF, FL.OF):
                if FL.CC_USE[cc] & fb:
                    self.flocals[FL.NAMES[fb]] = 'int'
            return self.cc_formula(cc, fe)
        kind, w, n = self.prods[p]
        a, b, r = f'fa_{n}', f'fb_{n}', f'fr_{n}'
        s = ST.get(w)
        if kind == 'sub':
            m = {'e': f'{a} == {b}', 'ne': f'{a} != {b}', 'b': f'{a} < {b}', 'ae': f'{a} >= {b}',
                 'a': f'{a} > {b}', 'be': f'{a} <= {b}', 'l': f'({s}){a} < ({s}){b}', 'ge': f'({s}){a} >= ({s}){b}',
                 'g': f'({s}){a} > ({s}){b}', 'le': f'({s}){a} <= ({s}){b}', 's': f'({s}){r} < 0',
                 'ns': f'({s}){r} >= 0'}
            if cc in m:
                return '(' + m[cc] + ')'
        if kind == 'logic':
            m = {'e': f'{r} == 0', 'ne': f'{r} != 0', 's': f'({s}){r} < 0', 'ns': f'({s}){r} >= 0',
                 'l': f'({s}){r} < 0', 'ge': f'({s}){r} >= 0', 'le': f'({s}){r} <= 0', 'g': f'({s}){r} > 0',
                 'b': '0', 'ae': '1', 'a': f'{r} != 0', 'be': f'{r} == 0', 'o': '0', 'no': '1'}
            if cc in m:
                return '(' + m[cc] + ')'
        if kind == 'fcmp':
            m = {'a': f'{a} > {b}', 'ae': f'{a} >= {b}', 'b': f'!({a} >= {b})', 'be': f'!({a} > {b})',
                 'e': f'!({a} < {b} || {a} > {b})', 'ne': f'({a} < {b} || {a} > {b})',
                 'p': f'__builtin_isunordered({a}, {b})', 'np': f'!__builtin_isunordered({a}, {b})'}
            if cc in m:
                return '(' + m[cc] + ')'
        if kind == 'add' and cc in ('b', 'ae'):
            return f'({r} < {a})' if cc == 'b' else f'({r} >= {a})'
        return self.cc_formula(cc, lambda fb: self.flagexpr(p, fb))

    @staticmethod
    def cc_formula(cc, fe):
        C, P_, Z, S_, O = (lambda: fe(FL.CF)), (lambda: fe(FL.PF)), (lambda: fe(FL.ZF)), (lambda: fe(FL.SF)), (lambda: fe(FL.OF))
        m = {'o': lambda: O(), 'no': lambda: f'!{O()}', 'b': lambda: C(), 'ae': lambda: f'!{C()}',
             'e': lambda: Z(), 'ne': lambda: f'!{Z()}', 'be': lambda: f'({C()} | {Z()})',
             'a': lambda: f'!({C()} | {Z()})', 's': lambda: S_(), 'ns': lambda: f'!{S_()}', 'p': lambda: P_(),
             'np': lambda: f'!{P_()}', 'l': lambda: f'({S_()} != {O()})', 'ge': lambda: f'({S_()} == {O()})',
             'le': lambda: f'({Z()} | ({S_()} != {O()}))', 'g': lambda: f'(!{Z()} & ({S_()} == {O()}))'}
        return '(' + m[cc]() + ')'

    # ================================================================ instructions
    def emit(self, ins):
        self.cur = ins
        mn = ins.mn
        ops = ins.ops
        h = getattr(self, 'i_' + mn.replace(' ', '_'), None)
        if h is not None:
            return h(ins, ops)
        c = FL.cc_of(mn)
        if c is not None:
            if mn.startswith('set'):
                return [self.wr(ins, ops[0], f'(uint8_t){self.cond(ins, c)}')]
            if mn.startswith('cmov'):
                w = ops[0][2]
                v = self.rd(ins, ops[1])
                d = self.rd(ins, ops[0])
                return [self.wr(ins, ops[0], f'({self.cond(ins, c)} ? {v} : {d})')]
        if mn in SSE_BIN:
            return self.sse_bin(ins, ops, SSE_BIN[mn])
        raise Unsupported(f'mnemonic {mn} ({ins.text})')

    # ---- moves
    def i_mov(self, ins, ops):
        d, s = ops
        if s[0] == 'r' and s[1].startswith('xmm') or d[0] == 'r' and d[1].startswith('xmm'):
            raise Unsupported('mov xmm')
        if s[0] == 'i':
            rel = self.classify_imm(ins, s[1])
            if rel is not None:
                if d[0] == 'r':
                    self.locals.add(d[1])
                    return [f'{d[1]} = {rel};']
                return [self.wr(ins, d, rel, 64)]
            w = d[2] if d[0] == 'r' else d[6]
            return [self.wr(ins, d, self.rd(ins, s, w))]
        w = d[2] if d[0] == 'r' else d[6]
        return [self.wr(ins, d, self.rd(ins, s, w))]

    i_movabs = i_mov

    def i_movzx(self, ins, ops):
        return [self.wr(ins, ops[0], self.rd(ins, ops[1]))]

    def i_movsx(self, ins, ops):
        d, s = ops
        sw = s[2] if s[0] == 'r' else s[6]
        return [self.wr(ins, d, f'({UT[d[2]]})({ST[d[2]]})({ST[sw]}){self.rd(ins, s)}')]

    i_movsxd = i_movsx

    def i_cdqe(self, ins, ops):
        self.locals.add('rax')
        return ['rax = (uint64_t)(int64_t)(int32_t)rax;']

    def i_cwde(self, ins, ops):
        self.locals.add('rax')
        return ['rax = (uint32_t)(int32_t)(int16_t)rax;']

    def i_cdq(self, ins, ops):
        self.locals |= {'rax', 'rdx'}
        return ['rdx = (uint32_t)((int32_t)rax >> 31);']

    def i_cqo(self, ins, ops):
        self.locals |= {'rax', 'rdx'}
        return ['rdx = (uint64_t)((int64_t)rax >> 63);']

    def i_lea(self, ins, ops):
        d, m = ops
        a = self.ea(ins, m)
        if d[2] == 32 and ('S(' in a or '&i_' in a or '&wn' in a):
            self.locals.add(d[1])
            return [f'{d[1]} = {a};']
        return [self.wr(ins, d, a if d[2] == 64 else f'({UT[d[2]]})({a})')]

    def i_xchg(self, ins, ops):
        a, b = ops
        if a[0] == 'r' and b[0] == 'r':
            if a == b:
                return []
            w = a[2]
            va, vb = self.rd(ins, a), self.rd(ins, b)
            return [f'{{ {UT[w]} t_ = {va};', '  ' + self.wr(ins, a, vb), '  ' + self.wr(ins, b, 't_'), '}']
        if a[0] == 'm':
            a, b = b, a
        w = a[2]
        return [self.wr(ins, a, f'__atomic_exchange_n(({UT[w]} *)(uintptr_t){self.ea(ins, b)}, {self.rd(ins, a)}, __ATOMIC_SEQ_CST)')]

    # ---- ALU
    def alu(self, ins, ops, op, kind, store=True, carry=None):
        d, s = ops[0], ops[1]
        w = d[2] if d[0] == 'r' else d[6]
        a = self.rd(ins, d)
        b = None
        if s[0] == 'i':
            rel = self.classify_imm(ins, s[1])
            if rel is not None:
                if w != 64:
                    self.X.problems.append(f'{ins.addr:x}: {w}-bit op with address immediate')
                b = rel
        if b is None:
            b = self.rd(ins, s, w)
        t = UT[w]
        if d[0] == 'r' and s[0] == 'r' and d == s and op in ('^', '-') and carry is None:
            body = [f'{{ {t} a_ = 0, b_ = 0, r_ = 0;']
        else:
            if carry is not None:
                r = f'({t})(a_ {op} b_ {op} ({t})c_)'
            else:
                r = f'({t})(a_ {op} b_)'
            body = [f'{{ {t} a_ = {a}, b_ = {b};']
            if carry is not None:
                body.append(f'  int c_ = {carry};')
            body.append(f'  {t} r_ = {r};')
        extra = [('fc', 'int', 'c_')] if carry is not None else None
        body += ['  ' + x for x in self.fl(kind, w, 'a_', 'b_', 'r_', extra)]
        if store:
            body.append('  ' + self.wr(ins, d, 'r_'))
        body.append('}')
        return body

    def i_add(self, ins, ops):
        if ins.addr in ATOMIC_RMW: return self.i_lock_add(ins, ops)
        return self.alu(ins, ops, '+', 'add')
    def i_sub(self, ins, ops): return self.alu(ins, ops, '-', 'sub')
    def i_cmp(self, ins, ops): return self.alu(ins, ops, '-', 'sub', store=False)
    def i_and(self, ins, ops): return self.alu(ins, ops, '&', 'logic')
    def i_or(self, ins, ops): return self.alu(ins, ops, '|', 'logic')
    def i_xor(self, ins, ops): return self.alu(ins, ops, '^', 'logic')
    def i_test(self, ins, ops): return self.alu(ins, ops, '&', 'logic', store=False)

    def i_adc(self, ins, ops):
        return self.alu(ins, ops, '+', 'adc', carry=self.flagval(ins, FL.CF))

    def i_sbb(self, ins, ops):
        d, s = ops
        if d[0] == 'r' and s == d:     # sbb r,r = -CF
            w = d[2]
            c = self.flagval(ins, FL.CF)
            out = [f'{{ int c_ = {c}; {UT[w]} a_ = {self.rd(ins, d)}, b_ = a_, r_ = ({UT[w]})(({UT[w]})0 - ({UT[w]})c_);']
            out += ['  ' + x for x in self.fl('sbb', w, 'a_', 'b_', 'r_', [('fc', 'int', 'c_')])]
            out += ['  ' + self.wr(ins, d, 'r_'), '}']
            return out
        return self.alu(ins, ops, '-', 'sbb', carry=self.flagval(ins, FL.CF))

    def flagval(self, ins, fbit):
        """value of one flag at a non-cc consumer (adc/sbb carry in, rep cmps, ...)"""
        p = self.fsingle.get(ins.addr)
        if p is not None and p in self.prods:
            return self.flagexpr(p, fbit)
        self.flocals[FL.NAMES[fbit]] = 'int'
        return FL.NAMES[fbit]

    def i_inc(self, ins, ops):
        d = ops[0]
        w = d[2] if d[0] == 'r' else d[6]
        t = UT[w]
        out = [f'{{ {t} a_ = {self.rd(ins, d)}, b_ = 1, r_ = ({t})(a_ + 1);']
        out += ['  ' + x for x in self.fl('inc', w, 'a_', 'b_', 'r_')]
        return out + ['  ' + self.wr(ins, d, 'r_'), '}']

    def i_dec(self, ins, ops):
        d = ops[0]
        w = d[2] if d[0] == 'r' else d[6]
        t = UT[w]
        out = [f'{{ {t} a_ = {self.rd(ins, d)}, b_ = 1, r_ = ({t})(a_ - 1);']
        out += ['  ' + x for x in self.fl('dec', w, 'a_', 'b_', 'r_')]
        return out + ['  ' + self.wr(ins, d, 'r_'), '}']

    def i_neg(self, ins, ops):
        d = ops[0]
        w = d[2] if d[0] == 'r' else d[6]
        t = UT[w]
        out = [f'{{ {t} a_ = 0, b_ = {self.rd(ins, d)}, r_ = ({t})(0 - b_);']
        out += ['  ' + x for x in self.fl('neg', w, 'a_', 'b_', 'r_')]
        return out + ['  ' + self.wr(ins, d, 'r_'), '}']

    def i_not(self, ins, ops):
        d = ops[0]
        w = d[2] if d[0] == 'r' else d[6]
        return [self.wr(ins, d, f'({UT[w]})~{self.rd(ins, d)}')]

    # ---- multiply / divide
    def i_imul(self, ins, ops):
        if len(ops) == 1:
            return self.mul1(ins, ops[0], True)
        if len(ops) == 2:
            d, a_, b_ = ops[0], ops[0], ops[1]
        else:
            d, a_, b_ = ops
        w = d[2]
        t, s = UT[w], ST[w]
        a = self.rd(ins, a_)
        b = self.rd(ins, b_, w)
        out = [f'{{ {s} r_; int o_ = __builtin_mul_overflow(({s}){a}, ({s}){b}, &r_);']
        out += ['  ' + x for x in self.fl('mul', w, None, None, f'({t})r_', [('fo', 'int', 'o_')])]
        return out + ['  ' + self.wr(ins, d, f'({t})r_'), '}']

    def i_mul(self, ins, ops):
        return self.mul1(ins, ops[0], False)

    def mul1(self, ins, src, signed):
        w = src[2] if src[0] == 'r' else src[6]
        b = self.rd(ins, src)
        self.locals |= {'rax', 'rdx'}
        if w == 64:
            ty = '__int128' if signed else 'unsigned __int128'
            cast = '(int64_t)' if signed else ''
            out = [f'{{ {ty} p_ = ({ty}){cast}rax * ({ty}){cast}{b};', '  rax = (uint64_t)p_; rdx = (uint64_t)(p_ >> 64);']
            ovf = '((int64_t)rdx != ((int64_t)rax >> 63))' if signed else '(rdx != 0)'
        elif w == 32:
            ty, cast = ('int64_t', '(int32_t)') if signed else ('uint64_t', '(uint32_t)')
            out = [f'{{ {ty} p_ = ({ty}){cast}rax * ({ty}){cast}{b};',
                   '  rax = (uint32_t)p_; rdx = (uint32_t)((uint64_t)p_ >> 32);']
            ovf = '((int32_t)rdx != ((int32_t)rax >> 31))' if signed else '((uint32_t)rdx != 0)'
        else:
            raise Unsupported(f'mul{w}')
        out += ['  ' + x for x in self.fl('mul', w, None, None, '(' + UT[w] + ')rax', [('fo', 'int', ovf)])]
        return out + ['}']

    def i_div(self, ins, ops):
        return self.div(ins, ops[0], False)

    def i_idiv(self, ins, ops):
        return self.div(ins, ops[0], True)

    def div(self, ins, src, signed):
        w = src[2] if src[0] == 'r' else src[6]
        b = self.rd(ins, src)
        self.locals |= {'rax', 'rdx'}
        if w == 64:
            if signed:
                return [f'{{ __int128 n_ = (__int128)(((unsigned __int128)rdx << 64) | rax); int64_t d_ = (int64_t){b};',
                        '  rax = (uint64_t)(int64_t)(n_ / d_); rdx = (uint64_t)(int64_t)(n_ % d_); }']
            return [f'{{ unsigned __int128 n_ = ((unsigned __int128)rdx << 64) | rax; uint64_t d_ = {b};',
                    '  rax = (uint64_t)(n_ / d_); rdx = (uint64_t)(n_ % d_); }']
        if w == 32:
            if signed:
                return [f'{{ int64_t n_ = (int64_t)(((uint64_t)(uint32_t)rdx << 32) | (uint32_t)rax); int64_t d_ = (int32_t){b};',
                        '  rax = (uint32_t)(n_ / d_); rdx = (uint32_t)(n_ % d_); }']
            return [f'{{ uint64_t n_ = ((uint64_t)(uint32_t)rdx << 32) | (uint32_t)rax; uint64_t d_ = (uint32_t){b};',
                    '  rax = (uint32_t)(n_ / d_); rdx = (uint32_t)(n_ % d_); }']
        if w == 16:
            if signed:
                return [f'{{ int32_t n_ = (int32_t)(((uint32_t)(uint16_t)rdx << 16) | (uint16_t)rax); int32_t d_ = (int16_t){b};',
                        '  rax = (rax & ~0xffffull) | (uint16_t)(n_ / d_); rdx = (rdx & ~0xffffull) | (uint16_t)(n_ % d_); }']
            return [f'{{ uint32_t n_ = ((uint32_t)(uint16_t)rdx << 16) | (uint16_t)rax; uint32_t d_ = (uint16_t){b};',
                    '  rax = (rax & ~0xffffull) | (uint16_t)(n_ / d_); rdx = (rdx & ~0xffffull) | (uint16_t)(n_ % d_); }']
        raise Unsupported(f'div{w}')

    # ---- shifts / bits
    def shift(self, ins, ops, kind):
        d = ops[0]
        w = d[2] if d[0] == 'r' else d[6]
        t, s = UT[w], ST[w]
        cnt = ops[1] if len(ops) > 1 else ('i', 1, 8)
        cm = 63 if w == 64 else 31
        a = self.rd(ins, d)
        if cnt[0] == 'i':
            n = cnt[1] & cm
            if n == 0:
                return []
            c = str(n)
        else:
            self.locals.add('rcx')
            c = f'(unsigned)(rcx & {cm})'
            if self.flive.get(ins.addr, 0) & FL.ALLF:
                raise Unsupported('flags of variable shift used')
        if kind == 'shl':
            r = f'({t})((uint64_t){"a_"} << c_)' if w < 64 else '(a_ << c_)'
        elif kind == 'shr':
            r = '(a_ >> c_)' if w == 64 else f'({t})((uint64_t)a_ >> c_)'
        elif kind == 'sar':
            r = f'({t})(({s})a_ >> c_)' if w == 64 else f'({t})((int64_t)({s})a_ >> c_)'
        elif kind == 'rol':
            r = f'wn_rol{w}(a_, c_)'
        else:
            r = f'wn_ror{w}(a_, c_)'
        out = [f'{{ {t} a_ = {a}; unsigned c_ = {c}; {t} r_ = {r};']
        if cnt[0] == 'i':
            out += ['  ' + x for x in self.fl(kind, w, 'a_', 'c_' if kind in ('shl', 'shr', 'sar') else None, 'r_')]
        return out + ['  ' + self.wr(ins, d, 'r_'), '}']

    def i_shl(self, ins, ops): return self.shift(ins, ops, 'shl')
    def i_sal(self, ins, ops): return self.shift(ins, ops, 'shl')
    def i_shr(self, ins, ops): return self.shift(ins, ops, 'shr')
    def i_sar(self, ins, ops): return self.shift(ins, ops, 'sar')
    def i_rol(self, ins, ops): return self.shift(ins, ops, 'rol')
    def i_ror(self, ins, ops): return self.shift(ins, ops, 'ror')

    def i_bt(self, ins, ops):
        d, s = ops
        w = d[2] if d[0] == 'r' else d[6]
        if d[0] == 'm' and s[0] != 'i':
            raise Unsupported('bt mem, reg')
        a = self.rd(ins, d)
        b = self.rd(ins, s, w)
        return self.fl('bt', w, None, None, None, [('fc', 'int', f'(int)(({a} >> ({b} & {w - 1})) & 1)')])

    def i_bsf(self, ins, ops):
        d, s = ops
        w = d[2]
        a = self.rd(ins, s)
        fn = '__builtin_ctzll' if w == 64 else '__builtin_ctz'
        out = [f'{{ {UT[w]} a_ = {a};']
        out += ['  ' + x for x in self.fl('bsf', w, 'a_', None, None)]
        return out + [f'  if (a_) {self.wr(ins, d, f"{fn}(a_)")}', '}']

    def i_bsr(self, ins, ops):
        d, s = ops
        w = d[2]
        a = self.rd(ins, s)
        fn = f'(63 - __builtin_clzll(a_))' if w == 64 else f'(31 - __builtin_clz(a_))'
        out = [f'{{ {UT[w]} a_ = {a};']
        out += ['  ' + x for x in self.fl('bsf', w, 'a_', None, None)]
        return out + [f'  if (a_) {self.wr(ins, d, fn)}', '}']

    def i_bswap(self, ins, ops):
        d = ops[0]
        fn = '__builtin_bswap64' if d[2] == 64 else '__builtin_bswap32'
        return [self.wr(ins, d, f'{fn}({self.rd(ins, d)})')]

    # ---- atomics
    def i_lock_cmpxchg(self, ins, ops):
        m, s = ops
        w = m[6]
        t = UT[w]
        self.locals.add('rax')
        out = [f'{{ {t} e_ = ({t})rax, o_ = e_; __atomic_compare_exchange_n(({t} *)(uintptr_t){self.ea(ins, m)}, &o_, {self.rd(ins, s)}, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);']
        out += ['  ' + x for x in self.fl('sub', w, 'e_', 'o_', f'({t})(e_ - o_)')]
        out.append('  if (e_ != o_) ' + self.wr(ins, ('r', 'rax', w, False), 'o_'))
        return out + ['}']

    i_cmpxchg = i_lock_cmpxchg

    def i_lock_xadd(self, ins, ops):
        m, s = ops
        w = m[6]
        t = UT[w]
        out = [f'{{ {t} b_ = {self.rd(ins, s)}; {t} a_ = __atomic_fetch_add(({t} *)(uintptr_t){self.ea(ins, m)}, b_, __ATOMIC_SEQ_CST);',
               f'  {t} r_ = ({t})(a_ + b_);']
        out += ['  ' + x for x in self.fl('add', w, 'a_', 'b_', 'r_')]
        return out + ['  ' + self.wr(ins, s, 'a_'), '}']

    def i_lock_add(self, ins, ops):
        m, s = ops
        w = m[6]
        t = UT[w]
        out = [f'{{ {t} b_ = {self.rd(ins, s, w)}; {t} a_ = __atomic_fetch_add(({t} *)(uintptr_t){self.ea(ins, m)}, b_, __ATOMIC_SEQ_CST);',
               f'  {t} r_ = ({t})(a_ + b_);']
        out += ['  ' + x for x in self.fl('add', w, 'a_', 'b_', 'r_')]
        return out + ['}']

    # ---- stack
    def i_push(self, ins, ops):
        o = ops[0]
        self.locals.add('rsp')
        if self.A.saves.get(ins.addr) == 'save':
            return ['rsp -= 8;']
        if o[0] == 'i':
            rel = self.classify_imm(ins, o[1])
            v = rel if rel is not None else hx(o[1] & MASK[64])
        else:
            v = self.rd(ins, o)
        return [f'{{ uint64_t v_ = {v}; rsp -= 8; ST64(rsp, v_); }}']

    def i_pop(self, ins, ops):
        if self.A.saves.get(ins.addr) == 'restore':
            return ['rsp += 8;']
        return ['{ uint64_t v_ = LD64(rsp); rsp += 8;', '  ' + self.wr(ins, ops[0], 'v_'), '}']

    def i_leave(self, ins, ops):
        self.locals |= {'rbp', 'rsp'}
        if self.S_saves_rbp:
            return ['rsp = rbp + 8;']
        return ['rsp = rbp; rbp = LD64(rsp); rsp += 8;']

    # ---- misc
    def i_nop(self, ins, ops): return []

    def i_pause(self, ins, ops):
        return ['WN_PAUSE();']      # spin-wait loop: compiler barrier so the polled memory is reloaded
    i_prefetchnta = i_nop
    i_cld = i_nop
    i_prefetcht0 = i_nop

    def i_int3(self, ins, ops): return [f'wn_trap({hx(ins.addr)});']
    i_ud2 = i_int3
    i_hlt = i_int3

    def i_rdtsc(self, ins, ops):
        self.locals |= {'rax', 'rdx'}
        return ['{ uint64_t t_ = wn_rdtsc(); rax = (uint32_t)t_; rdx = t_ >> 32; }']

    def i_cpuid(self, ins, ops):
        self.locals |= {'rax', 'rbx', 'rcx', 'rdx'}
        return ['wn_cpuid(&rax, &rbx, &rcx, &rdx);']

    def i_stmxcsr(self, ins, ops):
        return [f'ST32({self.ea(ins, ops[0])}, wn_get_mxcsr());']

    def i_ldmxcsr(self, ins, ops):
        return [f'wn_set_mxcsr(LD32({self.ea(ins, ops[0])}));']

    # ---- string ops
    def string_op(self, ins):
        mn = ins.mn
        self.locals |= {'rsi', 'rdi', 'rcx'}
        rep = mn.startswith('rep ') or 'rep' in ins.prefix or 0xf3 in ins.prefix
        base = mn.split()[-1]
        sz = {'b': 1, 'w': 2, 'd': 4, 'q': 8}[base[-1]]
        if base.startswith('movs'):
            if not rep:
                return [f'{{ ST{sz * 8}(rdi, LD{sz * 8}(rsi)); rdi += {sz}; rsi += {sz}; }}']
            return [f'{{ uint64_t n_ = rcx * {sz}; wn_movs((void *)(uintptr_t)rdi, (const void *)(uintptr_t)rsi, n_); rdi += n_; rsi += n_; rcx = 0; }}']
        if base.startswith('stos'):
            self.locals.add('rax')
            if not rep:
                return [f'{{ ST{sz * 8}(rdi, ({UT[sz * 8]})rax); rdi += {sz}; }}']
            return [f'{{ for (uint64_t i_ = 0; i_ < rcx; i_++) ST{sz * 8}(rdi + i_ * {sz}, ({UT[sz * 8]})rax); rdi += rcx * {sz}; rcx = 0; }}']
        if base == 'cmpsb' and mn.startswith('repe'):
            self.flocals.update({'zf': 'int', 'cf': 'int', 'sf': 'int', 'of': 'int', 'pf': 'int'})
            pre = self.materialise_all(ins)
            return pre + ['while (rcx) { uint8_t a_ = LD8(rsi), b_ = LD8(rdi); rsi++; rdi++; rcx--;',
                          '  uint8_t r_ = a_ - b_; zf = a_ == b_; cf = a_ < b_; sf = (int8_t)r_ < 0; of = (int8_t)((a_ ^ b_) & (a_ ^ r_)) < 0; pf = wn_parity(r_);',
                          '  if (!zf) break; }']
        if base == 'scasb' and mn.startswith('repne'):
            self.locals.add('rax')
            self.flocals.update({'zf': 'int', 'cf': 'int', 'sf': 'int', 'of': 'int', 'pf': 'int'})
            pre = self.materialise_all(ins)
            return pre + ['while (rcx) { uint8_t a_ = (uint8_t)rax, b_ = LD8(rdi); rdi++; rcx--;',
                          '  uint8_t r_ = a_ - b_; zf = a_ == b_; cf = a_ < b_; sf = (int8_t)r_ < 0; of = (int8_t)((a_ ^ b_) & (a_ ^ r_)) < 0; pf = wn_parity(r_);',
                          '  if (zf) break; }']
        raise Unsupported(f'string op {mn}')

    def materialise_all(self, ins):
        p = self.fsingle.get(ins.addr)
        out = []
        if p is not None and p in self.prods:
            for fb in (FL.CF, FL.PF, FL.ZF, FL.SF, FL.OF):
                out.append(f'{FL.NAMES[fb]} = {self.flagexpr(p, fb)};')
        self.prods[ins.addr] = ('mat', 8, f'{ins.addr:x}')
        return out

    def i_rep_movsq(self, ins, ops): return self.string_op(ins)
    i_rep_movsd = i_rep_movsq
    i_rep_movsb = i_rep_movsq
    i_rep_stosq = i_rep_movsq
    i_rep_stosd = i_rep_movsq
    i_rep_stosb = i_rep_movsq
    i_repe_cmpsb = i_rep_movsq
    i_repne_scasb = i_rep_movsq
    i_movsq = i_rep_movsq
    i_movsb = i_rep_movsq
    i_stosq = i_rep_movsq

    # ================================================================ SSE
    def xw(self, o, val):
        self.locals.add(o[1])
        if self.df(o[1]):
            return f'{o[1]}_f = ({val})[0];'
        return f'{o[1]} = {val};'

    def i_movaps(self, ins, ops):
        d, s = ops
        if d[0] == 'r' and s[0] == 'r':
            if self.df(d[1]):
                return [f'{d[1]}_f = {self.fsrc(ins, s)};']
            return [self.xw(d, self.xr(ins, s))]
        if d[0] == 'm':
            return [f'STV({self.ea(ins, d)}, {self.xr(ins, s)});']
        return [self.xw(d, self.xr(ins, s))]

    i_movups = i_movapd = i_movupd = i_movdqa = i_movdqu = i_movntps = i_movaps

    def i_movss(self, ins, ops):
        d, s = ops
        if d[0] == 'm':
            return [f'ST32({self.ea(ins, d)}, wn_f2u({self.fsrc(ins, s)}));']
        if s[0] == 'm':
            if self.df(d[1]):
                return [self.setf(d, f'LDF({self.ea(ins, s)})')]
            return [self.xw(d, self.xr(ins, s, 32))]
        if self.df(d[1]) or self.uf(s[1]):
            return [self.setf(d, self.fsrc(ins, s))]
        return [self.xw(d, f'__builtin_shufflevector({self.xr(ins, d)}, {self.xr(ins, s)}, 4, 1, 2, 3)')]

    def i_movsd(self, ins, ops):
        d, s = ops
        if d[0] == 'm' and s[0] == 'm':
            return self.string_op(ins)
        if d[0] == 'm':
            return [f'ST64({self.ea(ins, d)}, VQ({self.xr(ins, s)})[0]);']
        if s[0] == 'm':
            return [self.xw(d, self.xr(ins, s, 64))]
        return [self.xw(d, f'VQ2F(__builtin_shufflevector(VQ({self.xr(ins, d)}), VQ({self.xr(ins, s)}), 2, 1))')]

    def i_movd(self, ins, ops):
        d, s = ops
        if d[0] == 'r' and d[1].startswith('xmm'):
            v = self.rd(ins, s, 32)
            if self.df(d[1]):
                return [f'{d[1]}_f = wn_u2f((uint32_t)({v}));']
            return [self.xw(d, f'VU2F((v4u){{(uint32_t)({v}), 0, 0, 0}})')]
        if self.uf(s[1]):
            return [self.wr(ins, d, f'wn_f2u({s[1]}_f)', 32)]
        return [self.wr(ins, d, f'VU({self.xr(ins, s)})[0]', 32)]

    def i_movq(self, ins, ops):
        d, s = ops
        if d[0] == 'r' and d[1].startswith('xmm'):
            if s[0] == 'r' and s[1].startswith('xmm'):
                return [self.xw(d, f'VQ2F((v2q){{VQ({s[1]})[0], 0}})')]
            v = self.rd(ins, s, 64)
            return [self.xw(d, f'VQ2F((v2q){{{v}, 0}})')]
        return [self.wr(ins, d, f'VQ({self.xr(ins, s)})[0]', 64)]

    def i_movlps(self, ins, ops):
        d, s = ops
        if d[0] == 'm':
            return [f'ST64({self.ea(ins, d)}, VQ({self.xr(ins, s)})[0]);']
        return [self.xw(d, f'VQ2F((v2q){{LD64({self.ea(ins, s)}), VQ({d[1]})[1]}})')]

    i_movlpd = i_movlps

    def i_movhps(self, ins, ops):
        d, s = ops
        if d[0] == 'm':
            return [f'ST64({self.ea(ins, d)}, VQ({self.xr(ins, s)})[1]);']
        return [self.xw(d, f'VQ2F((v2q){{VQ({d[1]})[0], LD64({self.ea(ins, s)})}})')]

    i_movhpd = i_movhps

    def i_movlhps(self, ins, ops):
        d, s = ops
        return [self.xw(d, f'VQ2F(__builtin_shufflevector(VQ({d[1]}), VQ({s[1]}), 0, 2))')]

    def i_movhlps(self, ins, ops):
        d, s = ops
        return [self.xw(d, f'VQ2F(__builtin_shufflevector(VQ({d[1]}), VQ({s[1]}), 3, 1))')]

    def fsrc(self, ins, o, dbl=False):
        """scalar source lane 0 as float/double"""
        if o[0] == 'r':
            self.locals.add(o[1])
            if self.uf(o[1]):
                return f'VD({self.xv(o[1])})[0]' if dbl else f'{o[1]}_f'
            return f'VD({o[1]})[0]' if dbl else f'{o[1]}[0]'
        return f'LDD({self.ea(ins, o)})' if dbl else f'LDF({self.ea(ins, o)})'

    def sse_bin(self, ins, ops, spec):
        kind, op = spec
        d, s = ops[0], ops[1]
        dv = d[1]
        self.locals.add(dv)
        if kind == 'ss':
            a, b = self.fsrc(ins, d), self.fsrc(ins, s)
            r = {'min': f'({a} < {b} ? {a} : {b})', 'max': f'({a} > {b} ? {a} : {b})',
                 'sqrt': f'__builtin_sqrtf({b})', 'rsqrt': f'wn_rsqrtf({b})', 'rcp': f'wn_rcpf({b})'}.get(op, f'({a} {op} {b})')
            return [self.setf(d, r)]
        if kind == 'sd':
            a, b = f'VD({dv})[0]', self.fsrc(ins, s, True)
            r = {'min': f'({a} < {b} ? {a} : {b})', 'max': f'({a} > {b} ? {a} : {b})',
                 'sqrt': f'__builtin_sqrt({b})'}.get(op, f'({a} {op} {b})')
            return [f'{dv} = SETD0({dv}, {r});']
        if kind == 'logic' and self.df(dv):
            if d == s and op == '^':
                return [f'{dv}_f = 0.0f;']
            bs = f'wn_f2u({self.fsrc(ins, s)})' if s[0] == 'r' else f'LD32({self.ea(ins, s)})'
            if op == 'andn':
                return [f'{dv}_f = wn_u2f(~wn_f2u({self.fsrc(ins, d)}) & {bs});']
            return [f'{dv}_f = wn_u2f(wn_f2u({self.fsrc(ins, d)}) {op} {bs});']
        sv = self.xr(ins, s)
        if kind == 'ps':
            if op in ('min', 'max', 'sqrt', 'rsqrt', 'rcp'):
                return [f'{dv} = wn_{op}ps({dv}, {sv});' if op in ('min', 'max') else f'{dv} = wn_{op}ps({sv});']
            return [f'{dv} = {dv} {op} {sv};']
        if kind == 'pd':
            if op in ('min', 'max', 'sqrt'):
                return [f'{dv} = wn_{op}pd({dv}, {sv});' if op in ('min', 'max') else f'{dv} = wn_{op}pd({sv});']
            return [f'{dv} = (v4f)(VD({dv}) {op} VD({sv}));']
        if kind == 'logic':
            if op == 'andn':
                return [f'{dv} = (v4f)(~VU({dv}) & VU({sv}));']
            if d == s and op == '^':
                return [f'{dv} = (v4f){{0}};']
            return [f'{dv} = (v4f)(VU({dv}) {op} VU({sv}));']
        if kind in ('i32', 'i64', 'i16', 'i8'):
            V = {'i32': 'VU', 'i64': 'VQ', 'i16': 'VW', 'i8': 'VB'}[kind]
            if op == '-' and d == s:
                return [f'{dv} = (v4f){{0}};']
            return [f'{dv} = (v4f)({V}({dv}) {op} {V}({sv}));']
        if kind == 'call':
            return [f'{dv} = {op}({dv}, {sv});']
        raise Unsupported(kind)

    def i_sqrtss(self, ins, ops): return self.sse_bin(ins, ops, ('ss', 'sqrt'))
    def i_sqrtsd(self, ins, ops): return self.sse_bin(ins, ops, ('sd', 'sqrt'))

    def i_sqrtps(self, ins, ops):
        return [self.xw(ops[0], f'wn_sqrtps({self.xr(ins, ops[1])})')]

    def i_sqrtpd(self, ins, ops):
        return [self.xw(ops[0], f'wn_sqrtpd({self.xr(ins, ops[1])})')]

    def i_rsqrtps(self, ins, ops):
        return [self.xw(ops[0], f'wn_rsqrtps({self.xr(ins, ops[1])})')]

    def i_rcpps(self, ins, ops):
        return [self.xw(ops[0], f'wn_rcpps({self.xr(ins, ops[1])})')]

    # compares producing masks
    def sse_cmp(self, ins, ops, pred, kind):
        d, s = ops
        dv = d[1]
        self.locals.add(dv)
        if kind in ('ss', 'sd'):
            dbl = kind == 'sd'
            a, b = self.fsrc(ins, d, dbl), self.fsrc(ins, s, dbl)
            c = CMP_PRED[pred].format(a=a, b=b)
            if not dbl and self.df(dv):
                return [f'{dv}_f = wn_u2f(({c}) ? ~0u : 0u);']
            if dbl:
                return [f'{dv} = VQ2F((v2q){{({c}) ? ~0ull : 0ull, VQ({dv})[1]}});']
            return [f'{dv} = VU2F((v4u){{({c}) ? ~0u : 0u, VU({dv})[1], VU({dv})[2], VU({dv})[3]}});']
        sv = self.xr(ins, s)
        if kind == 'ps':
            return [f'{dv} = wn_cmp{pred}ps({dv}, {sv});']
        return [f'{dv} = wn_cmp{pred}pd({dv}, {sv});']

    def i_shufps(self, ins, ops):
        d, s, im = ops
        i = im[1]
        return [self.xw(d, f'__builtin_shufflevector({d[1]}, {self.xr(ins, s)}, {i & 3}, {i >> 2 & 3}, {4 + (i >> 4 & 3)}, {4 + (i >> 6 & 3)})')]

    def i_shufpd(self, ins, ops):
        d, s, im = ops
        i = im[1]
        return [self.xw(d, f'VQ2F(__builtin_shufflevector(VQ({d[1]}), VQ({self.xr(ins, s)}), {i & 1}, {2 + (i >> 1 & 1)}))')]

    def i_pshufd(self, ins, ops):
        d, s, im = ops
        i = im[1]
        v = self.xr(ins, s)
        return [self.xw(d, f'VU2F(__builtin_shufflevector(VU({v}), VU({v}), {i & 3}, {i >> 2 & 3}, {i >> 4 & 3}, {i >> 6 & 3}))')]

    def unpck(self, ins, ops, V, idx):
        d, s = ops
        return [self.xw(d, f'(v4f)__builtin_shufflevector({V}({d[1]}), {V}({self.xr(ins, s)}), {", ".join(map(str, idx))})')]

    def i_unpcklps(self, ins, ops): return self.unpck(ins, ops, 'VU', [0, 4, 1, 5])
    def i_unpckhps(self, ins, ops): return self.unpck(ins, ops, 'VU', [2, 6, 3, 7])
    def i_unpcklpd(self, ins, ops): return self.unpck(ins, ops, 'VQ', [0, 2])
    def i_unpckhpd(self, ins, ops): return self.unpck(ins, ops, 'VQ', [1, 3])
    def i_punpckldq(self, ins, ops): return self.unpck(ins, ops, 'VU', [0, 4, 1, 5])
    def i_punpckhdq(self, ins, ops): return self.unpck(ins, ops, 'VU', [2, 6, 3, 7])
    def i_punpcklqdq(self, ins, ops): return self.unpck(ins, ops, 'VQ', [0, 2])
    def i_punpckhqdq(self, ins, ops): return self.unpck(ins, ops, 'VQ', [1, 3])
    def i_punpcklwd(self, ins, ops): return self.unpck(ins, ops, 'VW', [0, 8, 1, 9, 2, 10, 3, 11])
    def i_punpckhwd(self, ins, ops): return self.unpck(ins, ops, 'VW', [4, 12, 5, 13, 6, 14, 7, 15])
    def i_punpcklbw(self, ins, ops): return self.unpck(ins, ops, 'VB', [k for i in range(8) for k in (i, 16 + i)])
    def i_punpckhbw(self, ins, ops): return self.unpck(ins, ops, 'VB', [k for i in range(8, 16) for k in (i, 16 + i)])

    # conversions
    def i_cvtsi2ss(self, ins, ops):
        d, s = ops
        w = s[2] if s[0] == 'r' else s[6]
        self.locals.add(d[1])
        return [self.setf(d, f'(float)({ST[w]}){self.rd(ins, s)}')]

    def i_cvtsi2sd(self, ins, ops):
        d, s = ops
        w = s[2] if s[0] == 'r' else s[6]
        self.locals.add(d[1])
        return [f'{d[1]} = SETD0({d[1]}, (double)({ST[w]}){self.rd(ins, s)});']

    def i_cvttss2si(self, ins, ops):
        d, s = ops
        return [self.wr(ins, d, f'(uint{d[2]}_t)wn_cvtt_f2i{d[2]}({self.fsrc(ins, s)})')]

    def i_cvttsd2si(self, ins, ops):
        d, s = ops
        return [self.wr(ins, d, f'(uint{d[2]}_t)wn_cvtt_d2i{d[2]}({self.fsrc(ins, s, True)})')]

    def i_cvtss2sd(self, ins, ops):
        d, s = ops
        self.locals.add(d[1])
        return [f'{d[1]} = SETD0({d[1]}, (double){self.fsrc(ins, s)});']

    def i_cvtsd2ss(self, ins, ops):
        d, s = ops
        self.locals.add(d[1])
        return [self.setf(d, f'(float){self.fsrc(ins, s, True)}')]

    def i_cvtps2pd(self, ins, ops):
        d, s = ops
        v = self.xr(ins, s, 64 if s[0] == 'm' else 128)
        return [self.xw(d, f'(v4f)__builtin_convertvector(__builtin_shufflevector({v}, {v}, 0, 1), v2d)')]

    def i_cvtpd2ps(self, ins, ops):
        d, s = ops
        v = self.xr(ins, s)
        return [self.xw(d, f'wn_cvtpd2ps({v})')]

    def i_cvtdq2ps(self, ins, ops):
        d, s = ops
        return [self.xw(d, f'__builtin_convertvector(VI({self.xr(ins, s)}), v4f)')]

    def i_cvtdq2pd(self, ins, ops):
        d, s = ops
        v = self.xr(ins, s, 64 if s[0] == 'm' else 128)
        return [self.xw(d, f'(v4f)__builtin_convertvector(__builtin_shufflevector(VI({v}), VI({v}), 0, 1), v2d)')]

    def i_cvttps2dq(self, ins, ops):
        return [self.xw(ops[0], f'wn_cvttps2dq({self.xr(ins, ops[1])})')]

    def i_cvttpd2dq(self, ins, ops):
        return [self.xw(ops[0], f'wn_cvttpd2dq({self.xr(ins, ops[1])})')]

    def fcmp(self, ins, ops, dbl):
        d, s = ops
        a = self.fsrc(ins, d, dbl)
        b = self.fsrc(ins, s, dbl)
        t = 'double' if dbl else 'float'
        return self.fl('fcmp', t, a, b, None)

    def i_ucomiss(self, ins, ops): return self.fcmp(ins, ops, False)
    def i_comiss(self, ins, ops): return self.fcmp(ins, ops, False)
    def i_ucomisd(self, ins, ops): return self.fcmp(ins, ops, True)
    def i_comisd(self, ins, ops): return self.fcmp(ins, ops, True)

    def i_movmskps(self, ins, ops):
        return [self.wr(ins, ops[0], f'wn_movmskps({self.xr(ins, ops[1])})', 32)]

    def i_movmskpd(self, ins, ops):
        return [self.wr(ins, ops[0], f'wn_movmskpd({self.xr(ins, ops[1])})', 32)]

    def i_pinsrw(self, ins, ops):
        d, s, im = ops
        v = self.rd(ins, s, 16) if s[0] == 'm' else f'(uint16_t){self.rd(ins, s)}'
        self.locals.add(d[1])
        return [f'{{ v8w t_ = VW({d[1]}); t_[{im[1] & 7}] = {v}; {d[1]} = (v4f)t_; }}']

    def vshift(self, ins, ops, fn):
        d, s = ops
        self.locals.add(d[1])
        if s[0] == 'i':
            return [f'{d[1]} = {fn}({d[1]}, {s[1] & 0xff});']
        return [f'{d[1]} = {fn}({d[1]}, VQ({self.xr(ins, s)})[0]);']

    def i_pslld(self, ins, ops): return self.vshift(ins, ops, 'wn_pslld')
    def i_psrld(self, ins, ops): return self.vshift(ins, ops, 'wn_psrld')
    def i_psrad(self, ins, ops): return self.vshift(ins, ops, 'wn_psrad')
    def i_psllq(self, ins, ops): return self.vshift(ins, ops, 'wn_psllq')
    def i_psrlq(self, ins, ops): return self.vshift(ins, ops, 'wn_psrlq')
    def i_pslldq(self, ins, ops): return self.vshift(ins, ops, 'wn_pslldq')
    def i_psrldq(self, ins, ops): return self.vshift(ins, ops, 'wn_psrldq')

    # ================================================================ control flow & calls
    def label(self, a):
        self.labels_used.add(a)
        return f'L_{a:x}'

    def vin(self, r, vexpr):
        """assign a v4f expression to register r"""
        self.locals.add(r)
        if self.df(r):
            return f'{r}_f = ({vexpr})[0];'
        return f'{r} = {vexpr};'

    def ret_stmt(self, called=False):
        """called: right after the call that a jump out of the function is. What the function returns is what that call left in the vector
        registers; an argument of it may have been in the same register as an f32 (the use found at this address is that one)"""
        xv = (lambda r: r) if called else self.xv
        fl = ret_fields(self.S.outs)
        for r in fl:
            self.locals.add(r)
        if not fl:
            return 'return;'
        if fl == ['rax']:
            return 'return rax;'
        if fl == ['xmm0']:
            return f'return {xv("xmm0")};'
        rt = ret_type(self.S.outs)
        return f'{{ {rt} r_; ' + ' '.join(f'r_.{r} = {xv(r) if r.startswith("xmm") else r};' for r in fl) + ' return r_; }'

    def call_direct(self, g, rsp_expr):
        s = self.A.S[g]
        args = []
        for r in sig_params(s.ins):
            if r == 'rsp':
                args.append(rsp_expr)
            else:
                self.locals.add(r)
                args.append(self.xv(r) if r.startswith('xmm') else r)
        call = f'{self.X.fname(g)}({", ".join(args)})'
        fl = ret_fields(s.outs)
        rt = ret_type(s.outs)
        for r in fl:
            self.locals.add(r)
        if not fl:
            return [call + ';']
        if fl == ['rax']:
            return [f'rax = {call};']
        if fl == ['xmm0']:
            return [self.vin('xmm0', call)]
        self.X.ret_types.add(rt)
        return [f'{{ {rt} r_ = {call}; ' + ' '.join(self.vin(r, f'r_.{r}') if r.startswith('xmm') else f'{r} = r_.{r};' for r in fl) + ' }']

    def native_args(self, spec_args, stack_base):
        """argument expressions for a native call following SysV order; stack args read from the guest stack"""
        out, ni, nf, ns = [], 0, 0, 0
        for c in spec_args:
            if c == 'i':
                if ni < 6:
                    r = GPR_ORDER[ni]
                    self.locals.add(r)
                    out.append(r)
                else:
                    out.append(f'LD64({stack_base} + {8 * ns})')
                    ns += 1
                ni += 1
            else:
                r = f'xmm{nf}'
                self.locals.add(r)
                if self.uf(r):
                    out.append(f'{r}_f' if c == 'f' else f'VD({self.xv(r)})[0]')
                else:
                    out.append(f'{r}[0]' if c == 'f' else f'VD({r})[0]')
                nf += 1
        return out

    def ret_native(self, ret, call):
        self.locals |= {'rax', 'rdx', 'xmm0'}
        if ret == 'v':
            return [call + ';']
        if ret == 'i':
            return [f'rax = (uint64_t){call};']
        if ret == 'I':
            return [f'{{ wn_ret_rax_rdx r_ = {call}; rax = r_.rax; rdx = r_.rdx; }}']
        if ret == 'f':
            if self.df('xmm0'):
                return [f'xmm0_f = {call};']
            return [f'xmm0 = SETF0((v4f){{0}}, {call});']
        if ret == 'd':
            return [self.vin('xmm0', f'SETD0((v4f){{0}}, {call})')]
        raise Unsupported(ret)

    def call_import(self, name, rsp_now):
        """rsp_now = guest rsp at the call instruction (stack args start there)"""
        ret, args, var = imports.parse(name)
        self.X.import_used.add(name)
        cn = imp_cname(name)
        if var:
            self.locals |= set(GPR_ORDER) | {'rax'} | {f'xmm{i}' for i in range(8)}
            xs = ', '.join(self.xv(f'xmm{i}') for i in range(8))
            va = ('{ wn_va va_ = {{rdi, rsi, rdx, rcx, r8, r9}, {' + xs + '}, '
                  f'{rsp_now}}}; ')
            return [va] + ['  ' + x for x in self.ret_native(ret, f'{cn}(&va_)')] + ['}']
        a = self.native_args(args, rsp_now)
        if name in ('__libc_start_main', 'pthread_create', '__cxa_atexit') or name in ('exit',):
            a = a + [rsp_now]
        return self.ret_native(ret, f'{cn}({", ".join(a)})')

    def call_indirect(self, ins, target, rsp_now, tail=False):
        ic = self.A.icall.get(ins.addr, ('fptr',))
        if ic[0] == 'glew':
            ret, args, var = imports.parse(ic[1])
            self.X.typedefs.add(ic[1])
            a = self.native_args(args, rsp_now)
            return self.ret_native(ret, f'((wnt_{ic[1]}){target})({", ".join(a)})')
        regs = GPR_ORDER + ['rax'] + [f'xmm{i}' for i in range(8)]
        self.locals |= set(regs) | {'rdx'}
        use = self.A.slot_ins(ic[1]) if ic[0] == 'vslot' else analysis.UNIFORM_IN
        args = []
        for r in GPR_ORDER:
            args.append(r if use >> B[r] & 1 else '0')
        args.append(f'{rsp_now} - 8')
        args.append('rax' if use >> B['rax'] & 1 else '0')
        for i in range(8):
            args.append(self.xv(f'xmm{i}') if use >> B[f'xmm{i}'] & 1 else '(v4f){0}')
        cons = self.A.ind_consume.get(ins.addr, analysis.OUTS) if not tail else analysis.OUTS
        out = [f'{{ wn_uret r_ = wn_ucall({target})({", ".join(args)}); rax = r_.rax; rdx = r_.rdx;']
        if cons >> B['xmm0'] & 1 or tail:
            self.locals.add('xmm0')
            out.append('  ' + self.vin('xmm0', 'WN_XR0(r_)'))
        if cons >> B['xmm1'] & 1 or tail:
            self.locals.add('xmm1')
            out.append('  ' + self.vin('xmm1', 'WN_XR1(r_)'))
        return out + ['}']

    def i_call(self, ins, ops):
        o = ops[0]
        self.locals.add('rsp')
        if ins.addr in CALL_ZERO:
            cond, why = CALL_ZERO[ins.addr]
            self.locals.add('rax')
            del CALL_ZERO[ins.addr]
            try:
                body = self.i_call(ins, ops)
            finally:
                CALL_ZERO[ins.addr] = (cond, why)
            return [f'if ({cond}) rax = 0;     /* {hx(ins.addr)}: {why}, not called */', 'else {'] + ['  ' + l for l in body] + ['}']
        if o[0] == 'i':
            t = o[1]
            if t in self.P.funcs:
                return self.call_direct(t, 'rsp - 8')
            if self.P.plt_lo <= t < self.P.plt_hi:
                name = self.P.import_at(t)
                out = self.call_import(name, 'rsp')
                if ins.addr in GROW:
                    out.insert(0, f'rdi |= {hx(GROW[ins.addr])};')
                if self.f.term.get(ins.addr, ('',))[0] == 'noreturn':
                    out.append(f'wn_unreachable({hx(ins.addr)});')
                return out
            if t == self.P.im.sections['.init'][0]:
                return []
            raise Unsupported(f'call {t:x}')
        if o[0] == 'r':
            tg = self.rd(ins, o)
        else:
            tg = self.rd(ins, o)
        return self.call_indirect(ins, tg, 'rsp')

    def i_ret(self, ins, ops):
        return [self.ret_stmt()]

    i_repz_ret = i_ret

    def i_jmp(self, ins, ops):
        t = self.f.term[ins.addr]
        k = t[0]
        if k == 'jmp':
            return [f'goto {self.label(t[1])};']
        if k == 'tail':
            return self.call_direct(t[1], 'rsp') + [self.ret_stmt(called=True)]
        if k == 'tailimp':
            return self.call_import(t[1], 'rsp + 8') + [self.ret_stmt(called=True)]
        if k == 'tailind':
            tg = self.rd(ins, ops[0])
            return self.call_indirect(ins, tg, 'rsp + 8', tail=True) + [self.ret_stmt(called=True)]
        if k == 'switch':
            return self.switch(ins, ops, t[1])
        raise Unsupported(f'jmp kind {k}')

    def switch(self, ins, ops, targets):
        o = ops[0]
        if o[0] == 'm':
            idx = self.reg64(o[3])
            cases = {i: tg for i, tg in enumerate(targets)}
        else:
            # relative table: target register = table + s32 entry
            f = self.f
            k = f.idx[ins.addr]
            table, ri, m = self.P.rel_table(f, k)
            # dense switch on the index captured at the movsxd (GCC builds a jump table again); the
            # target-offset form is sparse and compiles to a compare tree
            idx = f'jti_{ins.addr:x}'
            self.flocals[idx] = 'uint64_t'
            cases = {i: tg for i, tg in enumerate(targets)}
        out = [f'switch ({idx}) {{']
        for i, tg in cases.items():
            out.append(f'  case {i}: goto {self.label(tg)};')
        out.append(f'  default: wn_bad_switch({hx(ins.addr)});')
        out.append('}')
        return out

    def jcc(self, ins, ops):
        t = self.f.term[ins.addr]
        cc = FL.cc_of(ins.mn)
        c = self.cond(ins, cc)
        if t[0] == 'jcc':
            return [f'if {c} goto {self.label(t[1])};']
        if t[0] == 'jcctail':
            return [f'if {c} {{'] + ['  ' + x for x in self.call_direct(t[1], 'rsp')] + ['  ' + self.ret_stmt(called=True), '}']
        if t[0] == 'jcctailimp':
            return [f'if {c} {{'] + ['  ' + x for x in self.call_import(t[1], 'rsp + 8')] + ['  ' + self.ret_stmt(called=True), '}']
        raise Unsupported(f'jcc kind {t}')

    # ================================================================ function
    def landing_pads(self):
        """call insn addr -> (landing pad, selector) for calls inside LSDA call-site ranges with a pad.
        Warband only uses catch(...) (filter 1 -> type NULL) and cleanups (action 0 / filter 0)."""
        f = self.f
        L = f.landing
        if not L:
            return {}
        im = self.P.im
        base = L['actions']
        raw = im.read(base, 1 << 16)
        out = {}
        import program
        for s_, e_, lp, act in L['sites']:
            if not lp or lp not in f.block_at:
                continue
            sel = 0
            if act:
                q = act - 1
                for _ in range(64):
                    v, q2 = program.s_leb(raw, q)
                    n, _q3 = program.s_leb(raw, q2)
                    if v > 0:
                        sel = v           # catch clause (catch-all in this binary)
                        break
                    if n == 0:
                        break
                    q = q2 + n
            for ins in f.insns:
                if s_ <= ins.addr < e_ and ins.mn == 'call':
                    out[ins.addr] = (lp, sel)
        return out

    def build_webs(self):
        import xmmwebs
        f, A, S = self.f, self.A, self.S
        xs = [f'xmm{i}' for i in range(16)]
        X = self.X

        def call_uses(ins):
            t = f.term.get(ins.addr, ('',))[0]
            if ins.mn == 'call':
                o = ins.ops[0]
                if o[0] == 'i' and o[1] in A.S:
                    g = A.S[o[1]]
                    return ([x for x in xs if g.ins >> B[x] & 1], [x for x in ('xmm0', 'xmm1') if g.outs >> B[x] & 1])
                if o[0] == 'i':
                    name = self.P.import_at(o[1])
                    if name and name in imports.SPEC:
                        regs, _ = imports.arg_regs(name)
                        ret = imports.parse(name)[0]
                        return ([r for r in regs if r.startswith('xmm')], ['xmm0'] if ret in 'fd' else [])
                    return ([], [])
                ic = A.icall.get(ins.addr, ('fptr',))
                if ic[0] == 'glew':
                    regs, _ = imports.arg_regs(ic[1])
                    return ([r for r in regs if r.startswith('xmm')], [])
                return (xs[:8], ['xmm0', 'xmm1'])
            if t in ('tail', 'jcctail'):
                g = A.S[f.term[ins.addr][1]]
                return ([x for x in xs if g.ins >> B[x] & 1], [])
            if t in ('tailimp', 'jcctailimp'):
                regs, _ = imports.arg_regs(f.term[ins.addr][1])
                return ([r for r in regs if r.startswith('xmm')] + [x for x in ('xmm0', 'xmm1') if S.outs >> B[x] & 1], [])
            if t == 'tailind':
                return (xs[:8], [])
            return None

        def ret_uses(ins):
            if f.term.get(ins.addr, ('',))[0] == 'ret':
                return [x for x in ('xmm0', 'xmm1') if S.outs >> B[x] & 1]
            return None
        return xmmwebs.Webs(f, call_uses, ret_uses, [])

    def lift(self):
        f = self.f
        X = self.X
        self.fx = set()
        self.webs = self.build_webs() if X_SCALAR else None
        self.eh_sites = self.landing_pads()
        self.jt_capture = {}
        for b in f.blocks:
            if b.term[0] == 'switch':
                j = f.insns[b.hi - 1]
                if j.ops[0][0] == 'r':
                    rt = self.P.rel_table(f, b.hi - 1)
                    if rt:
                        self.jt_capture[f.insns[rt[2]].addr] = (j.addr, self.reg64(rt[1]))
        self.uses_eh = False
        import frames
        self.frame = frames.analyse(f, self.P) if X_FRAME else None
        self.uses_frame = False
        self.flive, self.fsingle, self.fmat = FL.analyse(f, self)
        self.prods = {}
        self.S_saves_rbp = 6 in X.P.im.cfi_saves.get(f.start, {})
        if any(p is not None for p in self.fsingle.values()):
            # pre-pass: register every flags producer (a consumer may precede its producer in layout)
            saved = (set(self.locals), dict(self.flocals))
            for ins in f.insns:
                if FL.use_def(ins)[1]:
                    try:
                        self.cur = ins
                        h = getattr(self, 'i_' + ins.mn.replace(' ', '_'), None)
                        if h is not None and ins.mn not in ('call',):
                            h(ins, ins.ops)
                    except Unsupported:
                        pass
            self.locals, self.flocals = saved
            self.labels_used = set()
        body = []
        for b in f.blocks:
            body.append(('label', b.start))
            for k in range(b.lo, b.hi):
                ins = f.insns[k]
                if FL.cc_of(ins.mn) is not None and ins.mn.startswith('j'):
                    lines = self.jcc(ins, ins.ops)
                else:
                    lines = self.emit(ins)
                if ins.addr in self.jt_capture:
                    lines = [f'jti_{self.jt_capture[ins.addr][0]:x} = {self.jt_capture[ins.addr][1]};'] + lines
                if ins.mn == 'call' and ins.addr in self.eh_sites:
                    lp, sel = self.eh_sites[ins.addr]
                    self.locals |= {'rax', 'rdx'}
                    self.labels_used.add(lp)
                    lines = ['try {'] + ['  ' + x for x in lines] + [
                        f'}} catch (...) {{ rax = wn_eh_enter(); rdx = {sel}; goto L_{lp:x}; }}']
                    self.uses_eh = True
                body.append(('c', f'/* {ins.addr:x}: {ins.text} */'))
                for l in lines:
                    body.append(('c', l))
            t = b.term[0]
            if t == 'fall' and b.succs:
                nxt = b.succs[0]
                body.append(('fall', nxt))
            elif t == 'jcc' and len(b.succs) > 1:
                body.append(('fall', b.succs[1]))
            elif t in ('jcctail', 'jcctailimp') and b.succs:
                body.append(('fall', b.succs[0]))
            elif t == 'falloff':
                body.append(('c', f'wn_trap({hx(b.end)});'))
            elif t in ('trap', 'noreturn'):
                pass
        # assemble
        params = sig_params(self.S.ins)
        out = []
        out.append(f'/* {f.name} */')
        hdr = X.proto(f.start, body=True)
        out.append(f'WN_FN {hdr} {{')
        fparams = [r for r in params if r.startswith('xmm') and self.webs is not None and self.webs.entry_f32(r)]
        for r in fparams:
            out.append(f'  float {r}_f = {r}[0];')
        gprs = [r for r in decode.GPR64 if r in self.locals and r not in params]
        if gprs:
            out.append('  uint64_t ' + ', '.join(f'{r} = 0' for r in gprs) + ';')
        xmms = [f'xmm{i}' for i in range(16) if f'xmm{i}' in self.locals and f'xmm{i}' not in params]
        if xmms:
            out.append('  v4f ' + ', '.join(f'{r} = {{0}}' for r in xmms) + ';')
        if self.uses_frame:
            out.append(f'  uint8_t fr_[{self.frame["size"]}] __attribute__((aligned(16)));   /* promoted stack slots */')
        fx = [f'xmm{i}' for i in range(16) if f'xmm{i}' in self.fx and f'xmm{i}' not in fparams]
        if fx:
            out.append('  float ' + ', '.join(f'{r}_f = 0' for r in fx) + ';')
        for nm, ty in sorted(self.flocals.items()):
            out.append(f'  {ty} {nm} = 0;')
        nb = len(body)
        blk = f.start in X.blktrace
        # loop headers (targets of back edges): compiler barrier, so memory polled in a loop is re-read every
        # iteration like the original does (the source may have used volatile, the machine code shows nothing)
        loophead = {b.start for b in f.blocks for p in b.preds if p >= b.start}
        if blk:
            for r in decode.GPR64:
                if r not in params and r not in gprs:
                    out.append(f'  uint64_t {r} = 0;')
        for i, (k, v) in enumerate(body):
            if k == 'label':
                if v in self.labels_used or v == f.start:
                    out.append(f'L_{v:x}:;')
                if v in loophead:
                    out.append('  WN_LOOPHEAD();')
                if v in BLOCK_PREFIX:
                    out.extend('  ' + l for l in BLOCK_PREFIX[v])
                if blk:
                    out.append(f'  WN_BLK({hx(v)});')
            elif k == 'c':
                out.append('  ' + v)
            elif k == 'fall':
                # fallthrough: goto unless the next emitted block is the target
                j = i + 1
                if not (j < nb and body[j] == ('label', v)):
                    out.append(f'  goto {self.label(v)};')
        out.append('}')
        return out


SSE_BIN = {
    'addss': ('ss', '+'), 'subss': ('ss', '-'), 'mulss': ('ss', '*'), 'divss': ('ss', '/'), 'minss': ('ss', 'min'),
    'maxss': ('ss', 'max'),
    'addsd': ('sd', '+'), 'subsd': ('sd', '-'), 'mulsd': ('sd', '*'), 'divsd': ('sd', '/'), 'minsd': ('sd', 'min'),
    'maxsd': ('sd', 'max'),
    'addps': ('ps', '+'), 'subps': ('ps', '-'), 'mulps': ('ps', '*'), 'divps': ('ps', '/'), 'minps': ('ps', 'min'),
    'maxps': ('ps', 'max'),
    'addpd': ('pd', '+'), 'subpd': ('pd', '-'), 'mulpd': ('pd', '*'), 'divpd': ('pd', '/'), 'minpd': ('pd', 'min'),
    'maxpd': ('pd', 'max'),
    'andps': ('logic', '&'), 'andpd': ('logic', '&'), 'pand': ('logic', '&'), 'orps': ('logic', '|'),
    'orpd': ('logic', '|'), 'por': ('logic', '|'), 'xorps': ('logic', '^'), 'xorpd': ('logic', '^'),
    'pxor': ('logic', '^'), 'andnps': ('logic', 'andn'), 'andnpd': ('logic', 'andn'), 'pandn': ('logic', 'andn'),
    'paddd': ('i32', '+'), 'psubd': ('i32', '-'), 'paddq': ('i64', '+'), 'psubq': ('i64', '-'),
    'paddw': ('i16', '+'), 'psubw': ('i16', '-'),
    'paddusw': ('call', 'wn_paddusw'), 'pmuludq': ('call', 'wn_pmuludq'), 'packssdw': ('call', 'wn_packssdw'),
    'packuswb': ('call', 'wn_packuswb'),
    'pcmpeqb': ('call', 'wn_pcmpeqb'), 'pcmpeqw': ('call', 'wn_pcmpeqw'), 'pcmpeqd': ('call', 'wn_pcmpeqd'),
    'pcmpgtb': ('call', 'wn_pcmpgtb'), 'pcmpgtw': ('call', 'wn_pcmpgtw'), 'pcmpgtd': ('call', 'wn_pcmpgtd'),
}

CMP_PRED = {'eq': '{a} == {b}', 'lt': '{a} < {b}', 'le': '{a} <= {b}', 'unord': '__builtin_isunordered({a}, {b})',
            'neq': '!({a} == {b})', 'nlt': '!({a} < {b})', 'nle': '!({a} <= {b})', 'ord': '!__builtin_isunordered({a}, {b})'}


def _mk_cmp(pred, kind):
    return lambda self, ins, ops: self.sse_cmp(ins, ops, pred, kind)


for _p in CMP_PRED:
    for _k in ('ps', 'pd', 'ss', 'sd'):
        setattr(Fn, f'i_cmp{_p}{_k}', _mk_cmp(_p, _k))
