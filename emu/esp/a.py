from run import *
start('/home/claude/dso138/fw_test/test.bin'); time.sleep(2.5); snap('m0')
key(DEC); snap('m1'); key(INC); key(OK); snap('m2'); key(DEC); key(OK); time.sleep(2);snap('m3'); time.sleep(40); snap('m4'); print(sim())
key(OK); snap('m5'); print(g('/otchet')); sheet('a.png'); print(open('sim.log').read()[-600:])
stop()
