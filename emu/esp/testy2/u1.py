# удаление из списка: держать OK
src=open('g1.py').read(); exec(src[:src.index("time.sleep(3);snap('a0')")])
def rec():
    n=log().count('ADC START')
    k(OK)
    for i in range(60):
        time.sleep(.5)
        if log().count('ADC START')>n: break
    time.sleep(3);hold(SEL,2);time.sleep(3);k(OK)
time.sleep(4);hold(SEL,2);time.sleep(3);k(OK);rec();rec()
k(DEC);k(OK);time.sleep(1.5);snap('a0');k(DEC);hold(OK);snap('a1');k(OK);time.sleep(.5);snap('a2')
hold(OK);k(DEC);k(OK);time.sleep(2);snap('a3');k(OK);time.sleep(1.5);snap('a4');hold(SEL);snap('a5')
hold(OK);k(DEC);k(OK);time.sleep(2);hold(OK);k(DEC);k(OK);time.sleep(2);snap('a6')
os.system('pkill -x esim');sheet('u1.png',4)
