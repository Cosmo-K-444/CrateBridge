// Minimal PKZIP reader built on standard Web Compression Streams + CRC-32 (MIT).
// Zero external dependencies; designed for CrateBridge browser installer bundles.

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) {
      c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    }
    t[i] = c >>> 0;
  }
  return t;
})();

export function crc32(bytes) {
  let c = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) {
    c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
  }
  return (c ^ 0xffffffff) >>> 0;
}

async function inflateRaw(compressed) {
  if (typeof DecompressionStream !== 'function') {
    throw new Error('Browser lacks DecompressionStream(deflate-raw)');
  }
  const ds = new DecompressionStream('deflate-raw');
  const stream = new Blob([compressed]).stream().pipeThrough(ds);
  const buf = await new Response(stream).arrayBuffer();
  return new Uint8Array(buf);
}

export async function unzipArchive(zipBytes) {
  const data = zipBytes instanceof Uint8Array ? zipBytes : new Uint8Array(zipBytes);
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const td = new TextDecoder();

  // Locate End of Central Directory (0x06054b50) near tail of buffer.
  const minOff = Math.max(0, data.length - 65557);
  let eocd = -1;
  for (let i = data.length - 22; i >= minOff; i--) {
    if (view.getUint32(i, true) === 0x06054b50) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0) {
    throw new Error('Invalid ZIP archive: EOCD not found');
  }

  const totalEntries = view.getUint16(eocd + 10, true);
  const cdOffset = view.getUint32(eocd + 16, true);
  if (cdOffset >= data.length) {
    throw new Error('Invalid ZIP central directory offset');
  }

  const files = {};
  let ptr = cdOffset;
  for (let n = 0; n < totalEntries; n++) {
    if (ptr + 46 > data.length || view.getUint32(ptr, true) !== 0x02014b50) {
      throw new Error('Corrupt ZIP central directory header');
    }
    const method = view.getUint16(ptr + 10, true);
    const expectCrc = view.getUint32(ptr + 16, true) >>> 0;
    const compSize = view.getUint32(ptr + 20, true);
    const uncompSize = view.getUint32(ptr + 24, true);
    const nameLen = view.getUint16(ptr + 28, true);
    const extraLen = view.getUint16(ptr + 30, true);
    const commentLen = view.getUint16(ptr + 32, true);
    const lfhOffset = view.getUint32(ptr + 42, true);

    const rawName = td.decode(data.subarray(ptr + 46, ptr + 46 + nameLen));
    ptr += 46 + nameLen + extraLen + commentLen;

    const cleanName = rawName.replace(/\\/g, '/').replace(/^\/+/, '');
    if (!cleanName || cleanName.endsWith('/') || cleanName.split('/').includes('..')) {
      continue;
    }

    if (lfhOffset + 30 > data.length || view.getUint32(lfhOffset, true) !== 0x04034b50) {
      throw new Error(`Corrupt local header for ${cleanName}`);
    }
    const lfhNameLen = view.getUint16(lfhOffset + 26, true);
    const lfhExtraLen = view.getUint16(lfhOffset + 28, true);
    const dataStart = lfhOffset + 30 + lfhNameLen + lfhExtraLen;
    if (dataStart + compSize > data.length) {
      throw new Error(`Truncated ZIP entry: ${cleanName}`);
    }

    const slice = data.subarray(dataStart, dataStart + compSize);
    let out;
    if (method === 0) {
      out = new Uint8Array(slice);
    } else if (method === 8) {
      out = await inflateRaw(slice);
    } else {
      throw new Error(`Unsupported ZIP compression method ${method} for ${cleanName}`);
    }

    if (out.length !== uncompSize) {
      throw new Error(`Size mismatch extracting ${cleanName}`);
    }
    if (crc32(out) !== expectCrc) {
      throw new Error(`CRC-32 mismatch extracting ${cleanName}`);
    }
    files[cleanName] = out;
  }

  return files;
}
