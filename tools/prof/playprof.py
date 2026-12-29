#!/usr/bin/env python3
"""playprof.py <play_X.txt> <play_X.bin> <warband.elf> [inclusive %]: the journal of a session (runtime/nx/wn_nx_playlog.c):
seconds by fps, what the slow battle seconds have in common, and the logic and render threads' time by function in the slow
seconds (< 30 fps, in battle) beside the good ones."""
import sys,struct,subprocess,bisect,collections,os
rows={}
for l in open(sys.argv[1],errors='replace'):
    if l[0]=='#': continue
    p=[x.strip() for x in l.split('|')]
    if len(p)<5: continue
    try:
        t=float(p[0]); fps=float(p[1].split(' ')[0]); w=float(p[1].split(',')[1]); c=[float(x) for x in p[2].split()]
        b=[int(x) for x in p[3].replace(',',' ').split()] if p[3]!='-' else None
        rows[int(t)]=(t,fps,w,c,b,p)
    except ValueError: pass
B=[r for r in rows.values() if r[4]]; print('%d s, %d in battles, %d of them under 30 fps, %d under 25'%(len(rows),len(B),sum(r[1]<30 for r in B),sum(r[1]<25 for r in B)))
for a,z in ((0,20),(20,25),(25,30),(30,40),(40,99)):
    q=[r for r in B if a<=r[1]<z]
    if q: m=lambda f:sum(map(f,q))/len(q); print('%d-%d fps: %5d s; logic %.1f render %.1f others %.1f ms; alive %.0f near %.0f dead %.0f riders %.0f; worst %.0f ms'%(a,z,len(q),m(lambda r:r[3][0]),m(lambda r:r[3][1]),m(lambda r:r[3][2]),m(lambda r:r[4][1]),m(lambda r:r[4][2]),m(lambda r:r[4][3]),m(lambda r:r[4][6]),m(lambda r:r[2])))
d=open(sys.argv[2],'rb').read(); mg,anchor=struct.unpack_from('<QQ',d,0); W=struct.unpack_from('<%dI'%((len(d)-16)//4),d,16)
sy=sorted((int(a,16),n) for a,t,n in (l.split() for l in subprocess.run(['nm',sys.argv[3]],capture_output=True,text=True).stdout.splitlines() if len(l.split())==3) if t in 'tTwW')
A=[a for a,_ in sy]; an=dict((n,a) for a,n in sy)['wnx_sample_begin']; nm={}
for l in subprocess.run(['nm','-DC',os.path.expanduser('~/warband_linux/mb_warband_linux')],capture_output=True,text=True).stdout.splitlines():
    p=l.split(' ',2)
    if len(p)==3 and p[0]: nm['f_%x'%int(p[0],16)]=p[2][:60]
memo={}
def f(v):
    if v not in memo:
        x=(v-(1<<32) if v>>31 else v)*4+an; i=bisect.bisect_right(A,x)-1; s=(sy[i][1] if i>=0 else '?').split('.')[0].replace('_body','').replace('__wrap_',''); memo[v]=s+' '+nm.get(s,'')
    return memo[v]
C=collections.defaultdict(collections.Counter); N=collections.Counter(); i=0
while i+2<=len(W):
    ms,h=W[i],W[i+1]; n=h&255
    if n>13 or i+2+n>len(W): break
    r=rows.get(ms//1000+1) or rows.get(ms//1000)
    if r and r[4]:
        k=(h>>8,r[1]<30); N[k]+=1
        for x in set(f(v) for v in W[i+2:i+2+n]): C[k][x]+=1
    i+=2+n
mn=float(sys.argv[4]) if len(sys.argv)>4 else 2
for th in sorted(set(k[0] for k in N)):
    s,g=(th,True),(th,False); print('== thread %d: %d samples slow, %d good; inclusive %% slow / good'%(th,N[s],N[g]))
    for x,c in C[s].most_common(70):
        if N[s] and 100*c/N[s]>=mn: print('%6.1f %6.1f  %s'%(100*c/N[s],100*C[g][x]/N[g] if N[g] else 0,x[:80]))
