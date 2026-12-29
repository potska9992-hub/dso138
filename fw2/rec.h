// Связь с ESP32: меню, поток замеров и живая картинка. Проверено на прошивке «test» (fw_test).
#include "../fw/font.h"
#include "../fw_snake/font_ru.h"
typedef struct{vu32 CR1,CR2,SR,DR;}SPI;
#define SPI1 ((SPI*)0x40013000)
#define DMA1_3 ((DMACH*)0x40020030)
#define DWT_CTRL REG(0xE0001000)
#define DWT_CNT REG(0xE0001004)
#define SCB_DEMCR REG(0xE000EDFC)
#define SCB_SHPR3 REG(0xE000ED20)
#define NVIC_ICER0 REG(0xE000E180)
#define NVIC_IPR(n) (*(volatile uint8_t*)(0xE000E400+(n)))
__attribute__((section(".most"),used)) static volatile most_t MB;
__attribute__((section(".most2"),used)) static volatile most2_t MX;
static volatile uint32_t fh,ft;            // посылок положено и забрано
static volatile uint8_t mode,flying,cpha,quit;
static uint32_t seed,no,tkey;
static void us(uint32_t n){uint32_t t=DWT_CNT;while(DWT_CNT-t<n*72);}
#define RDY_1 (GPIOA->BSRR=0x10)
#define RDY_0 (GPIOA->BRR=0x10)

// ---- передача. Посылка готова: TP11 поднимается, ESP даёт такты на TP12, данные идут с TP13
static void tx_start(void){
 RCC_APB2RSTR|=0x1000;RCC_APB2RSTR&=~0x1000u;
 DMA1_3->CCR=0;DMA_IFCR=0xF00;
 SPI1->CR2=2;
 DMA1_3->CPAR=(uint32_t)&SPI1->DR;DMA1_3->CMAR=(uint32_t)U.fr[ft%NB];DMA1_3->CNDTR=FR_SIZE;
 SPI1->CR1=0x200|cpha;
 SPI1->CR1=0x240|cpha;
 DMA1_3->CCR=0x2093;
 flying=1;us(2);RDY_1;}
static void isr_dma(void){
 DMA_IFCR=0xF00;
 if(!flying)return;
 uint32_t t=DWT_CNT;while(!(SPI1->SR&2)&&DWT_CNT-t<72*60);
 t=DWT_CNT;while((SPI1->SR&0x80)&&DWT_CNT-t<72*6);
 RDY_0;flying=0;ft=ft+1;MB.sent=MB.sent+1;
 us(30);
 if(mode&&ft!=fh)tx_start();}
static void push(void){                    // посылка собрана
 fh=fh+1;__asm volatile("cpsid i");if(!flying)tx_start();__asm volatile("cpsie i");}
static void make(void){                    // известные числа для проверки связи
 uint32_t n=no++;MB.made=MB.made+1;
 if(fh-ft>=NB){MB.lost=MB.lost+1;return;}
 uint32_t*p=U.fr[fh%NB],*e=p+FR_SIZE/4;*p++=FR_MAGIC;*p++=n;
 uint32_t v=fr_first(n,seed);do{*p++=v;v=FR_NEXT(v);}while(p<e);
 push();}
static void isr_tim2(void){TIM2->SR=0;if(mode==1)make();}

