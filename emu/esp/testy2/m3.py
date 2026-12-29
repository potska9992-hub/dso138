from run import *
start('/home/claude/dso138/fw2/dso2.bin'); time.sleep(4)
def k(x,n=1):
    for i in range(n): key(x,.12,.4)
k(SEL,7);k(OK);time.sleep(2);k(OK);time.sleep(3);snap('a')   # проверка проводов сама, потом запись
for i in range(150):
    time.sleep(1)
    if 'ADC START' in open('sim.log').read(): break
time.sleep(4);snap('b');k(OK);time.sleep(4);sim('sw=0');k(INC,2);time.sleep(5);snap('c');k(OK);k(DEC,4);time.sleep(1);snap('d')
sim('key=1');time.sleep(3);sim('key=0');time.sleep(3);snap('e');k(OK);
k(DEC);k(OK);time.sleep(2);snap('f');k(OK);time.sleep(2);snap('g');k(SEL);k(SEL);k(DEC,2);k(OK);time.sleep(2);snap('h')
k(SEL);k(OK);time.sleep(3);snap('i')
print(sim(),sim()); sheet('m.png'); r=g('/otchet?f=1');print(r[-900:])
