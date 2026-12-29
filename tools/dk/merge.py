#!/usr/bin/env python3
"""merge.py <out dir> <set>...: one shader set for the deko3d build from several made by glsl2dk.py (the game's first,
then those of mods with their own GLSL); a program in more than one set is taken from the first."""
import os, shutil, struct, sys
only_new = '--only-new' in sys.argv       # just the programs the first set does not have: a mod's own folder,
if only_new: sys.argv.remove('--only-new')  # /switch/warband/Modules/<mod>/dkshaders (merge.py --only-new <out> <game's set> <mod's set>)
out, sets = sys.argv[1], sys.argv[2:]
os.makedirs(out, exist_ok=True)
seen, recs = set(), []
for d in sets:
    b = open(os.path.join(d, 'programs.bin'), 'rb').read()
    n, p, new = struct.unpack_from('<I', b)[0], 4, 0
    for _ in range(n):
        key, size, nu, ns = struct.unpack_from('<QIII', b, p)
        e = p + 20 + nu * 60 + ns * 52
        if key not in seen and all(os.path.exists(os.path.join(d, '%016x.%s.dksh' % (key, s))) for s in ('vsh', 'fsh')):
            seen.add(key); new += 1
            if only_new and d == sets[0]: p = e; continue
            recs.append(b[p:e])
            for s in ('vsh', 'fsh'):
                shutil.copy(os.path.join(d, '%016x.%s.dksh' % (key, s)), out)
        p = e
    print('%s: %d programs, %d new' % (d, n, new))
open(os.path.join(out, 'programs.bin'), 'wb').write(struct.pack('<I', len(recs)) + b''.join(recs))
for f in [] if only_new else os.listdir(sets[0]):      # the cursor's and the self test's shaders
    if f.endswith('.dksh') and not os.path.exists(os.path.join(out, f)):
        shutil.copy(os.path.join(sets[0], f), out)
print('%d programs, %d KB' % (len(recs), sum(os.path.getsize(os.path.join(out, f)) for f in os.listdir(out)) // 1024))
