import re,sys,math,random,numpy as np
from PIL import Image,ImageDraw,ImageFont
sys.path.insert(0,'/home/claude/dso138/emu');import png
R='/home/claude/dso138/'
def glyphs(f): return [[int(x,16) for x in m.split(',')] for m in re.findall(r'\{((?:0x[0-9A-Fa-f]{2},?){16})\}',open(R+f).read())]
L=glyphs('fw/font.h');C=glyphs('fw_snake/font_ru.h')
W,G,Y,RD,CY,GR,DK,BL,OR=(255,255,255),(0,255,0),(255,255,0),(255,60,60),(0,255,255),(195,195,195),(70,70,70),(0,48,165),(255,165,0)
class S:
    def __init__(s): s.i=Image.new('RGB',(320,240));s.d=ImageDraw.Draw(s.i)
    def t(s,x,y,t,c=W,b=None):
        for ch in t:
            o=ord(ch);g=L[o-32] if 32<=o<127 else C[o-0x410] if 0x410<=o<0x450 else C[65] if ch=='ё' else C[64] if ch=='Ё' else L[31]
            if b: s.d.rectangle((x,y,x+7,y+15),fill=b)
            for r in range(16):
                for k in range(8):
                    if g[r]>>(7-k)&1: s.i.putpixel((x+k,y+r),c) if x+k<320 and y+r<240 else 0
            x+=8
        return x
    def r(s,x,y,w,h,c): s.d.rectangle((x,y,x+w-1,y+h-1),fill=c)
    def head(s,a,b='',c=G): s.r(0,0,320,22,BL);s.t(8,3,a);s.t(312-8*len(b),3,b,c)
    def foot(s,t): s.r(0,218,320,1,DK);s.t(8,222,t,GR)
    def grid(s,x,y,w,h,n=10,m=6):
        for i in range(n+1): 
            for q in range(y,y+h,4): s.i.putpixel((min(x+i*w//n,x+w-1),q),DK)
        for j in range(m+1):
            for q in range(x,x+w,4): s.i.putpixel((q,min(y+j*h//m,y+h-1)),DK)
def lin(f,x0,w,h,y0,s,c=G,sub=24):
    for x in range(w):
        v=[f((x+k/sub)/w) for k in range(sub+1)];a,b=min(v),max(v)
        s.d.line((x0+x,y0+h-1-b*(h-1),x0+x,y0+h-1-a*(h-1)),fill=c)
random.seed(3);nz=[random.random() for _ in range(5000)]
def env(p): # вся запись: запуск двигателя
    n=nz[int(p*4000)%5000]
    if p<.12: return .52+.01*n
    if p<.17: return .52-.38*math.exp(-((p-.13)/.012)**2)-.12*(p>.13)+.05*n
    if .62<p<.635: return .15+.7*n
    return .72+.035*(n-.5)
P=[]
a=Image.fromarray(png.rgb(png.load('/tmp/sc.raw')));s=S();s.i=a.convert('RGB');s.d=ImageDraw.Draw(s.i);
def icon(s,sel):
    x,y=222,3
    s.r(x-2,0,30,16,(0,0,0));s.d.ellipse((x+1,y,x+10,y+9),fill=(255,40,40))
    for k in range(3): s.r(x+14,y+k*4,9,2,W if sel else GR)
    if sel: s.d.rectangle((x-3,0,x+27,15),outline=CY)
icon(s,True)
s.i.paste((0,0,0),(108,221,162,240)); s.t(115,224,'1ms',(0,255,0)) 
P.append(('1. Осциллограф, выбран значок',s))
s=S();s.head('Запись','Wi-Fi выкл',GR)
for i,t in enumerate(['Начать запись','Просмотр','Настройки','Выход']):
    if i==0: s.r(4,27,308,18,Y)
    s.t(8,28+i*19,t,(0,0,0) if i==0 else W)
s.t(8,124,'Режим: быстрый, 857 тыс замеров/с',CY);s.t(8,142,'Карта: свободно 29.4 ГБ');s.t(8,160,'Хватит на 9 ч 31 мин');s.foot('+ - выбор   OK войти   SEL назад');P.append(('2. Меню записи',s))
s=S();s.r(0,0,320,22,(150,0,0));s.d.ellipse((8,5,19,16),fill=(255,255,255));s.t(26,3,'ИДЁТ ЗАПИСЬ');s.t(248,3,'00:04:12',Y)
s.grid(10,28,300,126);lin(lambda p:.2+.62*((p*7)%1<.55)+.02*nz[int(p*3000)],10,300,126,28,s)
s.t(8,160,'2 мс/дел',CY);s.t(96,160,'Мин 0.1 В  Макс 14.2 В',W);s.t(8,178,'Осталось 9 ч 27 мин',W);s.t(192,178,'Потеряно 0',G);s.t(8,196,'Меток: 2',OR);s.foot('OK метка  + - развёртка  SEL 1с стоп');P.append(('3. Идёт запись',s))
s=S();s.head('Просмотр','5 записей',GR)
for i,(n,z,m) in enumerate([('29.12 16:40  10 мин','514 МБ',1),('29.12 15:12  2 мин','103 МБ',0),('28.12 21:05  45 мин','2.3 ГБ',3),('Запись 0002  1 мин','51 МБ',0),('Запись 0001  3 мин','154 МБ',0)]):
    if i==0: s.r(4,27,308,18,Y)
    c=(0,0,0) if i==0 else W;s.t(8,28+i*19,n,c);s.t(304-8*len(z),28+i*19,z,c)
    if m: s.t(196,28+i*19,'*'*m,(180,80,0) if i==0 else OR)
s.t(8,142,'* метки, поставленные при записи',OR);s.foot('OK открыть   SEL назад');P.append(('4. Список записей',s))
def viewer(top,div,f,box,mode,extra=None,sub=24):
    s=S();s.t(8,3,top,Y);s.t(312-8*len(div),3,div,CY);s.grid(10,22,300,138);lin(f,10,300,138,22,s,G,sub)
    s.r(10,166,300,26,(16,22,32));lin(env,10,300,26,166,s,(0,150,150),6)
    for q in (.13,.628): s.d.polygon([(10+300*q-3,162),(10+300*q+3,162),(10+300*q,167)],fill=OR)
    x0,w=box;s.d.rectangle((10+300*x0,165,10+300*x0+max(2,300*w),192),outline=Y)
    if extra: extra(s)
    x=4
    for m in ('Сдвиг','Масштаб','Курсоры','Поиск'):
        w=8*len(m)+8;on=m==mode;s.r(x,199,w,17,Y if on else (40,40,40));s.t(x+4,200,m,(0,0,0) if on else GR);x+=w+10
    return s
s=viewer('0:00 - 10:00','1 мин/дел',env,(0,1),'Масштаб',sub=10);s.foot('+ ближе  - дальше  SEL режим  OK меню');P.append(('5. Вся запись целиком',s))
def crank(p): return .52-.40*math.exp(-p*5)*(p>.12)-.1*(p>.12)+.07*math.sin(p*60)*(p>.12)*(1 if p<.8 else .1)+(.28*(p>.8))+.01*nz[int(p*3000)]
s=viewer('1:16.840','200 мс/дел',crank,(.127,.004),'Сдвиг');s.foot('+ - листать, держать: быстрее');P.append(('6. Ближе: запуск стартера',s))
bits='0110100111010001011100100110'
def dig(p): return .2+.6*int(bits[int(p*len(bits))%len(bits)])+.02*nz[int(p*2500)]
def cur(s):
    for x,c in ((75,CY),(171,OR)): 
        for y in range(22,160,3): s.i.putpixel((x,y),c)
    s.r(176,24,132,54,(0,0,0));s.t(180,26,'dt  96.0 мкс',W);s.t(180,42,'1/dt 10.4 кГц',W);s.t(180,58,'dU  4.92 В',W)
s=viewer('6:16.840 212','30 мкс/дел',dig,(.628,.0),'Курсоры',cur);s.foot('+ - двигать  OK: курсор A/B');P.append(('7. Совсем близко, с измерением',s))
s=viewer('6:16.840','200 мс/дел',lambda p:.72+.03*(nz[int(p*3000)]-.5) if not .45<p<.56 else .1+.75*nz[int(p*4000)%5000],(.627,.004),'Поиск')
s.r(56,52,208,82,(0,0,0));s.d.rectangle((56,52,263,133),outline=Y)
for i,t in enumerate(['Следующая метка','Выше уровня','Ниже уровня','Пропал сигнал']):
    if i==3: s.r(58,56+i*18,204,18,Y)
    s.t(64,57+i*18,t,(0,0,0) if i==3 else W)
s.foot('+ вперёд  - назад  OK что искать');P.append(('8. Поиск события',s))
f=ImageFont.truetype('/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf',30)
for part,(a,b) in enumerate(((0,4),(4,8))):
    H=560;I=Image.new('RGB',(720,H*4+10),(24,28,34));d=ImageDraw.Draw(I)
    for k,(n,s) in enumerate(P[a:b]): d.text((40,H*k+14),n,font=f,fill='white');I.paste(s.i.resize((640,480),0),(40,H*k+62))
    I.save(f'/home/claude/maket/ekrany_{part+1}.png')
