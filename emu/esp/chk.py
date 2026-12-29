# проверка файла записи на образе карты
import struct,sys,subprocess,os
import numpy as np
def sig(k):
    p=k%4000; v=np.where(p<2000,700+p*3//4,2200-(p-2000)*3//4)
    m=(k//857143)%5==4; v=np.where(m,2048+np.trunc((v-1450)/8).astype(np.int64),v)
    return np.where((k//3000000>0)&(k%3000000<40),3900,v)
def files():
    OFF=int.from_bytes(open('card.img','rb').read(512)[454:458],'little')*512
    os.system('rm -rf /tmp/s2/x; mkdir -p /tmp/s2/x; mcopy -n -i card.img@@%d "::REC*" /tmp/s2/x/'%OFF)
    return sorted(os.listdir('x'))
def chk(fn):
    b=open('x/'+fn,'rb').read(); h=struct.unpack('<128I',b[:512]); mg,ver,id_,st,mode,div2,info,ofs,vpos,t0,n,lost,nm,nch,tn,tk,lo,hi,no,ng=h[:20]
    print(fn,'размер',len(b),'сост',st,'режим',mode,'кусков',n,'потери',lost,'меток',nm,struct.unpack('<%dI'%nm,b[512:512+nm*4])[:5],'перекл',[(a,hex(c)) for a,c in struct.iter_unpack('<II',b[2560:2560+nch*8])],'инфо',hex(info),'пропало',[(a//2048,c//2048) for a,c in struct.iter_unpack('<II',b[3072:3072+ng*8])],'табл',tn,'x',tk,'размах',lo,hi)
    fc=lambda d:2+d//992*1025+d%992//31*32+d%992%31
    A=np.frombuffer(b,np.uint8); D=np.concatenate([A[fc(d)*8192:fc(d)*8192+8192] for d in range(n)])
    miss=np.zeros(n*4,bool)
    # обзор по 64
    bad=0
    for s in range((n+30)//31):
        t=(2+s//32*1025+s%32*32+31)*8192; q=struct.unpack('<8I',b[t:t+32])
        c=min(31,n-s*31); assert q[0]==0x4C494154 and q[1]==id_ and q[2]==s and q[3]==c,(s,q)
        o=A[t+256:t+8192].reshape(-1,2); d=D[s*31*8192:(s*31+c)*8192].reshape(-1,64)
        nd=(o[:c*128,0]==255)&(o[:c*128,1]==0); miss[s*124:s*124+c*4]|=nd.reshape(-1,32).all(1)
        ok=nd|((d.min(1)==o[:c*128,0])&(d.max(1)==o[:c*128,1])); bad+=(~ok).sum()
        assert (o[c*128:]==[255,0]).all()
    g=n//992
    for i in range(g):
        o=A[(2+i*1025+1024)*8192:][:3968].reshape(-1,2); d=D[i*992*8192:(i+1)*992*8192].reshape(-1,4096); nn=np.repeat(miss,1)[i*3968:(i+1)*3968].reshape(-1,2).any(1)
        bad+=(~(nn|((d.min(1)==o[:,0])&(d.max(1)==o[:,1])))).sum()
    T=A[8192:8192+tn*2].reshape(-1,2); w=tk*4096
    for i in range(tn):
        d=D[i*w:(i+1)*w]; mm=miss[i*w//2048:(i+1)*w//2048]
        if len(d) and not mm.any(): bad+=not(d.min()==T[i,0] and d.max()==T[i,1])
    print('  обзоры: ошибок',bad,' нет данных посылок',miss.sum(),' таблица покрывает',tn*tk*4096>=n*8192, (tn-1)*tk*4096<n*8192)
    if mode==0: e=(sig(np.arange(n*8192))>>4)
    elif mode==1: e=(sig(np.arange(n*8192*8)).reshape(-1,8).sum(1)>>7)
    else:
        k=sig(np.arange(n*4096*171)).reshape(-1,171)>>4; e=np.stack([k.min(1),k.max(1)],1).reshape(-1)
    x=(D!=e).reshape(-1,2048).any(1)&~miss; print('  данные: посылок не совпало',x.sum(),'из',len(x), 'первая',np.argmax(x) if x.any() else '')
if __name__=='__main__':
    for f in files(): chk(f)
    OFF=int.from_bytes(open('card.img','rb').read(512)[454:458],'little')
    os.system("dd if=card.img of=part.img bs=512 skip=%d conv=sparse status=none; fsck.fat -n part.img | tail -6; rm part.img"%OFF)
