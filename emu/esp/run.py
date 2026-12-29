import subprocess,time,urllib.request as U,sys,json,os,hashlib
sys.path.insert(0,'/home/claude/dso138/emu')
import png
from PIL import Image
B='http://127.0.0.1:8098'
def g(p): 
    try: return U.urlopen(B+p,timeout=20).read().decode()
    except U.HTTPError as e: return 'ERR '+e.read().decode()
def post(p,d=b''): return U.urlopen(U.Request(B+p,data=d,headers={'X-DSO':'1'}),timeout=60).read().decode()
def sim(q=''): return g('/sim?'+q)
def start(fw,mb=256):
    global P
    os.system('pkill -x esim'); time.sleep(.3)
    P=subprocess.Popen(['./esim',fw,str(mb)],stdout=open('sim.log','w'),stderr=subprocess.STDOUT); time.sleep(1.5)
def stop(): P.kill()
SEL,DEC,INC,OK=1,2,4,8
def key(k,t=.06,w=.35): sim(f'key={k}');time.sleep(t);sim('key=0');time.sleep(w)
shots=[]
def snap(n): sim('snap='+n+'.fb'); shots.append(n+'.fb')
def sheet(o,w=3):
    import numpy as np
    im=[png.rgb(png.load(f)) for f in shots]
    while len(im)%w: im.append(im[0]*0)
    im=[np.pad(x,((3,3),(3,3),(0,0)),constant_values=128) for x in im]
    Image.fromarray(np.vstack([np.hstack(im[i:i+w]) for i in range(0,len(im),w)])).save(o); shots.clear()
