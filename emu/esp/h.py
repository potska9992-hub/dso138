from run import *
os.environ['HOLE']='60000'
start('/home/claude/dso138/dso_fw/test.bin'); time.sleep(3)
log=lambda n=300:print(open('sim.log').read()[-n:].replace('\n',' | '))
log(); snap('a')
key(OK)
for i in range(5): key(DEC)
for i in range(3): key(OK)
for i in range(4): key(INC)
key(OK); time.sleep(36); key(OK); key(DEC);key(DEC)
# включить Wi-Fi, сеть, всё ещё раз: ESP сама выключит и перезапустится
key(SEL);key(DEC);key(DEC);key(DEC);key(OK);snap('c');key(OK);time.sleep(1);
post('/wifi','Dom "5"\nparol&1+2'.encode()); time.sleep(3); snap('d'); log()
key(SEL);key(INC);key(INC);key(INC);key(OK);snap('e0');key(OK);time.sleep(.6);snap('e');time.sleep(8);snap('f');log();time.sleep(60);snap('g');time.sleep(3);log()
key(OK);time.sleep(4);snap('h'); print(g('/otchet')[-1200:])
key(DEC);key(DEC);key(DEC);key(DEC);key(OK);time.sleep(1);snap('i');key(DEC);snap('j')
key(SEL);key(INC);key(INC);key(OK);time.sleep(6);snap('k');key(DEC);key(DEC);key(OK);time.sleep(12);log()
sim('key=9'); time.sleep(4); sim('key=0'); time.sleep(3);snap('l')
sheet('h.png')
