from run import *
start('/home/claude/dso138/dso138_v1.0.bin'); time.sleep(2); print('1.0 работает, меню нет',sim())
post('/wifi','Dom "5"\nparol&1+2'.encode()); time.sleep(3)
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(3); snap('n0'); print(sim())
key(DEC);key(DEC);key(OK); time.sleep(4); snap('n1')
key(DEC); key(OK); time.sleep(1.2); snap('n3'); time.sleep(12); snap('n4'); print(sim()); print(open('sim.log').read()[-300:])
key(OK); time.sleep(1); snap('n5')
# wifi
for i in range(3): key(DEC)
key(OK); snap('n6'); key(OK); time.sleep(1); snap('n7'); 
print(open('sim.log').read()[-100:]); sim('boot=1'); time.sleep(3.5); sim('boot=0'); time.sleep(.5); snap('n8'); key(SEL)
key(DEC); key(OK); time.sleep(1); snap('n9'); key(SEL)
# обратно на 1.0
key(INC);key(INC);key(OK);time.sleep(6);snap('o0');key(DEC);key(DEC);snap('o1');key(OK);time.sleep(12);print(sim());print(open('sim.log').read()[-300:])
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(3); snap('o2')
for i in range(5): key(DEC)
snap('o3'); key(OK); time.sleep(1); print(open('sim.log').read()[-200:])
sheet('d.png')
