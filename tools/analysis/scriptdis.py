import sys
t=open('scripts.txt').read().split('\n'); n=int(t[1]); names=[t[2+2*i].split()[0] for i in range(n)]
tag={1:'reg',2:'g',5:'trp',6:'fac',8:'pt',9:'p',10:'scn',12:'mnu',0x11:'L',13:'script',22:'str',3:'str',4:'itm',19:'pos'}
gv=[l.strip() for l in open('variables.txt')] if __import__('os').path.exists('variables.txt') else []
def v(x):
    if x<0: return str(x)
    k=x>>56; a=x&0xffffffffffffff
    if k==0: return str(a)
    if k==13: return 'SCRIPT:'+names[a]
    if k==2: return '$'+(gv[a] if a<len(gv) else str(a))
    return '%s%d'%(tag.get(k,'t%d_'%k),a)
def prog(nm):
    i=names.index(nm); w=t[3+2*i].split(); w=w[1:] if False else w
    k=int(w[0]); p=1; r=[]
    if w[0].startswith('-'): k=int(w[1]); p=2
    for j in range(k):
        op=int(w[p]); c=int(w[p+1]); r.append((op,[int(x) for x in w[p+2:p+2+c]])); p+=2+c
    return r
if __name__=='__main__':
    for nm in sys.argv[1:]:
        print('=====',nm); d=0
        for j,(op,a) in enumerate(prog(nm)):
            b=op&0xfffffff; f=('!' if op>>31&1 else '')+('|' if op>>30&1 else '')
            if b in(3,5): d-=1
            print('%4d %s%s%d %s'%(j,'  '*d,f,b,' '.join(v(x) for x in a)))
            if b in(4,5,6,7,11,12,10): d+=1