// ---- живая картинка: столбик экрана это минимум и максимум замеров, пришедших за его время
#define la0 ty[0]                          // набирается: верх и низ
#define la1 tl[0]
#define ld0 ty[1]                          // сейчас на экране: верх и длина
#define ld1 tl[1]
static const uint32_t lv_q8[LV_NTB]={439,878,1755,4389,8777,17554,43886,87771,175543,438857,877714,1755429,4388571,8777143,17554286}; // замеров на столбик x256
static uint8_t lvl_y[2];                  // линии уровней, 0 нет
static struct{volatile uint8_t st,on,sweep;volatile uint16_t col;uint8_t low;uint32_t q,acc,left,wait;uint16_t mn,mx,fmn,fmx,lo,hi;}L; // st: 0 ждёт рисования, 1 ищет фронт, 2 набирает
static uint8_t lv_y(int raw12){int p=(raw12>>2)-512-S.ofs+S.vpos;return clamp(LV_Y+LV_H/2-(p*41>>6),LV_Y,LV_Y+LV_H-1);}
static void lv_col(void){uint32_t a=L.acc+L.q;L.left=((a>>8)-(L.acc>>8))&0xFFFFFF;L.acc=a;L.mn=4095;L.mx=0;}
static void lv_begin(void){L.st=2;L.col=0;L.acc=0;L.fmn=4095;L.fmx=0;lv_col();}
static void lv_feed(const volatile uint16_t*p,int n){
 while(n>0&&L.st){
  if(L.st==1){                             // ждём, пока сигнал поднимется через середину
   int i=0,lo=L.lo,hi=L.hi,w=L.low;
   for(;i<n;i++){int x=p[i];if(w){if(x>=hi)break;}else if(x<lo)w=1;}
   L.low=w;p+=i;n-=i;
   if(n>0||(L.wait-=i<(int)L.wait?i:(int)L.wait)==0)lv_begin();
   continue;}
  int m=L.left<(uint32_t)n?(int)L.left:n;uint32_t mn=L.mn,mx=L.mx;
  for(int i=0;i<m;i++){uint32_t x=p[i];if(x<mn)mn=x;if(x>mx)mx=x;}
  L.mn=mn;L.mx=mx;p+=m;n-=m;
  if((L.left-=m)==0){
   int c=L.col;la0[c]=lv_y(mx);la1[c]=lv_y(mn);
   if(mn<L.fmn)L.fmn=mn;
   if(mx>L.fmx)L.fmx=mx;
   if(++c>=LV_W){int md=(L.fmn+L.fmx)/2,h=(L.fmx-L.fmn)/8;if(h<24)h=24;L.lo=clamp(md-h,0,4095);L.hi=clamp(md+h,0,4095);
    MX.lmin=(L.fmn>>2)-512-S.ofs;MX.lmax=(L.fmx>>2)-512-S.ofs;L.col=c;L.st=0;}
   else{L.col=c;lv_col();}}}}
static void lv_arm(void){L.low=0;L.wait=L.q/256*LV_W;if(L.wait<20000)L.wait=20000;if(L.sweep)lv_begin();else L.st=1;}
static void lv_grid(int a,int b){          // клетка в столбиках от a до b
 for(int i=1;i<12;i++)if(i*25>=a&&i*25<b)lcd_fill(LV_X+i*25,LV_Y,1,LV_H,C_GRID);
 for(int i=1;i<8;i++)lcd_fill(LV_X+a,LV_Y+i*16,b-a,1,C_GRID);
 for(int k=0;k<2;k++)if(lvl_y[k])for(int x=a&~7;x<b;x+=8){int p=x<a?a:x,q=x+5<b?x+5:b;if(q>p)lcd_fill(LV_X+p,lvl_y[k],q-p,1,k?C_RED:C_YELLOW);}}
static void lv_level(uint32_t v){
 for(int k=0;k<2;k++,v>>=16){if(lvl_y[k])lcd_fill(LV_X,lvl_y[k],LV_W+1,1,0);uint32_t y=v&0xFFFF;lvl_y[k]=y>=LV_Y&&y<LV_Y+LV_H?y:0;}
 if(L.on)lv_grid(0,LV_W);}
static void lv_line(int i,int*pa,int*pb,uint8_t*y,uint8_t*l){
 int a=la0[i],b=la1[i],h=a,g=b;
 if(*pa>=0){if(h>*pb)h=*pb;if(g<*pa)g=*pa;} // соединяем с соседним столбиком
 *pa=a;*pb=b;*y=h;*l=g-h+1;}
static int lv_at,lv_pa,lv_pb;
static void lv_show(int on,int tb){
 lv_at=0;
 __asm volatile("cpsid i");L.st=0;L.on=0;__asm volatile("cpsie i");
 lcd_fill(LV_X,LV_Y,LV_W+1,LV_H,0);
 for(int i=0;i<LV_W;i++)ld1[i]=0;
 if(!on)return;
 lv_grid(0,LV_W);tb=clamp(tb,0,LV_NTB-1);MX.tb=tb;L.q=lv_q8[tb];L.sweep=tb>=9;L.lo=2000;L.hi=2100;
 __asm volatile("cpsid i");L.on=1;lv_arm();__asm volatile("cpsie i");}
