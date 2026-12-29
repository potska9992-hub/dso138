from run import *
os.environ['HOLE']='1';os.environ['RG']=sys.argv[1]
wf=lambda:[l.strip() for l in open('sim.log') if l.startswith('WIFI') or 'RESTART' in l]
start('/home/claude/dso138/dso_fw/test.bin'); time.sleep(3)
key(DEC); key(OK); key(OK); time.sleep(2); snap('a'); key(OK); key(SEL)
key(DEC);key(DEC);key(OK);time.sleep(.5);snap('b'); key(OK); time.sleep(1.5); post('/wifi','Dom "5"\nparol&1+2'.encode()); time.sleep(3); snap('c'); key(OK); time.sleep(1.5); key(SEL); print('вручную:',wf())
key(INC); key(OK); time.sleep(18); snap('d'); print('вошёл:',wf()); key(SEL); time.sleep(1.5); snap('e'); print('вышел:',wf())
key(DEC); key(OK); key(OK); time.sleep(2); snap('w'); key(SEL)   # Wi-Fi включён руками, запись должна его выключить
key(INC);key(INC);key(INC);key(OK);key(OK)
for i in range(5): key(DEC)
for i in range(3): key(OK)
key(INC);key(INC);key(INC);key(OK)  # без скорости
key(INC);key(INC);key(OK); time.sleep(150); snap('f'); print('запись:',wf()); time.sleep(2)
r=g('/otchet?f=1'); print(r[:700]); print(r[-1500:]); sheet('l_%s.png'%sys.argv[2])
