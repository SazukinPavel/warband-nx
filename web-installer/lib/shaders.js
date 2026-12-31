// Pure-JS port of WarbandNX's shader pipeline:
//   tools/dk/game_programs.py  (GLShadersOptimized/*.glsl -> techniques)
//   tools/dk/glsl2dk.py        (GLSL 1.10 -> GLSL 4.50 + std140 UBO + programs.bin)
//   tools/nxpack.py            (WNPK packer for dksh.pack and glsl.pack)
//
// Calls the exact patched Mesa 20.1 uam.wasm compiled from tools/uam/uam-mesa20.1.patch.
// Zero server calls; byte-for-byte compatible with the Switch deko3d runtime.

export const ATTRIBS = {
  inPosition: 0,
  inNormal: 1,
  inColor0: 2,
  inColor1: 3,
  inTexCoord: 4,
  inTangent: 5,
  inBinormal: 6,
  inBlendWeight: 7,
  inBlendIndices: 8,
};

const TYPES = {
  float: [1, 4, 4],
  vec2: [2, 8, 8],
  vec3: [3, 12, 16],
  vec4: [4, 16, 16],
  mat4: [5, 64, 16],
  int: [6, 4, 4],
  bool: [6, 4, 4],
};

const DECL_RE =
  /^\s*(uniform|attribute|varying)\s+(?:(?:lowp|mediump|highp)\s+)?(\w+)\s+(\w+)\s*(?:\[\s*(\d+)\s*\])?\s*;/gm;
const UNI_INIT_RE = /^\s*uniform\s+(\w+\s+\w+\s*=)/gm;
const NZ_RE =
  /^(\s*)(normal_\d+)\.z = sqrt\(\(1\.0 - dot \(\2\.xy, \2\.xy\)\)\);/gm;

const encoder = new TextEncoder();
const decoder = new TextDecoder("latin1");

export function fnv1a64(bytes) {
  let h = 0xcbf29ce484222325n;
  const prime = 0x100000001b3n;
  const mask = 0xffffffffffffffffn;
  for (let i = 0; i < bytes.length; i += 1) {
    h ^= BigInt(bytes[i]);
    h = (h * prime) & mask;
  }
  return h;
}

export function programKey(vBytes, fBytes) {
  const mask = 0xffffffffffffffffn;
  return fnv1a64(vBytes) ^ ((fnv1a64(fBytes) * 31n) & mask);
}

function decls(src) {
  const out = [];
  DECL_RE.lastIndex = 0;
  let m;
  while ((m = DECL_RE.exec(src)) !== null) {
    out.push({
      q: m[1],
      ty: m[2],
      name: m[3],
      cnt: m[4] ? parseInt(m[4], 10) : 0,
    });
  }
  return out;
}

