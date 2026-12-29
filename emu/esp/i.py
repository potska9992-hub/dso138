from run import *
start('/home/claude/dso138/dso_fw/test.bin'); time.sleep(3)
key(OK)
for i in range(5): key(DEC)
for i in range(3): key(OK)
key(DEC); key(OK); time.sleep(1); snap('a'); key(SEL,1.4); time.sleep(108); snap('b'); key(OK); key(SEL)
key(DEC);key(OK);key(DEC);key(DEC);key(OK);time.sleep(75);snap('c');key(OK);key(DEC);key(OK);key(DEC);key(OK);time.sleep(4);snap('d');key(OK);key(INC);key(OK);time.sleep(4);snap('e');key(OK)
sheet('i.png')
