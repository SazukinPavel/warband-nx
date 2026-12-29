#!/usr/bin/env python3
"""btprof.py <bt.bin> <exe> <syms.txt> [min %]: WN_SAMPLE_BT stacks of the main thread: inclusive and own time by function,
and the call tree of functions above the minimum share."""
import bisect, collections, struct, subprocess, sys
d = open(sys.argv[1], 'rb').read(); exe = sys.argv[2]; mn = float(sys.argv[4]) if len(sys.argv) > 4 else 1.5
sy = sorted((int(p[0], 16), p[2]) for p in (l.split() for l in subprocess.run(['nm', '--defined-only', exe], capture_output=True, text=True).stdout.splitlines()) if len(p) == 3 and p[1] in 'tTwW')
A = [x[0] for x in sy]; nm = {}
raw = [l.split(None, 2) for l in open(sys.argv[3])]
dem = subprocess.run(['c++filt'], input='\n'.join(r[2].strip() for r in raw), capture_output=True, text=True).stdout.split('\n')
for r, n in zip(raw, dem): nm['%x' % int(r[0], 16)] = n[:70]
def name(v):
    i = bisect.bisect_right(A, v) - 1
    if i < 0 or v > A[-1] + 200000: return None
    n = sy[i][1]
    for a in ('__wrap_', '_body', '.cold'): n = n.replace(a, '')
    if n[:2] in ('f_', 'i_'): return nm.get(n[2:], n)
    return n
inc = collections.Counter(); own = collections.Counter(); tree = collections.Counter(); N = len(d) // 256
for k in range(N):
    w = struct.unpack_from('<32Q', d, k * 256); st = []
    for j, v in enumerate(w):
        if j and not v: break
        n = name(v - (1 if j else 0)) if v < 1 << 40 else 'lib'
        if n and (not st or st[-1] != n): st.append(n)
    own[st[0] if st else '?'] += 1
    for n in set(st): inc[n] += 1
    r = st[::-1]
    for i in range(1, len(r) + 1): tree[tuple(r[:i])] += 1
print(N, 'samples'); print('== inclusive')
for n, c in inc.most_common(70): print('%5.1f%% own %4.1f%%  %s' % (100 * c / N, 100 * own[n] / N, n))
print('== tree')
def show(t, ind):
    for c, u in sorted(((c, u) for u, c in tree.items() if len(u) == len(t) + 1 and u[:len(t)] == t), reverse=True):
        if 100 * c / N >= mn: print('%5.1f%% %s%s' % (100 * c / N, '  ' * ind, u[-1])); show(u, ind + 1)
show((), 0)