static void lv_draw(void){
 if(!L.on)return;
 if(L.sweep){                              // медленно: линия бежит слева направо
  int c=L.col;if(c<lv_at){lv_at=0;}
  if(lv_at==0)lv_pa=-1;
  for(;lv_at<c;lv_at++){uint8_t y,l;lv_line(lv_at,&lv_pa,&lv_pb,&y,&l);lcd_fill(LV_X+lv_at,LV_Y,1,LV_H,0);lv_grid(lv_at,lv_at+1);lcd_fill(LV_X+lv_at,y,1,l,C_GREEN);}
  if(lv_at<LV_W-1)lcd_fill(LV_X+lv_at,LV_Y,LV_W-1-lv_at<6?LV_W-1-lv_at:6,LV_H,0);
  if(!L.st){lv_at=0;lv_arm();}
  return;}
 lv_at=0;
 if(L.st)return;
 lv_pa=-1;
 for(int i=0;i<LV_W;i++){uint8_t y,l;lv_line(i,&lv_pa,&lv_pb,&y,&l);
  int a=ld0[i],b=a+ld1[i],c=y,d=y+l;       // стираем только лишнее, тогда не мигает
  if(b<=c||a>=d)lcd_fill(LV_X+i,a,1,b-a,0);else{lcd_fill(LV_X+i,a,1,c-a,0);lcd_fill(LV_X+i,d,1,b-d,0);}
  ld0[i]=y;ld1[i]=l;}
 lv_grid(0,LV_W);
 for(int i=0;i<LV_W;i++)lcd_fill(LV_X+i,ld0[i],1,ld1[i],C_GREEN);
 lv_arm();}

// ---- непрерывные замеры: АЦП без остановки, 72 МГц / 6 / 14 = 857143 в секунду
static uint8_t avg_on;static uint32_t av_s,av_n;
static struct{uint8_t dec,skip;uint8_t*w;int n;uint32_t mn,mx,k;}A; // w: куда писать, n: байт в посылке
static void a_open(void){                  // начать посылку
 uint32_t k=no++;MB.made=MB.made+1;A.n=0;A.skip=fh-ft>=NB;
 if(A.skip){MB.lost=MB.lost+1;return;}
 uint32_t*p=U.fr[fh%NB];p[0]=FR_MAGIC;p[1]=k;A.w=(uint8_t*)(p+2);}
static inline void a_byte(uint32_t v){if(!A.skip)A.w[A.n]=v;if(++A.n==FR_DATA){if(!A.skip)push();a_open();}}
static void isr_adc(void){
 uint32_t f=DMA_ISR;DMA_IFCR=f&0xF;
 if(mode!=3)return;
 for(int half=0;half<2;half++)if(f&(half?2:4)){
  const volatile uint16_t*p=raw+half*(N/2);
  if(A.dec==0){                            // по два замера за раз, 12 бит в 8
   if(!A.skip){const volatile uint32_t*s=(const volatile uint32_t*)p;uint32_t*d=(uint32_t*)(A.w+A.n);
    for(int i=0;i<N/8;i++){uint32_t x=*s++,y=*s++;*d++=(x>>4&0xFF)|(x>>12&0xFF00)|(y>>4&0xFF)<<16|(y>>20&0xFF)<<24;}}
   if((A.n+=N/2)==FR_DATA){if(!A.skip)push();a_open();}}
  else if(A.dec==1)for(int i=0;i<N/2;i+=8)a_byte((p[i]+p[i+1]+p[i+2]+p[i+3]+p[i+4]+p[i+5]+p[i+6]+p[i+7])>>7);
  else for(int i=0;i<N/2;i++){uint32_t x=p[i];if(x<A.mn)A.mn=x;if(x>A.mx)A.mx=x;
   if(++A.k==171){a_byte(A.mn>>4);a_byte(A.mx>>4);A.mn=4095;A.mx=0;A.k=0;}}
  if(L.on)lv_feed(p,N/2);
  if(avg_on){uint32_t s=0;for(int i=0;i<N/2;i++)s+=p[i];av_s+=s;if(++av_n==256){MX.avg=av_s>>9;MX.avgn=MX.avgn+1;av_s=av_n=0;}}}}
