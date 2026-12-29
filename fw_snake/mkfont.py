# Русские буквы из того же шрифта VGA 8x16 (console-setup, общественное достояние)
import gzip,struct
d=gzip.open('/usr/share/consolefonts/CyrSlav-VGA16.psf.gz').read()
mode,h=d[2],d[3];n=512 if mode&1 else 256;g=d[4:4+n*h];t=struct.unpack('<%dH'%((len(d)-4-n*h)//2),d[4+n*h:])
m={};k=0
for u in t:
    if u==0xFFFF:k+=1
    elif u!=0xFFFE:m.setdefault(u,k)
o=open('font_ru.h','w');o.write('// А..я (0x410..0x44F), затем Ё ё\nstatic const unsigned char font_ru[66][16]={\n')
for u in list(range(0x410,0x450))+[0x401,0x451]: i=m[u];o.write('{'+','.join('0x%02X'%x for x in g[i*h:i*h+16])+'},\n')
o.write('};\n')
