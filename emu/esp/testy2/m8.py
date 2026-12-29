from run import *
def k(x,n=1):
    for i in range(n): key(x,.12,.4)
start('/home/claude/dso138/dso_fw/2.0.bin'); time.sleep(4); k(SEL,7);k(OK);time.sleep(2)
k(DEC,2);k(OK);k(DEC,3);k(OK);k(DEC,3);k(OK);k(OK);time.sleep(2);post('/wifi','Dom "5"\nparol&1+2'.encode());time.sleep(4);k(OK);time.sleep(1);k(SEL)
k(INC);k(OK);time.sleep(12);snap('a');k(DEC,3);snap('b');k(OK);time.sleep(14);snap('c')     # 1.0 (или test)
sim('key=9');time.sleep(5);sim('key=0');time.sleep(2);snap('d')
k(DEC,2);k(OK);time.sleep(10);snap('e');k(DEC);snap('f');k(OK);time.sleep(16);snap('g')
k(SEL,7);k(OK);time.sleep(3);snap('h');sheet('m8.png',4);print(sim())
os.system('pkill -x esim')