static void adc_cont(int on){
 DMA1_1->CCR=0;DMA_IFCR=0xF;
 if(!on){ADC1->CR2=1;return;}
 ADC1->CR2=0xE0001;ADC1->SMPR2=0;(void)ADC1->DR;ADC1->SR=0;
 DMA1_1->CPAR=0x4001244C;DMA1_1->CMAR=(uint32_t)raw;DMA1_1->CNDTR=N;DMA1_1->CCR=0x25A7;
 ADC1->CR2=0x1E0103;ADC1->CR2=0x5E0103;}   // CONT, DMA, запуск программой

static void stream_stop(void){
 TIM2->CR1=0;TIM2->DIER=0;__asm volatile("cpsid i");if(mode==3)adc_cont(0);mode=0;DMA1_3->CCR=0;DMA_IFCR=0xF00;flying=0;RDY_0;SPI1->CR1=0;
 GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x04430000; // TP12, TP13 входы
 __asm volatile("cpsie i");MB.st=0;}
static void stream_start(int m,uint32_t w,uint32_t sd){
 stream_stop();
 fh=ft=no=0;seed=sd;cpha=w&1;MB.made=MB.sent=MB.lost=0;MX.infono=0;
 RDY_0;GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x0B430000;
 us(200);
 avg_on=0;if(m==3){avg_on=w>>15&1;av_s=av_n=0;A.dec=w>>8&3;A.mn=4095;A.mx=0;A.k=0;a_open();mode=m;MB.st=m;adc_cont(1);return;}
 mode=m;MB.st=m;
 if(m==1){TIM2->CR2=0;TIM2->CCER=0;TIM2->PSC=83;TIM2->ARR=FR_DATA-1;TIM2->CNT=0;TIM2->EGR=1;TIM2->SR=0;TIM2->DIER=1;TIM2->CR1=1;}}

// ---- 1 кГц на J2, пока таймер TIM3 отключён: его выводы те же, что у SPI
static void isr_1khz(void){TIM1->SR=0;static uint8_t a;a^=1;if(a)GPIOA->BSRR=0x80;else GPIOA->BRR=0x80;}

// ---- кнопки
static void event(uint32_t k,uint32_t kind){uint32_t n=MB.evn;MB.ev[n&7]=k|kind<<8;MB.evn=n+1;}
static void menu_tick(void){
 static uint8_t st,cnt;static uint16_t held;
 MB.ms=MB.ms+1;
 if(!menu)return;
 uint8_t k=~(GPIOB->IDR>>12)&15;
 if(menu==2){if(!k)menu=1;st=cnt=0;held=0;MB.keys=0;return;} // OK, которым вошли, ещё не отпустили
 if(k==st){cnt=0;
  if(st){if(held<60000)held++;
   if(held==1000)event(st,EV_LONG);
   if(held>=400&&held%90==0)event(st,EV_REPEAT);}}
 else if(++cnt>=10){cnt=0;uint8_t n=k&~st;st=k;held=0;MB.keys=k;if(n){tkey=DWT_CNT;event(n,EV_PRESS);}}}

// ---- команды рисования
static int utext(int x,int y,const char*s,uint16_t fg,uint16_t bg,int pad){
 int n=0;
 while(*s&&x<=312){unsigned c=(uint8_t)*s++;
  if(c>=0xF0){c='?';s+=3;}else if(c>=0xE0){c='-';s+=2;}else if(c>=0xC0)c=(c&0x1F)<<6|(*s++&0x3F);
  if(c==0xAB||c==0xBB)c='"';
  const uint8_t*g=c<127&&c>31?font8x16[c-32]:c>=0x410&&c<0x450?font_ru[c-0x410]:c==0x401?font_ru[64]:c==0x451?font_ru[65]:font8x16['?'-32];
  lcd_bits(x,y,g,16,fg,bg);x+=8;n++;}
 if(n<pad){int w=(pad-n)*8;if(x+w>320)w=320-x;lcd_fill(x,y,w,16,bg);}
 return x;}
