#!/usr/bin/env python3
"""scenetick.py <gen dir>: rglScene::tick (0xe02f40) walks lists of pointers to entities and particle systems, each one
elsewhere in memory; the next ones are fetched ahead (runtime/wn_native_sort.c wn_ent_ahead, wn_ps_ahead). Inserts the
calls at the heads of its loops; run after every lifter run, a second run changes nothing."""
import os, sys
gen = sys.argv[1]
for f in sorted(os.listdir(gen)):
    if f.startswith(('fn_', 'fx_')):
        s = open(os.path.join(gen, f), errors='replace').read()
        if '\nL_e03770:;' in s: break
else: sys.exit('rglScene::tick not found')
if 'wn_ps_ahead' in s: sys.exit('scenetick: already in ' + f)
l = s.split('\n')
for lab, call in (('L_e03770:', 'wn_ps_ahead(rbx, LD64((r12 + 0x3d8ull)))'), ('L_e03270:', 'wn_ent_ahead(rbx, LD64((r12 + 0xe8ull)))'),
                  ('L_e032a0:', 'wn_ent_ahead(rbx, LD64((r12 + 0xe8ull)))'), ('L_e031d4:', 'wn_ent_ahead(rbp, LD64((r12 + 0x100ull)))')):
    i = next(k for k, x in enumerate(l) if x.startswith(lab))
    if 'WN_LOOPHEAD' in l[i + 1]: i += 1
    l.insert(i + 1, '  { extern void %s(uint64_t, uint64_t); %s; }' % (call.split('(')[0], call))
open(os.path.join(gen, f), 'w').write('\n'.join(l))
print('scenetick: calls inserted into', f)
