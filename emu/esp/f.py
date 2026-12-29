from run import *
log=lambda n=150:print(open('sim.log').read()[-n:].replace('\n',' | '))
start('/home/claude/dso138/dso138_v1.0.bin'); time.sleep(1.5)
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(2.5); snap('a0')
key(INC); key(OK); time.sleep(1); log()          # выход
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(2.5)
for i in range(3): key(DEC)
key(OK);key(OK);time.sleep(1); log(); sim('off=1'); time.sleep(14); log(); sim('off=0'); time.sleep(3); snap('a1')
# всё подряд, 1 минута, без Wi-Fi: мост из оперативной памяти
key(DEC);key(DEC);key(DEC);key(OK);key(OK);key(SEL);key(DEC);key(DEC);key(DEC)
key(OK)
for i in range(5): key(DEC)
for i in range(3): key(OK)
snap('a2'); key(DEC); key(OK); 
for k in (DEC,INC,OK): key(k)
key(SEL,1.4); time.sleep(115); snap('a3'); print(g('/otchet')[-900:]); log(); print(sim())
sheet('f.png')
