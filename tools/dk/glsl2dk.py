#!/usr/bin/env python3
"""Translate the game's GLSL 1.10 shader programs (from a GL trace: tools/gltrace/glshaders.py) to GLSL 4.50 for
deko3d and compile them to DKSH with uam (devkitA64 docker image).

Per program (vertex + fragment shader):
  - attributes get the program's glBindAttribLocation locations, varyings a location from one global table;
  - every non-sampler uniform of both stages goes into one std140 block (binding 0), same layout in both stages;
  - samplers get bindings 0.. in declaration order (vertex shader first);
  - gl_FragColor -> layout(location 0) out, texture2D/texture2DProj -> texture/textureProj.
Output: <out>/<key>.vsh.dksh, <key>.fsh.dksh and <out>/programs.bin, the table the runtime layer loads:
  u32 count; per program: u64 key, u32 ubo_size, u32 nuniforms, u32 nsamplers,
  per uniform: char name[48], u32 offset, u32 type (1 float, 2 vec2, 3 vec3, 4 vec4, 5 mat4, 6 int), u32 count;
  per sampler: char name[48], u32 binding.
key = fnv1a64(vertex source) ^ (fnv1a64(fragment source) * 31), as the runtime computes it at glLinkProgram.
usage: glsl2dk.py <shader dir> <out dir>"""
import json, os, re, struct, subprocess, sys

TYPES = {'float': (1, 4, 4), 'vec2': (2, 8, 8), 'vec3': (3, 12, 16), 'vec4': (4, 16, 16), 'mat4': (5, 64, 16),
         'int': (6, 4, 4), 'bool': (6, 4, 4)}
DECL = re.compile(r'^\s*(uniform|attribute|varying)\s+(?:(?:lowp|mediump|highp)\s+)?(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;', re.M)


def fnv(b):
    h = 0xcbf29ce484222325
    for c in b:
        h ^= c
        h = (h * 0x100000001b3) & 0xffffffffffffffff
    return h


def decls(src):
    return [(m.group(1), m.group(2), m.group(3), int(m.group(4)) if m.group(4) else 0, m.span()) for m in DECL.finditer(src)]


# --pow-exp2: every pow(x, y) as exp2(y * log2(max(x, 0))) (tools/dk/variants.py showed the console's result of
# the game's pow-heavy colour code departing from host GL while every input was equal)
POW = """float wn_pow(float x, float y) { return exp2(y * log2(max(x, 0.0))); }
vec2 wn_pow(vec2 x, vec2 y) { return exp2(y * log2(max(x, vec2(0.0)))); }
vec3 wn_pow(vec3 x, vec3 y) { return exp2(y * log2(max(x, vec3(0.0)))); }
vec4 wn_pow(vec4 x, vec4 y) { return exp2(y * log2(max(x, vec4(0.0)))); }
"""
POW_EXP2 = '--pow-exp2' in sys.argv
if POW_EXP2: sys.argv.remove('--pow-exp2')
# Every discard of a fragment shader is made at the end of main (a flag is set where it was). The console's
# result of a value computed before an alpha-test discard and used after it was wrong (tools/dk/variants.py,
# 2026-12-03: tmpvar_4 right before the discard, (250,250,0) instead of (36,38,43) after it: the yellow items),
# while host GL's was right; the shaders have no side effects, so discarding later gives the same pixels.
# --keep-discard: as the game wrote them.
LATE_DISCARD = '--keep-discard' not in sys.argv
if not LATE_DISCARD: sys.argv.remove('--keep-discard')


def late_discard(src):
    if not re.search(r'\bdiscard\s*;', src):
        return src
    m = re.search(r'\bvoid\s+main\s*\(\s*\)\s*\{', src)
    # helper functions of mods' shaders (The Last Days) may return; main itself, or a discard in a helper, may not
    if re.search(r'\breturn\b', src[m.start() if m else 0:]) or re.search(r'\bdiscard\s*;', src[:m.start() if m else 0]):
        return src      # left as written
    end = src.rindex('}')     # main is the last function (glsl-optimizer's output)
    if not m or end < m.end():
        raise SystemExit('late discard: no main')
    src = src[:end] + '  if (wn_kill) discard;\n' + src[end:]
    src = re.sub(r'\bdiscard\s*;', 'wn_kill = true;', src[:end]) + src[end:]
    m = re.search(r'\bvoid\s+main\s*\(\s*\)\s*\{', src)
    return src[:m.end()] + '\n  bool wn_kill = false;' + src[m.end():]