static void cal_set(const uint32_t*t){      // новая таблица: в работу и на память
 uint32_t b[11];b[0]=0x4C414331;for(int i=0;i<9;i++)CAL[i]=b[i+1]=t[i];b[10]=cal_sum(t);
 if(memcmp((void*)PG_CAL,b,sizeof b)){fl_unlock();fl_erase(PG_CAL);fl_write(PG_CAL,b,22);}
 MX.cal=b[10];}
static uint32_t cb[MOST_RING/2+1];
static void run(void){
 uint32_t t=MB.tail,n=MB.head-t;
 if(!n)return;
 uint32_t w=MB.ring[t%MOST_RING],len=w>>8&255,a=w>>16;
 if(!len||len>n||n>MOST_RING){MB.tail=MB.head;MB.epoch=MB.epoch+1;return;}
 for(uint32_t i=0;i<len;i++)cb[i]=MB.ring[(t+i)%MOST_RING];
 cb[len]=0;
 int x=cb[1]&0xFFFF,y=cb[1]>>16;
 switch(w&255){
 case OP_FILL:{int w2=cb[2]&0xFFFF,h=cb[2]>>16;if(x<320&&y<240&&x+w2<=320&&y+h<=240)lcd_fill(x,y,w2,h,cb[3]);}break;
 case OP_TEXT:if(x<320&&y<=224)utext(x,y,(const char*)(cb+3),cb[2],cb[2]>>16,a);break;
 case OP_COLS:{int h=cb[2]&255,gx=cb[2]>>8&255,gy=cb[2]>>16&255;const uint8_t*p=(const uint8_t*)(cb+4);uint16_t f=cb[3],b=cb[3]>>16;
  if(y+h<=240)for(uint32_t i=0;i<a&&x<320;i++,x++,p+=2){int q=p[0],r=p[1];if(r>=h)r=h-1;if(q>r)q=r;
   lcd_fill(x,y,1,q,b);lcd_fill(x,y+q,1,r-q+1,f);lcd_fill(x,y+r+1,1,h-r-1,b);
   if(gx&&gy){int m=x-LV_X,v=m%gx==0;if(v||m%4==0)for(int j=0;j<h;j+=v?4:gy)if(j<q||j>r)lcd_fill(x,y+j,1,1,C_GRID);}}}break;
 case OP_PINS:stream_stop();if(a){GPIOA->BSRR=(~cb[1]&7)<<20|(cb[1]&7)<<4;GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x01110000;us(50);}MB.pins=cb[1]+1;break;
 case OP_STREAM:if(a)stream_start(a,cb[1],cb[2]);else stream_stop();break;
 case OP_MARK:MB.mark=(DWT_CNT-tkey)/72;break;
 case OP_LED:if(a)GPIOA->BRR=0x8000;else GPIOA->BSRR=0x8000;break;
 case OP_LIVE:lv_show(a,cb[1]);break;
 case OP_EXIT:quit=1;break;
 case OP_LVL:lv_level(cb[1]);break;
 case OP_CAL:if(len==10&&!mode)cal_set(cb+1);break;}
 MB.tail=t+len;}
static void sw_scan(void){                 // переключатели делителя и входа
 int v=clamp(4+3*sw3(adc2(2))+sw3(adc2(1)),4,12),c=2-sw3(adc2(3));uint32_t i=v|c<<8;
 static uint32_t was;static uint8_t n;
 if(i==MX.info){n=0;return;}
 if(i!=was){was=i;n=0;}
 if(++n<2&&MX.info)return;                 // дважды одно и то же, ползунок уже встал
 S.vsen=v;S.cpl=c;MX.infono=MB.made;__asm volatile("dmb");MX.info=i;}
