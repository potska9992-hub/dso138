import subprocess,os,sys,numpy as np
from concurrent.futures import ThreadPoolExecutor
from png import load,rgb
from PIL import Image
K=dict(SEL=1,DEC=2,INC=4,OK=8,SAVE=5,LOAD=3,RESET=6)
def press(k,ms=120,gap=250): return [(0,f'key {K[k]}'),(ms,'key 0'),(gap,'')]
OURS=False
def rep(k,n):
    if OURS and k=='SEL' and n>=3: n+=1   # у нас в круге SEL есть ещё автосет
    return sum((press(k) for _ in range(n)),[])
def tb(n): # из 1ms (18) в n
    d=n-18; return rep('INC' if d>0 else 'DEC',abs(d))
def cases():
    c={}
    def add(n,ev,sig='sine 1000 300 0',wait=1200,pre=(),sw=None): c[n]=(sig,ev,wait,pre)
    names="500s 200s 100s 50s 20s 10s 5s 2s 1s 0.5s 0.2s 0.1s 50ms 20ms 10ms 5ms 2ms 1ms 0.5ms 0.2ms 0.1ms 50us 20us 10us".split()
    rate=[.05,.125,.25,.5,1.25,2.5,5,12.5,25,50,125,250,500,1250,2500,5000,12500,25000,50000,125000,250000,500000,500000,500000]
    for i in range(14,25): add(f'tb{i:02d}_{names[i-1]}',tb(i)+press('OK'),f'sine {rate[i-1]/23.7} 300 40',wait=max(1500,3300*1000/rate[i-1]))
    for i in range(9,14): add(f'tb{i:02d}_{names[i-1]}',tb(i)+press('OK')+press('OK',120,0)+[(0,'freeze 700')],f'sine {rate[i-1]/53.7} 300 40',wait=750*1000/rate[i-1]+500)
    for i in range(1,9): add(f'tb{i:02d}_{names[i-1]}',tb(i),'dc 0 0 100',wait=1500)
    add('sel1',rep('SEL',1));add('sel2',rep('SEL',2));add('sel3',rep('SEL',3));add('sel4',rep('SEL',4));add('sel5',rep('SEL',5));add('sel6',rep('SEL',6))
    add('mode_norm',rep('SEL',1)+rep('INC',1));add('mode_sing',rep('SEL',1)+rep('INC',2));add('norm_notrig',rep('SEL',1)+rep('INC',1),'dc 0 0 -200')
    add('auto_notrig',[],'dc 0 0 -200')
    add('edge',rep('SEL',2)+rep('INC',1));add('lvl_up',rep('SEL',3)+rep('INC',5));add('lvl_dn',rep('SEL',3)+rep('DEC',7))
    add('lvl_hold',rep('SEL',3)+press('INC',1300));add('lvl_mid',rep('SEL',3)+press('OK',1300),'square 777 200 150')
    add('hpos+',rep('SEL',4)+rep('INC',6));add('hpos-',rep('SEL',4)+rep('DEC',6));add('hpos_hold',rep('SEL',4)+press('DEC',1300));add('hpos_ctr',rep('SEL',4)+rep('INC',4)+press('OK',1300))
    add('vpos+',rep('SEL',5)+rep('INC',9));add('vpos_hold',rep('SEL',5)+press('DEC',1300));add('vpos_zero',rep('SEL',5)+press('OK',1300),'sine 1000 250 120')
    for n,s in(('sine','sine 1000 300 40'),('square','square 777 280 -60'),('tri','tri 333.3 350 0'),('dc','dc 0 0 200'),('clip','sine 1000 2500 0'),('slow','sine 47 300 0'),('small','sine 1200 25 0')): add('meas_'+n,press('OK',1300),s)
    add('meas_off',press('OK',1300)+press('OK',1300))
    add('meas_10us',press('OK',1300)+tb(24),'sine 21000 280 0');add('meas_20us',press('OK',1300)+tb(23),'square 9000 280 0');add('meas_50us',press('OK',1300)+tb(22),'tri 9000 280 0')
    add('hold',press('OK'));add('hold_run',rep('OK',2))
    add('saveload',press('SAVE')+[(1500,''),(0,'sig dc 0 0 0'),(800,'')]+press('LOAD')+[(600,'')])
    add('reset',rep('SEL',5)+rep('INC',5)+press('RESET',1200))
    for k,(a,b) in enumerate([(a,b) for a in(0,0x600,0xA00) for b in(0,0x600,0xA00)]): add(f'vs{k}',press('OK',1300),'sine 1000 300 40',pre=(f'sw 2 {a}',f'sw 1 {b}'))
    add('cpl0',[],pre=('sw 3 0',));add('cpl1',[],pre=('sw 3 0x600',))
    return c
def run(fw,name,case,boot,tag,env={}):
    sig,ev,wait,pre=case;f=f'../out/{tag}_{name}'
    L=[f'0 sig {sig}']+[f'0 {p}' for p in pre]+[f'{boot} stat boot']+[f'{m} {e or "nop"}' for m,e in ev]+[f'{wait} stopcap',f'900 snap {f}.raw',f'0 stat {name}']
    open(f+'.txt','w').write('\n'.join(L)+'\n')
    r=subprocess.run(['./emu',fw,f+'.txt'],capture_output=True,text=True,env={**os.environ,'SYNC':'1',**env})
    return r.stdout
def main(sel,fw='../fw/dso138.bin',env={}):
    global OURS
    # 2 мс и медленнее у нас сделаны иначе (минимум и максимум), их с заводской не сравниваем
    pick=lambda:{k:v for k,v in cases().items() if (not sel or any(s in k for s in sel)) and not any(k.startswith(f'tb{i:02d}') for i in range(1,18))}
    C=pick();OURS=True;D=pick();OURS=False;env={'NOQUIRK':'1',**env}
    with ThreadPoolExecutor(2) as ex:
        a={k:ex.submit(run,'../stock.bin',k,v,12000,'F',env) for k,v in C.items() if not os.path.exists(f'../out/F_{k}.raw')}
        b={k:ex.submit(run,fw,k,v,3000,'N',env) for k,v in D.items()}
        for d in(a,b):
            for k,q in d.items():
                o=q.result()
                if 'ERR' in o or 'BAD' in o: print(k,'ОШИБКА',o[-400:])
    bad=0
    for k in C:
        A=load(f'../out/F_{k}.raw');B=load(f'../out/N_{k}.raw');d=A!=B;d[219:,279:]=False;n=int(d.sum())
        if n:
            ys,xs=np.where(d);bad+=1;print(f'{k:16s} отличий {n:6d}  x {xs.min()}-{xs.max()} y {ys.min()}-{ys.max()}')
            Image.fromarray(np.hstack([rgb(A),rgb(B),np.repeat((d*255).astype('u1')[:,:,None],3,2)])).save(f'../out/D_{k}.png')
    print(f'всего {len(C)}, совпали полностью {len(C)-bad}, отличаются {bad}')
if __name__=='__main__': main(sys.argv[1:])