# Flora (grass, bushes, tree billboards: flora_ALPHATESTSHDW, 3.8 ms of the console's GPU time in a 100v100
# battle, 12-11 tour): with every discard at the end, each fragment of the alpha-tested foliage ran its four shadow
# taps and two pows even when it was going to be discarded. Its final alpha is known right after the diffuse
# fetch (tex.a * Color.a: the sun term adds 0 to w), so a fragment that every alpha test throws away skips the
# rest; the others run the code as it was, and the discard stays at the end. --no-flora-early: as before.
FLORA_EARLY = '--no-flora-early' not in sys.argv
if not FLORA_EARLY: sys.argv.remove('--no-flora-early')
FLORA_TEX = '  tmpvar_3 = texture (diffuse_texture, Tex0);\n'
FLORA_SIGNS = ['tmpvar_16.w = 0.0;', 'tmpvar_2 = (tex_col_1 * (Color + (tmpvar_16 * sun_amount_4)));', 'tex_col_1.w = tmpvar_3.w;',
               'if (((tmpvar_2.w - alpha_test_val) < 0.0)) {', 'if ((tmpvar_2.w < 0.1)) {', '  if (wn_kill) discard;\n']


def flora_early(src):
    tex = FLORA_TEX.replace('\n', '\r\n') if FLORA_TEX not in src else FLORA_TEX     # the traced sources keep CRLF
    if not all(x in src for x in FLORA_SIGNS) or src.count(tex) != 1:
        return src
    i = src.index(tex) + len(tex)
    j = src.rindex('  if (wn_kill) discard;\n')
    return (src[:i] + '  float wn_a = (tmpvar_3.w * Color.w);\n'
            '  if ((wn_kill || ((wn_a - alpha_test_val) < 0.0)) || (wn_a < 0.1)) {\n    wn_kill = true;\n  } else {\n'
            + src[i:j] + '  }\n' + src[j:])


# the battle water's reflection (12-13): the game reflects into a 256x256 target and shifts the lookup by 0.25 (0.5 on
# the ocean) of the ripple normal; stretched over the screen that is a flickering grain. Four taps around the point and a
# smaller shift. Off by default since 12-13 (the grain was waterbump replaced by another texture, a lifter bug fixed in
# lifter/emit.py CALL_ZERO): the game's shaders as they are; --water-smooth turns it on.
WATER_SMOOTH = '--water-smooth' in sys.argv
if WATER_SMOOTH: sys.argv.remove('--water-smooth')
WATER_FN = """vec4 wn_env4(sampler2D s, vec2 c) {
  vec2 d = vec2(0.75 / 256.0);
  return 0.25 * (texture2D(s, c - d) + texture2D(s, c + d) + texture2D(s, c + vec2(d.x, -d.y)) + texture2D(s, c + vec2(-d.x, d.y)));
}
"""


# the battle/map water's normal from the ripple texture: z = sqrt(1 - x^2 - y^2). The game's own 128x128 copies of
# waterbump (texture_detail < 100: it shrinks and recompresses them) have ~1% texels with x^2 + y^2 up to 1.01:
# sqrt of a negative number. In D3D9, the game's own renderer on Windows, sqrt is rsq + rcp and rsq takes the
# absolute value: no NaN, no dots. In GL it is NaN: on the Switch's GPU the clamp()s turn it into 0, the fresnel
# term into 1: white dots of sky reflection (12-13 console water dump). As D3D9: sqrt(abs()).
WATER_NAN = '--no-water-nan' not in sys.argv
if not WATER_NAN: sys.argv.remove('--no-water-nan')
NZ = re.compile(r'^(\s*)(normal_\d+)\.z = sqrt\(\(1\.0 - dot \(\2\.xy, \2\.xy\)\)\);', re.M)
def water_nan(src):
    if 'PosWater' not in src:
        return src
    return NZ.sub(lambda m: '%s%s.z = sqrt(abs((1.0 - dot (%s.xy, %s.xy))));' % (m.group(1), m.group(2), m.group(2), m.group(2)), src)


