// Pure-JS incremental SHA-256 (FIPS 180-4) for non-secure HTTP contexts (e.g., LAN IP)
// and streaming progress updates on large files (e.g., 27 MB mb_warband_linux).
// Zero dependencies, works in browsers and Node.js.

const K = new Uint32Array([
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
]);

export class Sha256 {
  constructor() {
    this._h = new Uint32Array([
      0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    ]);
    this._buf = new Uint8Array(64);
    this._bufLen = 0;
    this._bytesHigh = 0;
    this._bytesLow = 0;
    this._w = new Uint32Array(64);
  }

  _compress(chunk, offset) {
    const w = this._w;
    for (let i = 0; i < 16; i += 1) {
      const p = offset + i * 4;
      w[i] =
        ((chunk[p] << 24) |
          (chunk[p + 1] << 16) |
          (chunk[p + 2] << 8) |
          chunk[p + 3]) >>>
        0;
    }
    for (let i = 16; i < 64; i += 1) {
      const x = w[i - 15];
      const y = w[i - 2];
      const s0 = (((x >>> 7) | (x << 25)) ^ ((x >>> 18) | (x << 14)) ^ (x >>> 3)) >>> 0;
      const s1 = (((y >>> 17) | (y << 15)) ^ ((y >>> 19) | (y << 13)) ^ (y >>> 10)) >>> 0;
      w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
    }

    const h = this._h;
    let a = h[0], b = h[1], c = h[2], d = h[3];
    let e = h[4], f = h[5], g = h[6], hh = h[7];

    for (let i = 0; i < 64; i += 1) {
      const S1 = (((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7))) >>> 0;
      const ch = ((e & f) ^ (~e & g)) >>> 0;
      const t1 = (hh + S1 + ch + K[i] + w[i]) >>> 0;
      const S0 = (((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10))) >>> 0;
      const maj = ((a & b) ^ (a & c) ^ (b & c)) >>> 0;
      const t2 = (S0 + maj) >>> 0;

      hh = g; g = f; f = e; e = (d + t1) >>> 0;
      d = c; c = b; b = a; a = (t1 + t2) >>> 0;
    }

    h[0] = (h[0] + a) >>> 0;
    h[1] = (h[1] + b) >>> 0;
    h[2] = (h[2] + c) >>> 0;
    h[3] = (h[3] + d) >>> 0;
    h[4] = (h[4] + e) >>> 0;
    h[5] = (h[5] + f) >>> 0;
    h[6] = (h[6] + g) >>> 0;
    h[7] = (h[7] + hh) >>> 0;
  }

  update(data) {
    const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
    const len = bytes.length;
    const newLow = (this._bytesLow + len) >>> 0;
    if (newLow < this._bytesLow) this._bytesHigh += 1;
    this._bytesLow = newLow;

    let pos = 0;
    if (this._bufLen > 0) {
      const take = Math.min(64 - this._bufLen, len);
      this._buf.set(bytes.subarray(0, take), this._bufLen);
      this._bufLen += take;
      pos += take;
      if (this._bufLen === 64) {
        this._compress(this._buf, 0);
        this._bufLen = 0;
      }
    }
    while (pos + 64 <= len) {
      this._compress(bytes, pos);
      pos += 64;
    }
    if (pos < len) {
      this._buf.set(bytes.subarray(pos), 0);
      this._bufLen = len - pos;
    }
    return this;
  }

  digestHex() {
    const bitLow = (this._bytesLow << 3) >>> 0;
    const bitHigh = ((this._bytesHigh << 3) | (this._bytesLow >>> 29)) >>> 0;

    const padLen = this._bufLen < 56 ? 56 - this._bufLen : 120 - this._bufLen;
    const pad = new Uint8Array(padLen + 8);
    pad[0] = 0x80;
    const dv = new DataView(pad.buffer);
    dv.setUint32(padLen, bitHigh, false);
    dv.setUint32(padLen + 4, bitLow, false);

    // Clone state so digestHex() does not corrupt if called once
    this.update(pad);
    let hex = "";
    for (let i = 0; i < 8; i += 1) {
      hex += this._h[i].toString(16).padStart(8, "0");
    }
    return hex;
  }
}

export function sha256HexSync(data) {
  return new Sha256().update(data).digestHex();
}

export async function sha256HexChunked(blobOrFile, { signal, onProgress, chunkSize = 1024 * 1024 } = {}) {
  const total = blobOrFile.size || 0;
  const hasher = new Sha256();
  let offset = 0;
  while (offset < total) {
    if (signal?.aborted) {
      throw new DOMException("Verification cancelled", "AbortError");
    }
    const end = Math.min(total, offset + chunkSize);
    const slice = blobOrFile.slice(offset, end);
    const buf = new Uint8Array(await slice.arrayBuffer());
    if (signal?.aborted) {
      throw new DOMException("Verification cancelled", "AbortError");
    }
    hasher.update(buf);
    offset = end;
    if (onProgress) onProgress({ loaded: offset, total });
    // Yield to browser UI thread so cancel button & progress bar stay responsive
    if (offset < total) {
      await new Promise((r) => setTimeout(r, 0));
    }
  }
  if (total === 0 && onProgress) onProgress({ loaded: 0, total: 0 });
  return hasher.digestHex();
}
