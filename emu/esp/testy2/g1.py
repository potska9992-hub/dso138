# уровень меток во время записи, OK в «Масшт», память места
from run import *
import struct
src=open('v1.py').read();exec(src[src.index('log=lambda'):src.index("KIND=")].replace("A=sys.argv[1]","A='g'"))
P0=[(b'spd',b'3'),(b'pha',b'0'),(b'tpin',bytes([5,18,19])),(b'ak',b'0'),(b'ah',b'15000'),(b'al',b'9000'),(b'ap',b'1'),(b'rmode',b'0')]
def hold(b,t=1.6): sim('key=%d'%b);time.sleep(t);sim('key=0');time.sleep(.4)
def vd(): sim('vdump=1');time.sleep(.1);return [l.split()[1:4] for l in log().splitlines() if l.startswith('VDUMP')][-1]
pref(P0);os.system('rm -f card.img')
start('/tmp/new20.bin');time.sleep(5);k(SEL,5);k(OK);time.sleep(2);k(OK)
for i in range(60):
    time.sleep(.5)
    if 'ADC START' in log(): break
time.sleep(3);snap('a0');k(OK);k(SEL);time.sleep(.6);snap('a1');hold(OK);snap('a2');k(DEC);time.sleep(.6);snap('a3')
k(DEC,8,.06,.2);time.sleep(.6);snap('a4');time.sleep(8);snap('a5');k(OK);time.sleep(1.5);snap('a6')
hold(OK);hold(OK);k(SEL);k(INC,3,.06,.2);time.sleep(.6);snap('a7');hold(OK);time.sleep(.5);snap('a8');k(SEL);k(INC);time.sleep(.6);snap('a9')
hold(SEL,2);time.sleep(3);snap('b0');k(OK);k(DEC);k(OK);time.sleep(1.5);k(OK);time.sleep(1.5)
snap('b1');k(INC,8,.06,.3);k(SEL,5);k(INC,3);k(SEL);snap('b2');A1=vd();k(OK);snap('b3');A2=vd();k(OK);snap('b4');A3=vd()
print('короткое OK:',A1,A2,A3,A1==A3)
k(OK);k(INC,3);B1=vd();k(OK);k(OK);print('новое место:',B1,vd(),B1==vd())
hold(SEL,1.6);time.sleep(.5);k(OK);time.sleep(1.5);C=vd();snap('b5');print('вышел и зашёл:',C,C==B1)
hold(OK);snap('b6');D=vd();k(OK);print('длинное OK:',D,vd(),D==vd()and D[2]=='-1')
k(INC,4);E1=vd();hold(SEL,1.6);time.sleep(.5);os.system('pkill -x esim')
sheet('g1.png',4)
