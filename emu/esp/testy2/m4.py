from run import *
A=sys.argv[1]
def k(x,n=1):
    for i in range(n): key(x,.12,.4)
def adc(n=1):
    for i in range(200):
        time.sleep(1)
        if open('sim.log').read().count('ADC START')>=n: return
    print('НЕТ ЗАПИСИ')
start('/home/claude/dso138/fw2/dso2.bin'); time.sleep(4); k(SEL,7);k(OK);time.sleep(2)
if A=='modes':
    # первая запись быстрая с медленной картой: должны быть потери; потом долгий и сутками
    sim('pause=350'); k(OK); adc(); time.sleep(25); snap('a'); sim('key=1');time.sleep(3);sim('key=0');time.sleep(3);snap('b');k(OK);sim('pause=0')
    for q in (2,3):
        k(DEC,2);k(OK);k(OK);k(SEL);k(INC,2);k(OK);adc(q);time.sleep(20);k(OK);time.sleep(20);snap('m%d'%q);sim('key=1');time.sleep(5);sim('key=0');time.sleep(3);snap('n%d'%q);k(OK)
    k(DEC);k(OK);time.sleep(2);snap('l');k(DEC,2);k(OK);time.sleep(2);snap('v');k(SEL);k(INC);k(OK);time.sleep(1);snap('v2');sheet('m.png',4)
if A=='cut':
    k(OK);adc();time.sleep(45);k(OK);time.sleep(4);snap('a');stop();time.sleep(1)
    os.environ['RST']='1';open('rt.sav','wb').write(b'\0'*400)
    P2=subprocess.Popen(['./esim','/home/claude/dso138/fw2/dso2.bin','256'],stdout=open('sim.log','w'),stderr=subprocess.STDOUT);time.sleep(5)
    k(SEL,7);k(OK);time.sleep(1);k(DEC);k(OK);time.sleep(.7);snap('b');time.sleep(4);snap('c');k(OK);time.sleep(2);snap('d');sheet('m2.png',4);P2.kill()
r=''
try: r=g('/otchet?f=1');print(r[-1500:])
except Exception as e: pass
os.system('pkill -x esim');time.sleep(.5)
