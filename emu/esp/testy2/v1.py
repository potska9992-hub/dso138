from run import *
import struct
log=lambda:open('sim.log').read()
A=sys.argv[1]
def k(x,n=1,t=.1,w=.35):
    for i in range(n): key(x,t,w)
def pref(d): open('prefs.sav','wb').write(b''.join(struct.pack('<i',len(a))+struct.pack('<i',len(b))+a+b for a,b in d))
for e in('RST','TOK'): os.environ.pop(e,None)
os.environ['RG']='72000,72000,15000,5000';os.environ['PREF']='1';os.environ['SDM']='1';os.environ['TOK']='1'
KIND={'hi':(1,2000,0),'lost':(4,-1200,0),'out':(3,2000,-3000),'off':(0,1500,-900)}[A]
pref([(b'spd',b'3'),(b'pha',b'0'),(b'tpin',bytes([5,18,19])),(b'ak',b'%d'%KIND[0]),(b'ah',b'%d'%KIND[1]),(b'al',b'%d'%KIND[2]),(b'ap',b'0'),(b'rmode',b'%d'%(int(sys.argv[2]) if len(sys.argv)>2 else 0))])
os.system('rm -f card.img')
start('/tmp/new20.bin');time.sleep(5);k(SEL,5);k(OK);time.sleep(2)
if A=='off':   # настройка меток
    k(DEC,2);k(OK);k(DEC,2);snap('a1');k(OK);snap('a2');k(OK,3);snap('a3');k(DEC);k(OK);k(INC,3);snap('a4');k(OK);k(DEC,3);k(OK);time.sleep(1.5);snap('a5');k(DEC,6);k(SEL);k(INC,3);time.sleep(.6);snap('a6');k(OK);snap('a7');k(DEC);k(DEC);
    k(SEL);k(DEC);snap('a8');sheet('v_%s.png'%A,4);sys.exit()
k(OK)
for i in range(60):
    time.sleep(.5)
    if 'ADC START' in log(): break
time.sleep(24);k(OK);snap('b1');sim('key=1');time.sleep(2);sim('key=0');time.sleep(3);snap('b2');k(OK);k(DEC);k(OK);time.sleep(1.5);k(OK);time.sleep(1.5);snap('c0');sim('vdump=1')
n=0
for i in range(24):
    k(INC,1,.06,.25);sim('vdump=1');time.sleep(.05)
    if i in(9,): snap('c%d'%i)
k(OK);k(SEL);k(DEC,4);snap('d0');k(SEL)   # курсоры, потом метки
snap('d1');k(INC);snap('d2');k(INC);k(INC);snap('d3');sim('vdump=1');k(SEL);k(OK);k(DEC,2);k(OK);snap('d5');k(OK);k(INC);k(OK)
snap('d6');sim('key=4');time.sleep(3);sim('key=0');time.sleep(.4);sim('vdump=1');snap('d7');k(SEL);k(INC,6,.06,.25);sim('vdump=1');k(SEL);k(DEC,12,.06,.2);k(OK);k(INC,9,.06,.2);snap('d8')
k(SEL);k(DEC);snap('d9');k(DEC);k(DEC);snap('da');sim('key=1');time.sleep(1.5);sim('key=0');time.sleep(.5);snap('db')
sheet('v_%s.png'%A,4)
os.system('pkill -x esim')
