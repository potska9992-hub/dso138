from run import *
os.environ['HOLE']='60000'
start('/home/claude/dso138/dso_fw/test.bin'); time.sleep(3)
key(OK); snap('a'); key(OK); snap('b')
for i in range(5): key(DEC)
for i in range(3): key(OK)     # 1 мин
key(DEC); key(OK); snap('c')    # 2 раза
key(DEC); snap('d')
sim('pause=60'); key(OK); time.sleep(20); snap('e'); time.sleep(100)
time.sleep(25); snap('f')
try: sim('crash=1')
except Exception as e: print('упала',type(e).__name__)
time.sleep(5); snap('g'); t=time.time()
while time.time()-t<420:
    time.sleep(5)
    if 'АВТОТЕСТ, ИТОГ' in g('/otchet') if False else False: break
    if os.path.exists('/tmp/s2/stopflag'): break
    if time.time()-t>250: break
snap('h'); key(OK); key(SEL); snap('i')
key(DEC);key(DEC);key(DEC);key(OK);key(OK);time.sleep(1)
r=g('/otchet?f=1'); open('otchet.txt','w').write(r); print(len(r)); print(r[-4800:])
sheet('j.png')
