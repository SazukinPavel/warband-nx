#!/usr/bin/env python3
"""sforward.py <gen dir> <function address>...: numbers stored one by one into the stack frame and read back in pairs.
The game copies matrices that way (movss, movss, mov rax): the A57 cannot forward two stores to one load, the load waits
until both have left the store buffer (1.3% of the logic thread in rglStrategic_entity::render alone, 12-29). In these
functions such a load (fr_ + K) takes the values straight from the variables that were stored: WN_SF64 (runtime/wn_rt_sf.h,
which on the host can also do the load and compare: WN_SF_CHECK). Only within straight code: a label, a call or a store with
an unknown place in the frame forgets what was stored. A second run changes nothing. Run after every lifter run."""
import os, re, sys
gen, want = sys.argv[1], sys.argv[2:]
ST = re.compile(r'^(\s*)(?:\{ )?ST(32|64)\(\(\(uint64_t\)\(uintptr_t\)\(fr_ \+ (\d+)\)\), (.*)\);( \})?$')
LD = re.compile(r'LD64\(\(\(uint64_t\)\(uintptr_t\)\(fr_ \+ (\d+)\)\)\)')
total = 0
for f in sorted(os.listdir(gen)):
    if not f.startswith(('fn_', 'fx_')): continue
    p = os.path.join(gen, f)
    s = open(p, errors='replace').read()
    ch = False
    for a in want:
        m = re.search(r'^WN_FN [^\n]*WN_BODY\(f_%s\)\([^\n]*\{\n' % a, s, re.M)
        if not m: continue
        e = s.index('\n}\n', m.end())
        body = s[m.end():e]
        if 'WN_SF64' in body: print(a, 'done before'); continue
        out, known, used, n = [], {}, set(), 0
        for l in body.split('\n'):
            t = l.strip()
            if t.startswith('/*') or not t: out.append(l); continue
            if re.match(r'L_[0-9a-f]+:', t) or 'goto' in t or re.search(r'\b(f|i)_[0-9a-f]+\(|wn_ucall|wn_u?call|\bWN_LOOPHEAD', t): known = {}; out.append(l); continue
            def rep(q):
                global total
                k = int(q.group(1))
                if k in known and k + 4 in known and (known[k] == 32 or known[k + 4] == 32):
                    nonlocal_n[0] += 1
                    used.update((k, k + 4))
                    return 'WN_SF64(((uint64_t)(uintptr_t)(fr_ + %d)), sf_%d, sf_%d)' % (k, k, k + 4)
                return q.group(0)
            nonlocal_n = [0]
            l2 = LD.sub(rep, l); n += nonlocal_n[0]
            q = ST.match(l2)
            if q:
                ind, w, k, v = q.group(1), int(q.group(2)), int(q.group(3)), q.group(4)
                for z in list(known):
                    if z < k + w // 8 and z + 4 > k: del known[z]
                if w == 32: l2 = '%s{ sf_%d = (uint32_t)(%s); ST32(((uint64_t)(uintptr_t)(fr_ + %d)), sf_%d); }' % (ind, k, v, k, k); known[k] = 32; used.add(k)
                else: l2 = '%s{ uint64_t sv_ = (uint64_t)(%s); sf_%d = (uint32_t)sv_; sf_%d = (uint32_t)(sv_ >> 32); ST64(((uint64_t)(uintptr_t)(fr_ + %d)), sv_); }' % (ind, v, k, k + 4, k); known[k] = known[k + 4] = 64; used.update((k, k + 4))
            elif 'fr_' in l2 and re.search(r'\bST\w*\(', l2): known = {}
            out.append(l2)
        decl = '  uint32_t ' + ', '.join('sf_%d = 0' % k for k in sorted(used)) + ';\n' if used else ''
        s = s[:m.end()] + decl + '\n'.join(out) + s[e:]
        ch = True; total += n
        print(a, f, n, 'loads')
    if ch:
        if '#include "wn_rt_sf.h"' not in s: s = '#include "wn_rt_sf.h"\n' + s
        open(p, 'w').write(s)
print(total, 'loads forwarded')
