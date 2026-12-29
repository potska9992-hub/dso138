from run import *
import re
os.environ['HOLE']='60000'
start('/home/claude/dso138/dso_fw/test.bin'); time.sleep(3)
key(OK); key(OK); key(DEC);key(DEC);key(OK);key(DEC);key(OK);key(DEC);key(OK)   # только провода
key(DEC);key(DEC)
for i in range(3): key(OK)    # 5 раз
key(DEC); snap('a'); key(OK); time.sleep(200); snap('b')
key(OK);key(SEL);key(DEC);key(DEC);key(DEC);key(OK);key(OK);time.sleep(1)
r=g('/otchet?f=1'); print('\n'.join(l for l in r.split('\n') if 'МГц' in l or 'кГц' in l or 'Итог' in l or 'прошло' in l))
# в самом тесте с Wi-Fi: выключится сам, включится обратно
sheet('k.png')
