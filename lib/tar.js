// Minimal pure-JS POSIX ustar TAR reader + DecompressionStream("gzip") helper.
// Zero dependencies, works in modern browsers and Node.js 18+.

export async function gunzip(bytes) {
  if (typeof DecompressionStream !== "undefined") {
    const ds = new DecompressionStream("gzip");
    const stream = new Blob([bytes]).stream().pipeThrough(ds);
    return new Uint8Array(await new Response(stream).arrayBuffer());
  }
  throw new Error("DecompressionStream('gzip') is required to unpack toolchain archives.");
}

/**
 * Parses a POSIX tar archive (Uint8Array) into [{ name, data: Uint8Array }].
 */
export function extractTar(tarBytes) {
  const dec = new TextDecoder("utf-8");
  const out = [];
  let pos = 0;
  const len = tarBytes.length;

  while (pos + 512 <= len) {
    // End of archive: two zero blocks
    let allZero = true;
    for (let i = 0; i < 512; i += 1) {
      if (tarBytes[pos + i] !== 0) {
        allZero = false;
        break;
      }
    }
    if (allZero) break;

    const readStr = (off, max) => {
      let end = off;
      while (end < off + max && tarBytes[end] !== 0) end += 1;
      return dec.decode(tarBytes.subarray(off, end));
    };

    let name = readStr(pos, 100);
    const prefix = readStr(pos + 345, 155);
    if (prefix) name = `${prefix}/${name}`;
    name = name.replace(/^\.\//, "");

    const sizeStr = readStr(pos + 124, 12).trim();
    const size = sizeStr ? parseInt(sizeStr, 8) : 0;
    const typeFlag = tarBytes[pos + 156];

    pos += 512;
    const dataEnd = pos + size;
    if (dataEnd > len) break;

    // Regular file ('0' or '\0')
    if (typeFlag === 0 || typeFlag === 48) {
      out.push({ name, data: tarBytes.slice(pos, dataEnd) });
    }
    pos += Math.ceil(size / 512) * 512;
  }
  return out;
}
