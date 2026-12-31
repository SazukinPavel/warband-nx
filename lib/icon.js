// Pure-JS DXT1 DDS icon generator matching tools/nx_icon.sh:
//   convert main_menu_nord.dds -resize 1280x -crop 560x560+700+0 +repage -resize 256x256 -quality 92 icon.jpg
// Zero piracy: reads the user's own local Textures/main_menu_nord.dds inside the browser.

function rgb565(c) {
  return [
    Math.floor((((c >> 11) & 31) * 255) / 31),
    Math.floor((((c >> 5) & 63) * 255) / 63),
    Math.floor(((c & 31) * 255) / 31),
    255,
  ];
}

function decodeDxt1ToRgba(bytes, w, h, offset = 128) {
  const out = new Uint8ClampedArray(w * h * 4);
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const bw = w >> 2;
  const bh = h >> 2;
  let pos = offset;
  for (let by = 0; by < bh; by += 1) {
    for (let bx = 0; bx < bw; bx += 1) {
      const c0 = view.getUint16(pos, true);
      const c1 = view.getUint16(pos + 2, true);
      const bits = view.getUint32(pos + 4, true);
      pos += 8;
      const p0 = rgb565(c0);
      const p1 = rgb565(c1);
      const pal = [
        p0,
        p1,
        c0 > c1
          ? [
              Math.floor((2 * p0[0] + p1[0]) / 3),
              Math.floor((2 * p0[1] + p1[1]) / 3),
              Math.floor((2 * p0[2] + p1[2]) / 3),
              255,
            ]
          : [
              (p0[0] + p1[0]) >> 1,
              (p0[1] + p1[1]) >> 1,
              (p0[2] + p1[2]) >> 1,
              255,
            ],
        c0 > c1
          ? [
              Math.floor((p0[0] + 2 * p1[0]) / 3),
              Math.floor((p0[1] + 2 * p1[1]) / 3),
              Math.floor((p0[2] + 2 * p1[2]) / 3),
              255,
            ]
          : [0, 0, 0, 255],
      ];
      for (let py = 0; py < 4; py += 1) {
        const row = (by * 4 + py) * w + bx * 4;
        for (let px = 0; px < 4; px += 1) {
          const idx = (bits >>> (2 * (py * 4 + px))) & 3;
          const o = (row + px) * 4;
          const c = pal[idx];
          out[o] = c[0];
          out[o + 1] = c[1];
          out[o + 2] = c[2];
          out[o + 3] = c[3];
        }
      }
    }
  }
  return out;
}

export async function makeSwitchIconJpeg(ddsFile) {
  if (!ddsFile) return null;
  const bytes = ddsFile instanceof Uint8Array
    ? ddsFile
    : new Uint8Array(await ddsFile.arrayBuffer());
  if (bytes.length < 136) return null;
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (view.getUint32(0, true) !== 0x20534444) return null; // "DDS "
  const h = view.getUint32(12, true);
  const w = view.getUint32(16, true);
  const fourcc = String.fromCharCode(bytes[84], bytes[85], bytes[86], bytes[87]);
  if (fourcc !== "DXT1" || w < 4 || h < 4 || 128 + (w >> 2) * (h >> 2) * 8 > bytes.length) {
    return null;
  }

  const rgba = decodeDxt1ToRgba(bytes, w, h, 128);
  const srcCanvas = document.createElement("canvas");
  srcCanvas.width = w;
  srcCanvas.height = h;
  const sctx = srcCanvas.getContext("2d");
  sctx.putImageData(new ImageData(rgba, w, h), 0, 0);

  // Match tools/nx_icon.sh: scale width to 1280, crop 560x560 at (700, 0), resize to 256x256
  const scale = 1280 / w;
  const sx = Math.min(w, 700 / scale);
  const sy = 0;
  const sw = Math.min(w - sx, 560 / scale);
  const sh = Math.min(h, 560 / scale);

  const outCanvas = document.createElement("canvas");
  outCanvas.width = 256;
  outCanvas.height = 256;
  const octx = outCanvas.getContext("2d");
  octx.imageSmoothingEnabled = true;
  octx.imageSmoothingQuality = "high";
  octx.drawImage(srcCanvas, sx, sy, sw, sh, 0, 0, 256, 256);

  const blob = await new Promise((resolve) => outCanvas.toBlob(resolve, "image/jpeg", 0.92));
  if (!blob) return null;
  return new Uint8Array(await blob.arrayBuffer());
}