static void rec_init(void){
 for(uint32_t i=0;i<sizeof MB/4;i++)((vu32*)&MB)[i]=0;
 for(uint32_t i=0;i<sizeof MX/4;i++)((vu32*)&MX)[i]=0;
 MX.feat=2;
 const uint32_t*c=(const uint32_t*)PG_CAL;int ok=c[0]==0x4C414331&&c[10]==cal_sum(c+1);
 for(int i=0;i<9;i++){CAL[i]=ok?c[i+1]:10000;if((CAL[i]&0xFFFF)<5000||(CAL[i]&0xFFFF)>15000)CAL[i]=10000;}
 MX.cal=ok?c[10]:0;SCB_DEMCR|=0x1000000;DWT_CNT=0;DWT_CTRL|=1;
 MB.clkhz=72000000;MB.ver=2|MV_SCOPE;MB.epoch=1;__asm volatile("dmb");MB.magic=MOST_MAGIC;}
static void prio(int on){SCB_SHPR3=on?0xF0000000:0;NVIC_IPR(13)=on?0x10:0;NVIC_IPR(11)=on?0x20:0;NVIC_IPR(28)=on?0x40:0;}
static void menu_run(void){
 if(save_wait){save_wait=0;set_save();}
 probe_end();
 __asm volatile("cpsid i");TIM2->CR1=0;DMA1_1->CCR=0;TIM1->DIER=0;TIM1->CR1=0;DMA_IFCR=0xF;flags=0;cap_delay=cap_start=0;menu=2;__asm volatile("cpsie i");
 // TIM1 теперь даёт 1 кГц на J2, TIM3 без тактов
 GPIOA->CRL=(GPIOA->CRL&0x0FFFFFFF)|0x30000000;RCC_APB1ENR&=~2u;
 TIM1->SMCR=0;TIM1->CCER=0;TIM1->CCMR1=0;TIM1->PSC=71;TIM1->ARR=499;TIM1->EGR=1;TIM1->SR=0;TIM1->DIER=1;TIM1->CR1=1;
 RCC_APB2ENR|=0x1000;ADC1->CR2=1;prio(1);NVIC_ISER0=1u<<13|1u<<25|1u<<28;
 GPIOA->BSRR=0x8000;L.on=L.st=0;lvl_y[0]=lvl_y[1]=0;quit=0;mode=0;
 MB.lcd=lcd_id;MB.st=0;MX.info=0;MX.ofs=S.ofs;MX.vpos=S.vpos;sw_scan();
 MB.tail=MB.head;MB.evn=0;lcd_fill(0,0,320,240,0);
 MB.epoch=MB.epoch+1;MB.ver=2;RDY_1;        // ESP видит поднятую TP11 и берёт экран
 uint32_t hb=MB.hb,th=MB.ms,ts=th;int first=1;
 while(!quit){
  run();
  if(mode==2&&fh-ft<NB)make();
  lv_draw();
  uint32_t t=MB.ms;
  if(t-ts>=40){ts=t;sw_scan();}
  if(MB.hb!=hb){hb=MB.hb;th=t;if(first){first=0;if(!mode)RDY_0;}}
  else if(t-th>8000)break;}                // ESP пропала: вернуть осциллограф
 stream_stop();MB.tail=MB.head;
 MB.ver=2|MV_SCOPE;MB.epoch=MB.epoch+1;menu=0;
 __asm volatile("cpsid i");NVIC_ICER0=1u<<13|1u<<25|1u<<28;TIM1->CR1=0;TIM1->DIER=0;TIM1->SR=0;prio(0);__asm volatile("cpsie i");
 RCC_APB2RSTR|=0x1000;RCC_APB2RSTR&=~0x1000u;RCC_APB2ENR&=~0x1000u; // пока SPI1 включён, он не даёт TIM3 выводить 1 кГц на PA7
 RCC_APB1ENR|=2;GPIOA->CRL=0xB4834440;GPIOA->ODR=0xFFCF;
 for(int n=0,i=0;n<30&&i<3000;i++){n=~GPIOB->IDR>>12&15?0:n+1;delay_ms(1);} // кнопку, которой вышли, надо отпустить, иначе меню откроется снова
 cap_init();T=S.tb;
 for(int i=0;i<N;i++){F[i]=W[i]=one(512);tmp[i]=0;}
 pk_i=0;pk_reset();vs=0;vb=F;for(int i=0;i<299;i++)tl[0][i]=tl[1][i]=0;
 set_level_pwm();key_tick=0;update(D_CLEAR|D_PANEL);cap_start=1;}