def water_smooth(src):
    if 'PosWater' not in src or not re.search(r'texture2D \(env_texture, ', src):
        return src
    src = re.sub(r'\((0\.25|0\.5) \* (normal_\d+)\.xy\)', lambda m: '(%s * %s.xy)' % ('0.1' if m.group(1) == '0.25' else '0.2', m.group(2)), src)
    src = src.replace('texture2D (env_texture, ', 'wn_env4 (env_texture, ')
    return re.sub(r'\bvoid\s+main\b', WATER_FN + 'void main', src, count=1)


def body(src):
    """the source without the declarations we re-emit and without #version"""
    if WATER_SMOOTH:
        src = water_smooth(src)
    if WATER_NAN:
        src = water_nan(src)
    src = re.sub(r'^\s*#version.*$', '', src, flags=re.M)
    src = DECL.sub('', src)
    src = re.sub(r'\btexture2DProj\b', 'textureProj', src)
    src = re.sub(r'\btexture2D\b', 'texture', src)
    if LATE_DISCARD and re.search(r'\bgl_FragColor\b', src):
        src = late_discard(src)
        if FLORA_EARLY:
            src = flora_early(src)
    src = re.sub(r'\bgl_FragColor\b', 'wn_FragColor', src)
    if POW_EXP2 and re.search(r'\bpow\b', src):
        src = re.sub(r'\bpow\b', 'wn_pow', src)
        src = re.sub(r'\bvoid\s+main\b', POW + 'void main', src, count=1)
    return src


def std140(uniforms):
    off, out = 0, []
    for name, ty, count in uniforms:
        code, size, align = TYPES[ty]
        if count:
            align = 16
            stride = max(size, 16) if ty != 'mat4' else 64
            size = stride * count
        off = (off + align - 1) // align * align
        out.append((name, off, code, max(count, 1), ty))
        off += size
    return out, (off + 15) // 16 * 16


# uniforms with an initial value (The Last Days: "uniform float swy_ui_opacity = 1.0f;", set only by the authors' own
# tools) keep that value: the game does not know them
UNI_INIT = re.compile(r'^\s*uniform\s+(\w+\s+\w+\s*=)', re.M)


