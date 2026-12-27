# настройки и сохранённый кадр после выключения питания
K='0 key 4
120 key 0
250 nop'
{ echo "0 sig sine 1000 300 0"; echo "3000 stat a"; for i in 1 2 3; do echo "$K"; done; printf '0 key 1\n120 key 0\n250 nop\n'; echo "$K"; printf '0 key 5\n120 key 0\n1500 nop\n0 snap ../out/p1.raw\n1500 flash ../out/p.bin\n'; } > /tmp/p1.txt
SYNC=1 ./emu ../fw/dso138.bin /tmp/p1.txt
printf '0 sig dc 0 0 0\n4000 stat reboot\n0 snap ../out/p2.raw\n0 key 3\n120 key 0\n900 snap ../out/p3.raw\n' > /tmp/p2.txt
SYNC=1 ./emu ../out/p.bin /tmp/p2.txt
# заводская поверх наших страниц памяти (возврат на заводскую без полного стирания)
python3 - <<'P'
s=open('../stock.bin','rb').read();p=bytearray(open('../out/p.bin','rb').read());b=bytearray(b'\xff'*65536);b[:len(s)]=s;b[0xe000:]=p[0xe000:];open('../out/back.bin','wb').write(b)
P
printf '0 sig sine 1000 300 0\n12000 stat back\n0 snap ../out/p4.raw\n0 flash ../out/f.bin\n' > /tmp/p3.txt
SYNC=1 ./emu ../out/back.bin /tmp/p3.txt
# наша поверх заводских страниц
python3 - <<'P'
s=open('../fw/dso138.bin','rb').read();p=open('../out/f.bin','rb').read();b=bytearray(p);b[:0xc000]=b'\xff'*0xc000;b[:len(s)]=s;open('../out/fwd.bin','wb').write(b)
P
printf '0 sig sine 1000 300 0\n4000 stat fwd\n0 snap ../out/p5.raw\n' > /tmp/p4.txt
SYNC=1 ./emu ../out/fwd.bin /tmp/p4.txt
# экран второго типа
printf '0 sig sine 1000 300 0\n12000 stopcap\n900 snap ../out/q1.raw\n' > /tmp/q1.txt; sed 's/12000/5000/;s/q1/q2/' /tmp/q1.txt > /tmp/q2.txt
LCDID=0x9325 SYNC=1 ./emu ../stock.bin /tmp/q1.txt ../out/l1.txt; LCDID=0x9325 SYNC=1 ./emu ../fw/dso138.bin /tmp/q2.txt ../out/l2.txt
cmp ../out/q1.raw ../out/q2.raw && echo 9325_SCREEN_SAME; python3 - <<'P'
def f(n): 
    a=[l for l in open(n).read().split() if '=' in l]; i=a.index('01=0100') if '01=0100' in a else 0
    return a[i:i+53]
a,b=f('../out/l1.txt'),f('../out/l2.txt');print('9325 init',a==b,len(a),a[:3],b[:3])
P
python3 png.py ../out/a.png ../out/p1.raw ../out/p2.raw ../out/p3.raw ../out/p4.raw ../out/p5.raw ../out/q2.raw
