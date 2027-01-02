// Zero-dependency pure-JS ZIP writer (STORE method, UTF-8 names).
// Works in both browsers and Node.js. Suitable for small/medium companion kits
// and user-selected mod folders.

const CRC_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i += 1) {
  let c = i;
  for (let k = 0; k < 8; k += 1) {
    c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  }
  CRC_TABLE[i] = c >>> 0;
}

export function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i += 1) {
    c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

const encoder = new TextEncoder();

function toUint8(data) {
  if (data instanceof Uint8Array) return data;
  if (data instanceof ArrayBuffer) return new Uint8Array(data);
  if (typeof data === "string") return encoder.encode(data);
  throw new TypeError("Unsupported ZIP entry payload type");
}

function dosTimeDate(date = new Date()) {
  const year = Math.max(1980, date.getFullYear());
  const dosDate =
    ((year - 1980) << 9) | ((date.getMonth() + 1) << 5) | date.getDate();
  const dosTime =
    (date.getHours() << 11) |
    (date.getMinutes() << 5) |
    Math.floor(date.getSeconds() / 2);
  return { dosTime, dosDate };
}

/**
 * Internal helper that encodes ZIP headers (STORE, UTF-8) into an array of
 * Uint8Array chunks WITHOUT allocating a single contiguous Uint8Array for the
 * entire archive (fixes RangeError on >2 GiB archives in Chromium).
 */
function encodeZipParts(entries, { onProgress, signal } = {}) {
  const parts = [];
  const central = [];
  let offset = 0;
  const MAX_ZIP32 = 0xffffffff;

  for (let idx = 0; idx < entries.length; idx += 1) {
    if (signal?.aborted) {
      throw new DOMException("ZIP export cancelled", "AbortError");
    }
    const entry = entries[idx];
    const nameBytes = encoder.encode(entry.name.replace(/^\/+/, ""));
    const payload = toUint8(entry.data);
    if (offset + 30 + nameBytes.length + payload.length > MAX_ZIP32) {
      throw new RangeError(
        "ZIP archive exceeds 4 GiB ZIP32 limit. Use individual file download buttons or Save Everything to SD Card."
      );
    }
    const sum = crc32(payload);
    const { dosTime, dosDate } = dosTimeDate(entry.date);

    // Local file header (30 bytes + name)
    const lh = new Uint8Array(30 + nameBytes.length);
    const lv = new DataView(lh.buffer);
    lv.setUint32(0, 0x04034b50, true);
    lv.setUint16(4, 20, true); // version needed
    lv.setUint16(6, 0x0800, true); // UTF-8 flag
    lv.setUint16(8, 0, true); // STORE
    lv.setUint16(10, dosTime, true);
    lv.setUint16(12, dosDate, true);
    lv.setUint32(14, sum, true);
    lv.setUint32(18, payload.length, true);
    lv.setUint32(22, payload.length, true);
    lv.setUint16(26, nameBytes.length, true);
    lv.setUint16(28, 0, true);
    lh.set(nameBytes, 30);

    parts.push(lh, payload);

    // Central directory header (46 bytes + name)
    const ch = new Uint8Array(46 + nameBytes.length);
    const cv = new DataView(ch.buffer);
    cv.setUint32(0, 0x02014b50, true);
    cv.setUint16(4, 20, true);
    cv.setUint16(6, 20, true);
    cv.setUint16(8, 0x0800, true);
    cv.setUint16(10, 0, true);
    cv.setUint16(12, dosTime, true);
    cv.setUint16(14, dosDate, true);
    cv.setUint32(16, sum, true);
    cv.setUint32(20, payload.length, true);
    cv.setUint32(24, payload.length, true);
    cv.setUint16(28, nameBytes.length, true);
    cv.setUint16(30, 0, true);
    cv.setUint16(32, 0, true);
    cv.setUint16(34, 0, true);
    cv.setUint16(36, 0, true);
    cv.setUint32(38, 0, true);
    cv.setUint32(42, offset, true);
    ch.set(nameBytes, 46);
    central.push(ch);

    offset += lh.length + payload.length;
    if (onProgress) onProgress({ done: idx + 1, total: entries.length });
  }

  let centralSize = 0;
  for (const c of central) centralSize += c.length;
  if (offset + centralSize + 22 > MAX_ZIP32) {
    throw new RangeError(
      "ZIP archive exceeds 4 GiB ZIP32 limit. Use individual file download buttons or Save Everything to SD Card."
    );
  }

  const end = new Uint8Array(22);
  const ev = new DataView(end.buffer);
  ev.setUint32(0, 0x06054b50, true);
  ev.setUint16(4, 0, true);
  ev.setUint16(6, 0, true);
  ev.setUint16(8, entries.length, true);
  ev.setUint16(10, entries.length, true);
  ev.setUint32(12, centralSize, true);
  ev.setUint32(16, offset, true);
  ev.setUint16(20, 0, true);

  return { parts, central, end, totalSize: offset + centralSize + end.length };
}

/**
 * Builds a ZIP Blob from [{ name, data, date? }] without copying all payloads
 * into one giant contiguous Uint8Array. Safe for large multi-hundred-MB packs.
 */
export function buildZipBlob(entries, opts = {}) {
  const { parts, central, end } = encodeZipParts(entries, opts);
  return new Blob([...parts, ...central, end], { type: "application/zip" });
}

/**
 * Builds a ZIP archive (Uint8Array) from [{ name, data, date? }].
 * Uses STORE (compression method 0) so large mod assets are packaged instantaneously
 * with low CPU usage in the browser.
 */
export function buildZip(entries, opts = {}) {
  const { parts, central, end, totalSize } = encodeZipParts(entries, opts);
  const out = new Uint8Array(totalSize);
  let pos = 0;
  for (const p of parts) {
    out.set(p, pos);
    pos += p.length;
  }
  for (const c of central) {
    out.set(c, pos);
    pos += c.length;
  }
  out.set(end, pos);
  return out;
}

/**
 * Builds a ZIP Blob of any size from [{ name, data: Uint8Array | File }]: the whole game.
 * Each File is read once in small pieces for its CRC-32; the Blob then only refers to the file on disk,
 * so gigabytes never sit in RAM. ZIP64 records are added when the archive passes 4 GiB or 65,535 files.
 */
export async function buildLargeZipBlob(entries, { signal, onProgress } = {}) {
  const sizeOf = (d) => d.size ?? d.length;
  const total = entries.reduce((a, e) => a + sizeOf(e.data), 0);
  const parts = [];
  const central = [];
  let offset = 0;
  let centralSize = 0;
  let done = 0;
  for (const { name, data } of entries) {
    let c = 0xffffffff;
    const add = (bytes) => {
      for (let i = 0; i < bytes.length; i += 1) c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
      done += bytes.length;
      if (onProgress) onProgress({ done, total, name });
    };
    if (signal?.aborted) throw new DOMException("ZIP export cancelled", "AbortError");
    if (data instanceof Blob) {
      const reader = data.stream().getReader();
      for (;;) {
        const { done: end, value } = await reader.read();
        if (end) break;
        if (signal?.aborted) throw new DOMException("ZIP export cancelled", "AbortError");
        add(value);
      }
    } else {
      add(data);
    }
    const sum = (c ^ 0xffffffff) >>> 0;
    const size = sizeOf(data);
    if (size > 0xfffffffe) throw new RangeError(`${name} is larger than 4 GB and does not fit on a FAT32 SD card.`);
    const nameBytes = encoder.encode(name.replace(/^\/+/, ""));
    const { dosTime, dosDate } = dosTimeDate(data.lastModified ? new Date(data.lastModified) : undefined);
    const far = offset >= 0xffffffff;
    const common = (v, at) => {
      v.setUint16(at, far ? 45 : 20, true); // version needed
      v.setUint16(at + 2, 0x0800, true); // UTF-8 flag
      v.setUint16(at + 4, 0, true); // STORE
      v.setUint16(at + 6, dosTime, true);
      v.setUint16(at + 8, dosDate, true);
      v.setUint32(at + 10, sum, true);
      v.setUint32(at + 14, size, true);
      v.setUint32(at + 18, size, true);
      v.setUint16(at + 22, nameBytes.length, true);
    };
    const lh = new Uint8Array(30 + nameBytes.length);
    const lv = new DataView(lh.buffer);
    lv.setUint32(0, 0x04034b50, true);
    common(lv, 4);
    lh.set(nameBytes, 30);
    parts.push(lh, data);

    const ch = new Uint8Array(46 + nameBytes.length + (far ? 12 : 0));
    const cv = new DataView(ch.buffer);
    cv.setUint32(0, 0x02014b50, true);
    cv.setUint16(4, far ? 45 : 20, true); // version made by
    common(cv, 6);
    cv.setUint16(30, far ? 12 : 0, true); // extra field length
    cv.setUint32(42, far ? 0xffffffff : offset, true);
    ch.set(nameBytes, 46);
    if (far) {
      const x = 46 + nameBytes.length;
      cv.setUint16(x, 0x0001, true); // ZIP64 extra field: the local header's offset
      cv.setUint16(x + 2, 8, true);
      cv.setBigUint64(x + 4, BigInt(offset), true);
    }
    central.push(ch);
    offset += lh.length + size;
    centralSize += ch.length;
  }
  const n = entries.length;
  const zip64 = offset + centralSize >= 0xffffffff || n >= 0xffff;
  const tail = new Uint8Array((zip64 ? 56 + 20 : 0) + 22);
  const tv = new DataView(tail.buffer);
  let p = 0;
  if (zip64) {
    tv.setUint32(0, 0x06064b50, true); // ZIP64 end of central directory record
    tv.setBigUint64(4, 44n, true);
    tv.setUint16(12, 45, true);
    tv.setUint16(14, 45, true);
    tv.setBigUint64(24, BigInt(n), true);
    tv.setBigUint64(32, BigInt(n), true);
    tv.setBigUint64(40, BigInt(centralSize), true);
    tv.setBigUint64(48, BigInt(offset), true);
    tv.setUint32(56, 0x07064b50, true); // ... and its locator
    tv.setBigUint64(64, BigInt(offset + centralSize), true);
    tv.setUint32(72, 1, true);
    p = 76;
  }
  tv.setUint32(p, 0x06054b50, true);
  tv.setUint16(p + 8, Math.min(n, 0xffff), true);
  tv.setUint16(p + 10, Math.min(n, 0xffff), true);
  tv.setUint32(p + 12, Math.min(centralSize, 0xffffffff), true);
  tv.setUint32(p + 16, Math.min(offset, 0xffffffff), true);
  return new Blob([...parts, ...central, tail], { type: "application/zip" });
}
