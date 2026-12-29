from run import *
start('/home/claude/dso138/fw_test/test.bin'); time.sleep(2)
key(OK);
for i in range(5): key(DEC)
for i in range(3): key(OK)
for i in range(4): key(INC)
key(OK); time.sleep(35); key(OK)
key(DEC);key(DEC);sim('pause=60'); key(OK); time.sleep(30); snap('k6'); time.sleep(40); snap('k7')
key(OK); key(DEC); key(OK); time.sleep(8); snap('k8'); key(OK)
# портим один бит на карте
sim('flip=60000'); key(OK); time.sleep(8); snap('k9'); key(OK); sim('flip=0')
# пауза карты слишком долгая и сбой на проводе
sim('pause=260'); sim('slip=700'); key(INC); key(OK); time.sleep(35); snap('l1'); key(SEL); time.sleep(1.5); snap('l2'); key(OK); sim('slip=0');sim('pause=0')
print(g('/otchet')[-2600:]); print(sim())
# карта
key(SEL); key(DEC); key(OK); snap('l3'); key(OK); time.sleep(1.2); snap('l4'); key(OK); key(DEC); key(OK); time.sleep(.6); snap('l5'); key(DEC); key(OK); snap('l6'); key(DEC); key(OK); time.sleep(.8); snap('l7')
key(SEL); key(DEC); key(OK); time.sleep(75); snap('l8'); key(OK); key(DEC); key(OK); snap('l9'); key(DEC); key(OK); time.sleep(4); snap('m1'); key(OK)
sim('nocard=1'); key(INC);key(INC);key(INC);key(OK); time.sleep(3); snap('m2'); key(OK); sim('nocard=0')
sheet('c.png'); print(open('sim.log').read()[-600:])
