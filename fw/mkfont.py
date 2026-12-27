# Шрифт VGA 8x16 (console-setup, общественное достояние)
import gzip
d=gzip.open('/usr/share/consolefonts/CyrSlav-VGA16.psf.gz').read();g=d[4:]
o=open('font.h','w');o.write('// VGA 8x16, символы 32..126\nstatic const unsigned char font8x16[95][16]={\n')
for c in range(32,127): o.write('{'+','.join('0x%02X'%x for x in g[c*16:c*16+16])+'},\n')
o.write('};\n')
