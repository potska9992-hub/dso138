from run import *
import struct
src=open('v1.py').read();exec(src[src.index('log=lambda'):src.index("KIND=")].replace("A=sys.argv[1]","A='c'"))
pref([(b'spd',b'3'),(b'pha',b'0'),(b'tpin',bytes([5,18,19])),(b'ak',b'0')]);os.system('rm -f card.img')
start('/tmp/new20.bin');time.sleep(5);k(SEL,5);k(OK);time.sleep(2);k(DEC,2);k(OK);snap('s0');k(DEC,3);k(OK);snap('s1')
sim('const=2056');k(OK);time.sleep(1);snap('s2');k(OK);time.sleep(4);sim('const=2652');time.sleep(2);snap('s3')
k(DEC,4);snap('s4');k(OK);time.sleep(3.5);snap('s5');k(OK);snap('s6');k(SEL,2)
sim('const=-1');k(INC,2);k(OK)
for i in range(60):
    time.sleep(.5)
    if log().count('ADC START')>=3: break
time.sleep(12);sim('key=1');time.sleep(2);sim('key=0');time.sleep(3);k(OK);k(DEC);k(OK);time.sleep(1.5);k(OK);time.sleep(1.5);snap('t0')
k(INC,9,.06,.25);k(SEL);snap('t1');k(OK);snap('t2');sim('key=4');time.sleep(1.2);sim('key=0');time.sleep(.3);snap('t3')
k(SEL);k(SEL);snap('t4');k(INC);snap('t5');k(INC);snap('t6');k(OK);k(INC,2);snap('t7');k(DEC,2);k(OK);k(DEC,3);snap('t8');sim('key=8');time.sleep(1.5);sim('key=0');time.sleep(.4);snap('t9')
sheet('c1.png',4);os.system('pkill -x esim')
