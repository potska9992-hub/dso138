import numpy as np,struct,sys
from chk import *
f=files()[0];b=open('x/'+f,'rb').read();h=struct.unpack('<20I',b[:80]);n=h[10];nm=h[12];tk=h[15]
m=struct.unpack('<%dI'%nm,b[512:512+nm*4]);print('меток',nm,[('сама' if x&1 else 'рука',x&~1) for x in m])
A=np.frombuffer(b,np.uint8);fc=lambda d:2+d//992*1025+d%992//31*32+d%992%31
D=np.concatenate([A[fc(d)*8192:fc(d)*8192+8192] for d in range(n)]);N=len(D);bad=0;cnt=0
for l in open('sim.log'):
    if not l.startswith('VDUMP'): continue
    _,p,s,tb,x,fl,fx=l.split();p=int(p);s=int(s);c=bytes.fromhex(x);bpc=s//300;w=tk*4096 if bpc>=tk*4096 else 4096 if bpc>=4096 else 64 if bpc>=64 else 2 if h[4]==2 else 1;e=0
    for i in range(300):
        a=p+s*i//300;q=p+s*(i+1)//300;q=max(q,a+1);q=min(q,N)
        L,H=c[2*i],c[2*i+1]
        if a>=N: e+=not L>H;continue
        if w==1 and s<600:
            f0=p+s*i/300;f1=p+s*(i+1)/300;v=[np.interp(z,np.arange(max(0,int(p)-1),min(N,int(p+s)+3)),D[max(0,int(p)-1):min(N,int(p+s)+3)]) for z in(f0,f1)];e+=abs(L-min(v))>1.1 or abs(H-max(v))>1.1;continue
        a=a//w*w;q=min(N,-(-q//w)*w);d=D[a:q];e+=not(d.min()==L and d.max()==H)
    if int(fl):
        d2=h[5];U=[0,10,50,200,500,1000,5000][int(fl)];W=max(int(U*12/(7*d2)),s//300,1);W=max(W,2) if h[4]==2 else W
        cs=globals().setdefault('CS',np.concatenate([[0],np.cumsum(D.astype(np.int64))]));fe=0
        for i in range(300):
            v=int(fx[4*i:4*i+4],16);a=int((p+s*(2*i+1)/300-W/2)) if 0 else (2*p+0)//2
            t=s*(2*i+1)//300-W;a=p+(t//2 if t>=0 else -((-t)//2))
            if h[4]==2:a&=~1
            a0,b0=max(a,0),min(a+W,N)
            if b0<=a0 or v==65535: fe+=v!=65535;continue
            fe+=abs((cs[b0]-cs[a0])*64/(b0-a0)-v)>1
        print('фильтр',U,'мкс окно',W,'ширина',s,'ошибок',fe);bad+=fe
    cnt+=1;bad+=e;print('окно p=%d ширина=%d tb=%s уровень=%d ошибок %d'%(p,s,tb,w,e)) if e or cnt<4 else 0
print('окон',cnt,'ошибок',bad)