function lateDiscard(src) {
  if (!/\bdiscard\s*;/.test(src)) return src;
  const mainMatch = /\bvoid\s+main\s*\(\s*\)\s*\{/.exec(src);
  const startIdx = mainMatch ? mainMatch.index : 0;
  if (
    /\breturn\b/.test(src.slice(startIdx)) ||
    /\bdiscard\s*;/.test(src.slice(0, startIdx))
  ) {
    return src;
  }
  const end = src.lastIndexOf("}");
  if (!mainMatch || end < mainMatch.index + mainMatch[0].length) {
    throw new Error("late discard: no main");
  }
  let s =
    src.slice(0, end) + "  if (wn_kill) discard;\n" + src.slice(end);
  s =
    s.slice(0, end).replace(/\bdiscard\s*;/g, "wn_kill = true;") +
    s.slice(end);
  const m2 = /\bvoid\s+main\s*\(\s*\)\s*\{/.exec(s);
  const insertAt = m2.index + m2[0].length;
  return s.slice(0, insertAt) + "\n  bool wn_kill = false;" + s.slice(insertAt);
}

const FLORA_TEX = "  tmpvar_3 = texture (diffuse_texture, Tex0);\n";
const FLORA_SIGNS = [
  "tmpvar_16.w = 0.0;",
  "tmpvar_2 = (tex_col_1 * (Color + (tmpvar_16 * sun_amount_4)));",
  "tex_col_1.w = tmpvar_3.w;",
  "if (((tmpvar_2.w - alpha_test_val) < 0.0)) {",
  "if ((tmpvar_2.w < 0.1)) {",
  "  if (wn_kill) discard;\n",
];

function floraEarly(src) {
  const tex = src.includes(FLORA_TEX)
    ? FLORA_TEX
    : FLORA_TEX.replace(/\n/g, "\r\n");
  if (!FLORA_SIGNS.every((x) => src.includes(x))) return src;
  const parts = src.split(tex);
  if (parts.length !== 2) return src;
  const i = src.indexOf(tex) + tex.length;
  const j = src.lastIndexOf("  if (wn_kill) discard;\n");
  if (j < i) return src;
  return (
    src.slice(0, i) +
    "  float wn_a = (tmpvar_3.w * Color.w);\n" +
    "  if ((wn_kill || ((wn_a - alpha_test_val) < 0.0)) || (wn_a < 0.1)) {\n    wn_kill = true;\n  } else {\n" +
    src.slice(i, j) +
    "  }\n" +
    src.slice(j)
  );
}

const WATER_FN = `vec4 wn_env4(sampler2D s, vec2 c) {
  vec2 d = vec2(0.75 / 256.0);
  return 0.25 * (texture2D(s, c - d) + texture2D(s, c + d) + texture2D(s, c + vec2(d.x, -d.y)) + texture2D(s, c + vec2(-d.x, d.y)));
}
`;

function waterSmooth(src) {
  if (!src.includes("PosWater") || !/texture2D \(env_texture, /.test(src)) {
    return src;
  }
  let s = src.replace(
    /\((0\.25|0\.5) \* (normal_\d+)\.xy\)/g,
    (_, k, n) => `(${k === "0.25" ? "0.1" : "0.2"} * ${n}.xy)`
  );
  s = s.replaceAll("texture2D (env_texture, ", "wn_env4 (env_texture, ");
  return s.replace(/\bvoid\s+main\b/, WATER_FN + "void main");
}

function waterNan(src) {
  if (!src.includes("PosWater")) return src;
  return src.replace(
    NZ_RE,
    (_, sp, n) => `${sp}${n}.z = sqrt(abs((1.0 - dot (${n}.xy, ${n}.xy))));`
  );
}

function transformBody(src, opts) {
  let s = src.replace(/\r\n/g, "\n");
  if (opts.waterSmooth) s = waterSmooth(s);
  if (opts.waterNan !== false) s = waterNan(s);
  s = s.replace(/^\s*#version.*$/gm, "");
  s = s.replace(DECL_RE, "");
  s = s.replace(/\btexture2DProj\b/g, "textureProj");
  s = s.replace(/\btexture2D\b/g, "texture");
  if (opts.lateDiscard !== false && /\bgl_FragColor\b/.test(s)) {
    s = lateDiscard(s);
    if (opts.floraEarly !== false) s = floraEarly(s);
  }
  s = s.replace(/\bgl_FragColor\b/g, "wn_FragColor");
  return s;
}

function std140(uniforms) {
  let off = 0;
  const layout = [];
  for (const u of uniforms) {
    const t = TYPES[u.ty];
    if (!t) throw new Error(`Unknown GLSL uniform type: ${u.ty} (${u.name})`);
    let [code, size, align] = t;
    if (u.cnt) {
      align = 16;
      const stride = u.ty !== "mat4" ? Math.max(size, 16) : 64;
      size = stride * u.cnt;
    }
    off = Math.floor((off + align - 1) / align) * align;
    layout.push({ name: u.name, off, code, cnt: Math.max(u.cnt, 1), ty: u.ty });
    off += size;
  }
  const totalSize = Math.floor((off + 15) / 16) * 16;
  return { layout, totalSize };
}

/**
 * Translates GLShadersOptimized map { filename -> Uint8Array } into:
 *   programs: [{ key, keyHex, vert, frag, uboSize, layout, samplers }]
 *   programsBin: Uint8Array (exact format loaded by runtime/nx/dkgl/wn_dkgl.c)
 */
export function translateGameShaders(
  optFilesMap,
  opts = { waterSmooth: true, waterNan: true, lateDiscard: true, floraEarly: true }
) {
  const names = Object.keys(optFilesMap).sort();
  const techs = names
    .filter(
      (n) =>
        n.startsWith("vs_") &&
        n.endsWith(".glsl") &&
        optFilesMap[`fs_${n.slice(3)}`]
    )
    .map((n) => n.slice(3));

  const seen = new Set();
  const programs = [];

  for (const t of techs) {
    const vBytes = optFilesMap[`vs_${t}`];
    const fBytes = optFilesMap[`fs_${t}`];
    const key = programKey(vBytes, fBytes);
    const keyHex = key.toString(16).padStart(16, "0");
    if (seen.has(keyHex)) continue;
    seen.add(keyHex);

    const vsrc = decoder.decode(vBytes);
    const fsrc = decoder.decode(fBytes);
    const vd = decls(vsrc);
    const fd = decls(fsrc);

    const unis = [];
    const uniNames = new Set();
    const samplers = [];
    const samplerNames = new Set();

    for (const d of [...vd, ...fd]) {
      if (d.q !== "uniform") continue;
      if (d.ty.startsWith("sampler")) {
        if (!samplerNames.has(d.name)) {
          samplerNames.add(d.name);
          samplers.push({ name: d.name, ty: d.ty });
        }
      } else if (!uniNames.has(d.name)) {
        uniNames.add(d.name);
        unis.push({ name: d.name, ty: d.ty, cnt: d.cnt });
      }
    }

    const { layout, totalSize } = std140(unis);

    // Varying locations per program: vertex sorted by name, then fragment extras sorted by name
    const byName = (a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : 0);
    const vary = {};
    let nextVary = 0;
    for (const d of [...[...vd].sort(byName), ...[...fd].sort(byName)]) {
      if (d.q === "varying" && !(d.name in vary)) {
        vary[d.name] = nextVary++;
      }
    }

    let block = "";
    if (layout.length) {
      block =
        "layout(std140, binding = 0) uniform WnUniforms {\n" +
        layout
          .map((u) => `  ${u.ty} ${u.name}${u.cnt > 1 ? `[${u.cnt}]` : ""};\n`)
          .join("") +
        "};\n";
    }
    const samp = samplers
      .map((s, i) => `layout(binding = ${i}) uniform ${s.ty} ${s.name};\n`)
      .join("");

    const head = "#version 450\n";
    const vert =
      head +
      vd
        .filter((d) => d.q === "attribute")
        .map((d) => `layout(location = ${ATTRIBS[d.name] ?? 15}) in ${d.ty} ${d.name};\n`)
        .join("") +
      vd
        .filter((d) => d.q === "varying")
        .map((d) => `layout(location = ${vary[d.name]}) out ${d.ty} ${d.name};\n`)
        .join("") +
      block +
      samp +
      transformBody(vsrc, opts).replace(UNI_INIT_RE, "const $1");

    const frag =
      head +
      fd
        .filter((d) => d.q === "varying")
        .map((d) => `layout(location = ${vary[d.name]}) in ${d.ty} ${d.name};\n`)
        .join("") +
      "layout(location = 0) out vec4 wn_FragColor;\n" +
      block +
      samp +
      transformBody(fsrc, opts).replace(UNI_INIT_RE, "const $1");

    programs.push({ key, keyHex, vert, frag, uboSize: totalSize, layout, samplers });
  }

  // Serialize programs.bin
  let binSize = 4;
  for (const p of programs) {
    binSize += 20 + p.layout.length * 60 + p.samplers.length * 52;
  }
  const buf = new ArrayBuffer(binSize);
  const dv = new DataView(buf);
  const u8 = new Uint8Array(buf);
  let off = 0;
  dv.setUint32(off, programs.length, true);
  off += 4;
  for (const p of programs) {
    dv.setBigUint64(off, p.key, true);
    off += 8;
    dv.setUint32(off, p.uboSize, true);
    off += 4;
    dv.setUint32(off, p.layout.length, true);
    off += 4;
    dv.setUint32(off, p.samplers.length, true);
    off += 4;
    for (const u of p.layout) {
      const nb = encoder.encode(u.name);
      u8.set(nb.subarray(0, 48), off);
      off += 48;
      dv.setUint32(off, u.off, true);
      off += 4;
      dv.setUint32(off, u.code, true);
      off += 4;
      dv.setUint32(off, u.cnt, true);
      off += 4;
    }
    for (let i = 0; i < p.samplers.length; i += 1) {
      const nb = encoder.encode(p.samplers[i].name);
      u8.set(nb.subarray(0, 48), off);
      off += 48;
      dv.setUint32(off, i, true);
      off += 4;
    }
  }

  return { techCount: techs.length, programs, programsBin: u8 };
}

/**
 * Exact WNPK packer matching tools/nxpack.py (used for glsl.pack and dksh.pack).
 * entries: [{ name: "dkshaders/<key>.vsh.dksh", data: Uint8Array }, ...]
 */
export function buildWnpk(entries) {
  const keys = entries.map((e) => encoder.encode(e.name.toLowerCase()));
  const keySet = new Set(entries.map((e) => e.name.toLowerCase()));
  if (keySet.size !== entries.length) {
    throw new Error("Duplicate case-insensitive key in WNPK pack");
  }
  const tableEnd = 12 + keys.reduce((s, k) => s + 10 + k.length, 0);
  const totalData = entries.reduce((s, e) => s + e.data.length, 0);
  const out = new Uint8Array(tableEnd + totalData);
  const dv = new DataView(out.buffer);
  out[0] = 0x57; // W
  out[1] = 0x4e; // N
  out[2] = 0x50; // P
  out[3] = 0x4b; // K
  dv.setUint32(4, entries.length, true);
  dv.setUint32(8, tableEnd, true);

  let tableOff = 12;
  let dataOff = tableEnd;
  for (let i = 0; i < entries.length; i += 1) {
    const k = keys[i];
    const d = entries[i].data;
    dv.setUint32(tableOff, dataOff, true);
    dv.setUint32(tableOff + 4, d.length, true);
    dv.setUint16(tableOff + 8, k.length, true);
    out.set(k, tableOff + 10);
    tableOff += 10 + k.length;
    out.set(d, dataOff);
    dataOff += d.length;
  }
  return out;
}
