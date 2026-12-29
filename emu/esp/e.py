from run import *
log=lambda n=150:print(open('sim.log').read()[-n:].replace('\n',' | '))
start('/home/claude/dso138/fw_test/test.bin'); time.sleep(2)
post('/wifi','Dom "5"\nparol&1+2'.encode()); time.sleep(3); sim('map=589'.replace('589','985'))
for i in range(3): key(DEC)
key(OK); snap('n6'); key(OK); time.sleep(1); snap('n7'); log()
key(SEL); key(INC);key(INC);key(INC); key(OK); key(DEC); key(OK); time.sleep(36); snap('w1'); key(OK)
sim('boot=1'); time.sleep(3.5); sim('boot=0'); time.sleep(.5); snap('n8'); log()
key(SEL);key(INC); key(OK); time.sleep(1); snap('n9'); key(INC); snap('na'); key(SEL)
print('страница во время работы:', post('/do?j=1')); time.sleep(1.5); snap('nb'); print(g('/s')[:300])
sim('map=581'); key(DEC);key(OK);key(OK); time.sleep(2); snap('w2'); key(OK); key(SEL); sim('map=589')
key(DEC);key(DEC);key(OK);time.sleep(6);key(DEC);key(DEC);snap('o1');key(OK);time.sleep(12);print(sim());log()
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(3); snap('o2')
at=0
key(INC); snap('o3'); key(OK); time.sleep(1); log()
# DSO пропал, Wi-Fi выключен
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(3); 
for i in range(3): key(DEC)
key(OK);key(OK);time.sleep(1);snap('o4');log(); sim('off=1'); time.sleep(13); log(); sim('off=0'); time.sleep(3); snap('o5')
sheet('e.png')
