#!/usr/bin/env python3
"""nxmodpack.py <mod folder> [out file]: mod.pack, one file with the mod's Resource/*.brf, Textures/*.dds and Sounds
(zstd, the "WNPZ" format of tools/nxpackz.py), for a faster start on the console (runtime/nx/wn_nx_pack.c). It goes into
the mod's folder on the card, /switch/warband/Modules/<folder>/mod.pack, next to the loose files, which stay (the game
lists them). <mod folder>'s name must be the folder's name on the card, or give it: --name <folder>.
The files are laid out as the game opens them: the resources in module.ini's order, the textures by name, the sounds
in sounds.txt's order. The entry ":module.ini" (its size only) ties the pack to this version of the mod."""
import ctypes, ctypes.util, os, re, struct, sys
from concurrent.futures import ThreadPoolExecutor
args = sys.argv[1:]
name = None
if '--name' in args:
    i = args.index('--name'); name = args[i + 1]; del args[i:i + 2]
mod = args[0].rstrip('/'); name = name or os.path.basename(mod); out = args[1] if len(args) > 1 else os.path.join(mod, 'mod.pack')
FRAME, LEVEL = 128 * 1024, 15
z = ctypes.CDLL(ctypes.util.find_library('zstd') or 'libzstd.so.1')
z.ZSTD_compressBound.restype = z.ZSTD_compress.restype = z.ZSTD_decompress.restype = ctypes.c_size_t
z.ZSTD_compressBound.argtypes = [ctypes.c_size_t]
z.ZSTD_compress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
z.ZSTD_decompress.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t]
z.ZSTD_isError.restype = ctypes.c_uint; z.ZSTD_isError.argtypes = [ctypes.c_size_t]


def sub(want):      # a folder whatever its case
    return next((d for d in sorted(os.listdir(mod)) if d.lower() == want and os.path.isdir(os.path.join(mod, d))), None)


def files(folder, exts):
    d = sub(folder)
    return [d + '/' + f for f in sorted(os.listdir(os.path.join(mod, d)), key=str.lower)
            if f.lower().endswith(exts) and os.path.isfile(os.path.join(mod, d, f))] if d else []


def ordered(names, order):      # the names in the order of a list of base names, the rest after them
    pos = {}
    for i, o in enumerate(order): pos.setdefault(o.lower(), i)
    return sorted(names, key=lambda n: (pos.get(n.split('/', 1)[1].lower(), len(pos)), n.lower()))


ini = open(os.path.join(mod, 'module.ini'), errors='replace').read()
res = ordered(files('resource', ('.brf',)), [m + '.brf' for m in re.findall(r'^\s*load_mod(?:ule)?_res\w*\s*=\s*([^\s#]+)', ini, re.M)])
st = os.path.join(mod, 'sounds.txt')
snd = ordered(files('sounds', ('.ogg', '.wav', '.flac', '.mp3')), re.findall(r'^\s*(\S+\.\w{3,4})\s+\d+', open(st, errors='replace').read(), re.M) if os.path.exists(st) else [])
names = res + files('textures', ('.dds',)) + snd
seen, uniq = set(), []
for n in names:
    k = ('modules/%s/%s' % (name, n)).lower()
    if k in seen or not k.isascii() or len(k) > 190: continue
    seen.add(k); uniq.append((k.encode(), os.path.join(mod, n)))


def pack(e):
    raw = open(e[1], 'rb').read()
    c = b''
    for o in range(0, len(raw), FRAME):
        piece = raw[o:o + FRAME]; cap = z.ZSTD_compressBound(len(piece)); buf = ctypes.create_string_buffer(cap)
        n = z.ZSTD_compress(buf, cap, piece, len(piece), LEVEL); assert not z.ZSTD_isError(n); c += buf.raw[:n]
    if not raw or len(c) >= len(raw) * 0.95: return len(raw), raw
    buf = ctypes.create_string_buffer(len(raw)); n = z.ZSTD_decompress(buf, len(raw), c, len(c)); assert n == len(raw) and buf.raw == raw
    return len(raw), c


key_ini = b':module.ini'
end = 12 + sum(14 + len(k) for k, _ in uniq) + 14 + len(key_ini)
table, off, total = struct.pack('<IIIH', 0, os.path.getsize(os.path.join(mod, 'module.ini')), 0, len(key_ini)) + key_ini, end, 0
with open(out + '.tmp', 'wb') as f:
    f.seek(end)
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        for i in range(0, len(uniq), 64):       # a few at a time: big mods do not fit in memory at once
            for (k, _), (size, blob) in zip(uniq[i:i + 64], ex.map(pack, uniq[i:i + 64])):
                table += struct.pack('<IIIH', off, size, len(blob), len(k)) + k; f.write(blob); off += len(blob); total += size
                assert off < 1 << 32, 'bigger than 4 GB'
    assert 12 + len(table) == end
    f.seek(0); f.write(b'WNPZ' + struct.pack('<II', len(uniq) + 1, end) + table)
os.replace(out + '.tmp', out)
print('%s: %d files, %d MB -> %d MB' % (out, len(uniq), total >> 20, off >> 20))
