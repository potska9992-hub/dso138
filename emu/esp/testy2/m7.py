from run import *
pass; os.environ['RG']='72000,72000,15000,5000'
def k(x,n=1):
    for i in range(n): key(x,.12,.4)
start('/tmp/fwa/fw2/dso2.bin');os.system('renice -n -20 -g 0 >/dev/null; for t in /proc/$(pgrep -x esim)/task/*; do renice -n -20 -p $(basename $t) >/dev/null; done'); time.sleep(8);snap('a')
k(DEC,2);k(OK);k(DEC,3);k(OK);k(DEC,3);k(OK);k(OK);time.sleep(3);k(OK);time.sleep(1);k(SEL);k(SEL);k(SEL);k(INC,2);snap('b');k(OK)
for i in range(250):
    time.sleep(.5)
    if 'ADC START' in open('sim.log').read(): break
time.sleep(60);snap('c');sim('key=1');time.sleep(3);sim('key=0');time.sleep(3);snap('d');k(OK);time.sleep(1)
k(DEC,2);k(OK);k(DEC,3);k(OK);k(DEC);k(OK);k(DEC,2);k(OK);time.sleep(3);snap('e');k(OK);k(DEC,2);snap('f');k(OK);time.sleep(4);snap('g')
print([l for l in open('sim.log') if 'REST' in l or 'WIFI' in l])
sheet('m6.png',4);os.system('pkill -x esim')
