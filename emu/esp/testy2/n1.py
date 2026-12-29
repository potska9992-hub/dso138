from run import *
import re
log=lambda:open('sim.log').read()
def k(x,n=1,t=.12):
    for i in range(n): key(x,t,.4)
for e in('RST','TOK','NONET'): os.environ.pop(e,None)
os.system('rm -f prefs.sav syn.sav rt.sav')
# 1: сеть записана заранее
import struct
def pref(d): open('prefs.sav','wb').write(b''.join(struct.pack('<i',len(a))+struct.pack('<i',len(b))+a+b for a,b in d))
os.environ["RG"]=os.environ.get("RG","72000,72000,15000,5000")
pref([(b's0',b'Dom "5"'),(b'p0',b'parol&1+2'),(b'spd',b'3'),(b'pha',b'0'),(b'tpin',bytes([5,18,19]))])
os.environ['PREF']='1'
def wifi(): return [l.strip() for l in open('sim.log') if l.startswith('WIFI') or 'REST' in l or 'DMA' in l]
def rec(tag):
    k(SEL,5);snap(tag+'1');k(OK);time.sleep(2);k(OK)
    for i in range(60):
        time.sleep(.5)
        if 'ADC START' in log(): break
    time.sleep(6);k(DEC,8);time.sleep(1);snap(tag+'2');sim('key=1');time.sleep(2);sim('key=0');time.sleep(3);snap(tag+'3');k(OK)
    k(DEC);k(OK);time.sleep(2);snap(tag+'4');k(OK);time.sleep(1.5);snap(tag+'5');k(SEL);k(SEL);k(DEC);k(OK);snap(tag+'6');k(SEL)
    k(DEC);sim('key=8');time.sleep(1.2);snap(tag+'7');sim('key=0');time.sleep(1.5);snap(tag+'8');k(SEL);snap(tag+'9');sim('reg=40021018');time.sleep(.3)
start('/home/claude/dso138/dso_fw/2.0.bin');time.sleep(2.2);snap('a0');time.sleep(8);print(wifi());rec('a');print(wifi(),[l for l in log().split('\n') if 'REG' in l]);sheet('n1.png',4)
os.environ['NONET']='1';start('/home/claude/dso138/dso_fw/2.0.bin');time.sleep(8);print(wifi());rec('b');print(wifi());sheet('n2.png',4)
os.system('pkill -x esim')
