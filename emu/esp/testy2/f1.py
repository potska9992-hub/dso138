from run import *
import struct
src=open('v1.py').read();exec(src[src.index('log=lambda'):src.index("KIND=")].replace("A=sys.argv[1]","A='f'"))
os.environ['NOISE']='90';md=int(sys.argv[1])
pref([(b'spd',b'3'),(b'pha',b'0'),(b'tpin',bytes([5,18,19])),(b'ak',b'0'),(b'rmode',b'%d'%md)]);os.system('rm -f card.img')
start('/tmp/new20.bin');time.sleep(5);k(SEL,5);k(OK);time.sleep(2);k(OK)
for i in range(60):
    time.sleep(.5)
    if 'ADC START' in log(): break
time.sleep(12);sim('key=1');time.sleep(2);sim('key=0');time.sleep(3);k(OK);k(DEC);k(OK);time.sleep(1.5);k(OK);time.sleep(1.5)
k(SEL,4);snap('a0');k(OK);k(SEL,2);k(INC,6,.06,.3);snap('a1');k(INC,2,.06,.3);k(SEL,4);snap('a2');k(OK);time.sleep(.3);snap('a3');sim('vdump=1');k(OK);snap('a4');k(OK);snap('a5');sim('vdump=1')
for i in range(3): k(INC);sim('vdump=1')
snap('a6');k(DEC,5);sim('vdump=1');snap('a7');k(INC,2);k(SEL,2)
for i in range(6): k(INC,1,.06,.3);sim('vdump=1')
snap('a8');k(DEC,6,.06,.3);k(SEL);snap('a9');k(INC,5);snap('b0');k(SEL,2);k(INC,3);snap('b1');k(SEL);k(OK);snap('b2')
sheet('f%d.png'%md,4);os.system('pkill -x esim')