def main():
    sdir, odir = sys.argv[1], sys.argv[2]
    os.makedirs(odir, exist_ok=True)
    progs = json.load(open(os.path.join(sdir, 'programs.json')))
    # global varying locations
    vary = {}
    for f in sorted(os.listdir(sdir)):
        if f.endswith('.glsl'):
            for q, ty, name, cnt, _ in decls(open(os.path.join(sdir, f), newline='').read()):
                if q == 'varying' and name not in vary:
                    vary[name] = len(vary)
    table, seen, jobs = [], set(), []
    gdir = os.path.join(odir, 'glsl')
    os.makedirs(gdir, exist_ok=True)
    for p in progs:
        vs = [s for s in p['shaders'] if s.startswith('vs_')][0]
        fs = [s for s in p['shaders'] if s.startswith('fs_')][0]
        vsrc, fsrc = open(os.path.join(sdir, vs), newline='').read(), open(os.path.join(sdir, fs), newline='').read()   # exact bytes: the key hashes them
        key = fnv(vsrc.encode()) ^ ((fnv(fsrc.encode()) * 31) & 0xffffffffffffffff)
        if key in seen:
            continue
        seen.add(key)
        vd, fd = decls(vsrc), decls(fsrc)
        unis, samplers = [], []
        for q, ty, name, cnt, _ in vd + fd:
            if q != 'uniform':
                continue
            if ty.startswith('sampler'):
                if name not in [s[0] for s in samplers]:
                    samplers.append((name, ty))
            elif name not in [u[0] for u in unis]:
                unis.append((name, ty, cnt))
        layout, size = std140(unis)
        # varying locations per program: the vertex shader's varyings in name order, then the fragment's others
        vary = {}
        for q, ty, name, cnt, _ in sorted(vd, key=lambda x: x[2]) + sorted(fd, key=lambda x: x[2]):
            if q == 'varying' and name not in vary:
                vary[name] = len(vary)
        block = ''
        if layout:
            block = 'layout(std140, binding = 0) uniform WnUniforms {\n' + ''.join(
                '  %s %s%s;\n' % (ty, name, '[%d]' % cnt if cnt > 1 else '') for name, _, _, cnt, ty in layout) + '};\n'
        samp = ''.join('layout(binding = %d) uniform %s %s;\n' % (i, ty, name) for i, (name, ty) in enumerate(samplers))
        head = '#version 450\n'
        v = head + ''.join('layout(location = %d) in %s %s;\n' % (p['attribs'].get(name, 15), ty, name)
                           for q, ty, name, cnt, _ in vd if q == 'attribute')
        v += ''.join('layout(location = %d) out %s %s;\n' % (vary[name], ty, name) for q, ty, name, cnt, _ in vd if q == 'varying')
        v += block + samp + UNI_INIT.sub(r'const \1', body(vsrc))
        f = head + ''.join('layout(location = %d) in %s %s;\n' % (vary[name], ty, name) for q, ty, name, cnt, _ in fd if q == 'varying')
        f += 'layout(location = 0) out vec4 wn_FragColor;\n' + block + samp + UNI_INIT.sub(r'const \1', body(fsrc))
        k = '%016x' % key
        open(os.path.join(gdir, k + '.vert'), 'w').write(v)
        open(os.path.join(gdir, k + '.frag'), 'w').write(f)
        table.append((key, size, layout, samplers))
        jobs.append(k)
    # compile all with uam in one container: the console's shader set comes from tools/uam (Mesa 20.1's codegen, no
    # dual issue: the stock uam 1.1.0 miscompiles big shaders), WN_UAM=<its build dir> (~/uam-work/build-201);
    # without it the stock uam of the devkitA64 image
    uam_dir = os.environ.get('WN_UAM')
    uam_bin = os.environ.get('WN_UAM_BIN')      # build.sh: the patched uam run directly (already inside its container)
    if uam_bin:
        od = os.path.abspath(odir)
        script = ''.join(('%s -s vert -o %s/%s.vsh.dksh %s/glsl/%s.vert || echo FAIL %s vert\n'
                          '%s -s frag -o %s/%s.fsh.dksh %s/glsl/%s.frag || echo FAIL %s frag\n')
                         % (uam_bin, od, k, od, k, k, uam_bin, od, k, od, k, k) for k in jobs)
        open(os.path.join(odir, 'compile.sh'), 'w').write(script)
        r = subprocess.run(['sh', os.path.join(odir, 'compile.sh')], capture_output=True, text=True)
    uam = '/u/uam' if uam_dir else '/opt/devkitpro/tools/bin/uam'
    script = ''.join(('%s -s vert -o /o/%s.vsh.dksh /o/glsl/%s.vert || echo FAIL %s vert\n'
                      '%s -s frag -o /o/%s.fsh.dksh /o/glsl/%s.frag || echo FAIL %s frag\n')
                     % (uam, k, k, k, uam, k, k, k) for k in jobs)
    if not uam_bin:
      open(os.path.join(odir, 'compile.sh'), 'w').write(script)
      vol = ['-v', '%s:/u' % os.path.abspath(uam_dir)] if uam_dir else []
      r = subprocess.run(['docker', 'run', '--rm', '-u', '%d:%d' % (os.getuid(), os.getgid()), '-v', '%s:/o' % os.path.abspath(odir)] + vol +
                       ['uam-build' if uam_dir else 'devkitpro/devkita64', 'sh', '/o/compile.sh'], capture_output=True, text=True)
    fails = [l for l in (r.stdout + r.stderr).splitlines() if l.startswith('FAIL')]
    errs = (r.stdout + r.stderr).splitlines()
    with open(os.path.join(odir, 'programs.bin'), 'wb') as b:
        b.write(struct.pack('<I', len(table)))
        for key, size, layout, samplers in table:
            b.write(struct.pack('<QIII', key, size, len(layout), len(samplers)))
            for name, off, code, cnt, _ in layout:
                b.write(struct.pack('<48sIII', name.encode(), off, code, cnt))
            for i, (name, _) in enumerate(samplers):
                b.write(struct.pack('<48sI', name.encode(), i))
    print('%d programs, %d failed compiles' % (len(table), len(fails)))
    for l in errs[:40]:
        print(l)


if __name__ == '__main__':
    main()
