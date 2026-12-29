from run import *
A=sys.argv[1]
def k(x,n=1):
    for i in range(n): key(x,.12,.4)
def adc(n=1):
    for i in range(250):
        time.sleep(.5)
        if open('sim.log').read().count('ADC START')>=n: return
    print('НЕТ ЗАПИСИ')
if A=='hole': os.environ['HOLE']='1'; os.environ['RG']='72000,72000,15000,5000'
start('/home/claude/dso138/fw2/dso2.bin',30000 if A=='big' else 256); time.sleep(5); k(SEL,7);k(OK);time.sleep(4);snap('a')
if A=='big':
    k(OK);adc();t=time.time();sim('key=1');time.sleep(3);sim('key=0');
    time.sleep(8);snap('b');k(OK)          # провода уже проверены, теперь видно время подготовки
    t=time.time();k(OK);adc(2);print('подготовка 4 ГБ, с',time.time()-t);time.sleep(5);snap('c');sim('key=1');time.sleep(3);sim('key=0');t=time.time();time.sleep(6);snap('d');k(OK)
if A=='hole':
    k(DEC,2);k(OK);k(DEC,3);k(OK);snap('b')     # Сервис
    k(DEC,3);k(OK);k(OK);time.sleep(3);snap('c');k(OK);time.sleep(1);k(SEL);k(SEL);k(SEL);k(INC,2) # Wi-Fi включить и выключить
    k(OK);
    for i in range(4): time.sleep(2);snap('r%d'%i)
    adc();time.sleep(5);snap('d');sim('key=1');time.sleep(3);sim('key=0');time.sleep(3);snap('e');print([l for l in open('sim.log') if 'REST' in l or 'WIFI' in l])
    k(OK);time.sleep(1);k(DEC,2);k(OK);k(DEC,3);k(OK);k(DEC,2);k(OK);time.sleep(12);snap('f')
sheet('m5%s.png'%A,4); r=g('/otchet?f=1');print(r[-700:])
os.system('pkill -x esim');time.sleep(.5)
