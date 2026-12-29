#!/usr/bin/env python3
"""skelahead.py <gen dir>: rglSkeleton::setup_frames_dynamic (0xe1a930) goes through a soldier's bones, 584 bytes each, and for
each through the times of the animation's keys, a list per bone (0x38 apart): 5 MB a frame in a battle of 300, each piece
waited for in turn (a third of its time on the console, 12-29). The bone after the next one and the next key list are fetched
ahead. Run after every lifter run, a second run changes nothing."""
import os, re, sys
gen = sys.argv[1]
for f in sorted(os.listdir(gen)):
    if f.startswith(('fn_', 'fx_')):
        s = open(os.path.join(gen, f), errors='replace').read()
        if '/* e1aa4a: lea rdx, [rcx + rax] */' in s: break
else: sys.exit('setup_frames_dynamic not found')
if 'skelahead' in s: sys.exit('skelahead: already in ' + f)
a = '  /* e1aa4a: lea rdx, [rcx + rax] */\n  rdx = (rcx + rax);\n'
assert s.count(a) == 1
s = s.replace(a, a + '  /* skelahead */ { static const short o_[5] = {0x78, 0xb8, 0x14c, 0x18c, 0x1bc}; for (int k_ = 0; k_ < 5; k_++) __builtin_prefetch((const void *)(uintptr_t)(rdx + 2 * 584 + o_[k_])); }\n')
m = re.search(r'  /\* e1abef: add rax, qword ptr \[r10 \+ 0xb0\] \*/\n(?:.*\n){1,4}?  \}\n', s)
assert m and 'rax = r_' in m.group(0)
s = s[:m.end()] + '  if (rax + 0x70ull <= LD64((r10 + 0xb8ull))) __builtin_prefetch((const void *)(uintptr_t)LD64((rax + 0x40ull)));\n' + s[m.end():]
open(os.path.join(gen, f), 'w').write(s)
print('skelahead: put into', f)
