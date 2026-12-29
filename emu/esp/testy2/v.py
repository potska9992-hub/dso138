import sys,os
sys.path.insert(0,'/home/claude/dso138/emu');os.chdir('/home/claude/dso138/emu')
import cmp as c
from concurrent.futures import ThreadPoolExecutor
import numpy as np
from png import load,rgb
from PIL import Image
c.OURS=True
import re
src=open('cmp.py').read()
def run(fw,name,case,tag):
    import subprocess
    sig,ev,wait,pre=case;f=f'/tmp/cv/out/{tag}_{name}'
    L=[f'0 sig {sig}']+[f'0 {p}' for p in pre]+[f'3000 stat boot']+[f'{m} {e or "nop"}' for m,e in ev]+[f'{wait} stopcap',f'900 snap {f}.raw',f'0 stat {name}']
    open(f+'.txt','w').write('\n'.join(L)+'\n')
    return subprocess.run(['./emu',fw,f+'.txt'],capture_output=True,text=True,env={**os.environ,'SYNC':'1','NOQUIRK':'1'}).stdout
C=c.cases()
sel=sys.argv[1:]
if sel: C={k:v for k,v in C.items() if any(x in k for x in sel)}
C={k:v for k,v in C.items() if not any(k.startswith(f'tb{i:02d}') for i in range(1,11))}
with ThreadPoolExecutor(4) as ex:
    a={k:(ex.submit(run,'../dso138_v1.0.bin',k,v,'A') if not os.path.exists(f'/tmp/cv/out/A_{k}.raw') else None,ex.submit(run,'../fw2/dso2.bin',k,v,'B')) for k,v in C.items()}
    bad=0
    for k,(x,y) in a.items():
        if x: x.result()
        o=y.result()
        if 'ERR' in o or 'BAD' in o: print(k,'ОШИБКА',o[-300:])
        A=load(f'/tmp/cv/out/A_{k}.raw');B=load(f'/tmp/cv/out/B_{k}.raw');d=A!=B;d[0:16,217:239]=False;n=int(d.sum())
        if n: ys,xs=np.where(d);bad+=1;print(f'{k:16s} отличий {n:6d} x {xs.min()}-{xs.max()} y {ys.min()}-{ys.max()}')
print('всего',len(C),'совпали',len(C)-bad)
