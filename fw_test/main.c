// DSO138 «test»: мост между ESP32 и экраном с кнопками, плюс источник потока для проверки связи.
// Осциллографа здесь нет. SWD не выключается, флеш не трогается. На J2 всегда 1 кГц.
// Собирается в двух видах: обычная прошивка во флеш и копия в оперативную память (RAMFW),
// которую ESP запускает поверх другой прошивки, не стирая её.
#include "../fw/stm32.h"
#include "../fw/lcd.h"
#include "../fw/font.h"
#include "../fw_snake/font_ru.h"
#include "../esp/most.h"
#ifdef RAMFW
#define NB 4
#else
#define NB 7
#endif
typedef struct{vu32 CR1,CR2,SR,DR;}SPI;
#define SPI1 ((SPI*)0x40013000)
#define DMA1_3 ((DMACH*)0x40020030)
#define DWT_CTRL REG(0xE0001000)
#define DWT_CNT REG(0xE0001004)
#define SCB_DEMCR REG(0xE000EDFC)
#define SCB_SHPR3 REG(0xE000ED20)
#define NVIC_IPR(n) (*(volatile uint8_t*)(0xE000E400+(n)))
__attribute__((section(".most"),used)) static volatile most_t M;
static uint32_t fr[NB][FR_SIZE/4];
static volatile uint32_t fh,ft;            // посылок положено и забрано
static volatile uint8_t mode,flying,cpha;
static uint32_t seed,no;                   // no: номер следующей посылки
static uint32_t tkey;
extern uint32_t _sidata,_sdata,_edata,_sbss,_ebss,_estack;

void delay_ms(uint32_t n){uint32_t t=M.ms;while(M.ms-t<=n);}
static void us(uint32_t n){uint32_t t=DWT_CNT;while(DWT_CNT-t<n*72);}
#define RDY_1 (GPIOA->BSRR=0x10)
#define RDY_0 (GPIOA->BRR=0x10)

// ---- поток. Посылка готова: TP11 поднимается, ESP даёт такты на TP12, данные идут с TP13.
// Перед каждой посылкой SPI сбрасывается: сбой в одной посылке не портит следующие.
static void tx_start(void){
 RCC_APB2RSTR|=0x1000;RCC_APB2RSTR&=~0x1000u;
 DMA1_3->CCR=0;DMA_IFCR=0xF00;
 SPI1->CR2=2;
 DMA1_3->CPAR=(uint32_t)&SPI1->DR;DMA1_3->CMAR=(uint32_t)fr[ft%NB];DMA1_3->CNDTR=FR_SIZE;
 SPI1->CR1=0x200|cpha;                      // ведомый, выбран всегда
 SPI1->CR1=0x240|cpha;
 DMA1_3->CCR=0x2093;                        // байтами из памяти, прерывание в конце
 flying=1;us(2);RDY_1;}
static void isr_dma(void){
 DMA_IFCR=0xF00;
 if(!flying)return;
 // DMA отдал последний байт, но он ещё уходит по проводу
 uint32_t t=DWT_CNT;while(!(SPI1->SR&2)&&DWT_CNT-t<72*60);
 t=DWT_CNT;while((SPI1->SR&0x80)&&DWT_CNT-t<72*6);
 RDY_0;flying=0;ft=ft+1;M.sent=M.sent+1;
 us(30);                                    // пауза, чтобы ESP увидела спад
 if(mode&&ft!=fh)tx_start();}
static void make(void){                     // одна посылка известных чисел
 uint32_t n=no++;M.made=M.made+1;
 if(fh-ft>=NB){M.lost=M.lost+1;return;}     // DSO никого не ждёт
 uint32_t*p=fr[fh%NB],*e=p+FR_SIZE/4;*p++=FR_MAGIC;*p++=n;
 uint32_t v=fr_first(n,seed);do{*p++=v;v=FR_NEXT(v);}while(p<e);
 fh=fh+1;
 __asm volatile("cpsid i");if(!flying)tx_start();__asm volatile("cpsie i");}
static void isr_tim2(void){TIM2->SR=0;if(mode==1)make();}
static void stream_stop(void){
 TIM2->CR1=0;__asm volatile("cpsid i");mode=0;DMA1_3->CCR=0;DMA_IFCR=0xF00;flying=0;RDY_0;SPI1->CR1=0;
 GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x04440000; // TP11..13 снова входы
 __asm volatile("cpsie i");M.st=0;}
static void stream_start(int m,uint32_t phase,uint32_t sd){
 stream_stop();
 fh=ft=no=0;seed=sd;cpha=phase&1;M.made=M.sent=M.lost=0;
 RDY_0;GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x0B430000; // PA4 выход, PA5 вход, PA6 выход SPI
 us(200);mode=m;M.st=m;
 if(m==1){TIM2->PSC=83;TIM2->ARR=FR_DATA-1;TIM2->CNT=0;TIM2->EGR=1;TIM2->SR=0;TIM2->DIER=1;TIM2->CR1=1;}} // 72 МГц/84 = 857143 байт/с

// ---- 1 кГц на J2, просто переключением ножки: таймер и SPI на соседних ножках мешают друг другу
static void isr_tim4(void){TIM4->SR=0;static uint8_t a;a^=1;if(a)GPIOA->BSRR=0x80;else GPIOA->BRR=0x80;}

// ---- кнопки: событие уходит сразу после 10 мс спокойного нажатия
static void event(uint32_t k,uint32_t kind){uint32_t n=M.evn;M.ev[n&7]=k|kind<<8;M.evn=n+1;}
static void isr_systick(void){
 static uint8_t st,cnt;static uint16_t held;
 M.ms=M.ms+1;
 uint8_t k=~(GPIOB->IDR>>12)&15;
 if(k==st){cnt=0;
  if(st){if(held<60000)held++;
   if(held==1000)event(st,EV_LONG);
   if(held>=400&&held%90==0)event(st,EV_REPEAT);}}
 else if(++cnt>=10){cnt=0;uint8_t n=k&~st;st=k;held=0;M.keys=k;if(n){tkey=DWT_CNT;event(n,EV_PRESS);}}}

// ---- рисование
static int text(int x,int y,const char*s,uint16_t fg,uint16_t bg,int pad){
 int n=0;
 while(*s&&x<=312){unsigned c=(uint8_t)*s++;
  if(c>=0xF0){c='?';s+=3;}else if(c>=0xE0){c='-';s+=2;}else if(c>=0xC0)c=(c&0x1F)<<6|(*s++&0x3F);
  if(c==0xAB||c==0xBB)c='"';
  const uint8_t*g=c<127&&c>31?font8x16[c-32]:c>=0x410&&c<0x450?font_ru[c-0x410]:c==0x401?font_ru[64]:c==0x451?font_ru[65]:font8x16['?'-32];
  lcd_bits(x,y,g,16,fg,bg);x+=8;n++;}
 if(n<pad){int w=(pad-n)*8;if(x+w>320)w=320-x;lcd_fill(x,y,w,16,bg);}
 return x;}
static uint32_t cb[MOST_RING/2+1];
static void run(void){
 uint32_t t=M.tail,n=M.head-t;
 if(!n)return;
 uint32_t w=M.ring[t%MOST_RING],len=w>>8&255,a=w>>16;
 if(!len||len>n||n>MOST_RING){M.tail=M.head;M.epoch=M.epoch+1;return;} // очередь испорчена: просим всё заново
 for(uint32_t i=0;i<len;i++)cb[i]=M.ring[(t+i)%MOST_RING];
 cb[len]=0;
 int x=cb[1]&0xFFFF,y=cb[1]>>16;
 switch(w&255){
 case OP_FILL:{int W=cb[2]&0xFFFF,H=cb[2]>>16;if(x<320&&y<240&&x+W<=320&&y+H<=240)lcd_fill(x,y,W,H,cb[3]);}break;
 case OP_TEXT:if(x<320&&y<=224)text(x,y,(const char*)(cb+3),cb[2],cb[2]>>16,a);break;
 case OP_COLS:{int H=cb[2];const uint8_t*p=(const uint8_t*)(cb+4);uint16_t f=cb[3],b=cb[3]>>16;
  if(y+H<=240)for(uint32_t i=0;i<a&&x<320;i++,x++,p+=2){int q=p[0],r=p[1];if(r>=H)r=H-1;if(q>r)q=r;
   lcd_fill(x,y,1,q,b);lcd_fill(x,y+q,1,r-q+1,f);lcd_fill(x,y+r+1,1,H-r-1,b);}}break;
 case OP_PINS:stream_stop();if(a){GPIOA->BSRR=(~cb[1]&7)<<20|(cb[1]&7)<<4;GPIOA->CRL=(GPIOA->CRL&0xF000FFFF)|0x01110000;us(50);}M.pins=cb[1]+1;break;
 case OP_STREAM:if(a)stream_start(a,cb[1],cb[2]);else stream_stop();break;
 case OP_MARK:M.mark=(DWT_CNT-tkey)/72;break;
 case OP_LED:if(a)GPIOA->BRR=0x8000;else GPIOA->BSRR=0x8000;break;}
 M.tail=t+len;}

int main(void){
 FL_ACR=0x32;RCC_CR|=0x10000;int hse=0;for(int i=0;i<200000;i++)if(RCC_CR&0x20000){hse=1;break;}
 RCC_CFGR=hse?0x1D8400:0x388400;RCC_CR|=0x1000000;while(!(RCC_CR&0x2000000));RCC_CFGR|=2;while((RCC_CFGR&0xC)!=8);
 RCC_AHBENR=0x15;RCC_APB2ENR=0x103D;RCC_APB1ENR=5; // DMA; порты и SPI1; TIM2 и TIM4
 AFIO_MAPR=0x2000000;                        // SWD остаётся включённым
 GPIOA->ODR=0xFF6F;GPIOA->CRL=0x34444440;GPIOA->CRH=0x34444444; // PA7 (J2) выход, TP11..13 входы
 GPIOB->ODR=0xFFFF;GPIOB->CRL=0x33333333;GPIOB->CRH=0x88883344;
 GPIOC->ODR=0xFFFF;GPIOC->CRH=0x33300000;
 SCB_DEMCR|=0x1000000;DWT_CNT=0;DWT_CTRL|=1;
 for(uint32_t i=0;i<sizeof M/4;i++)((vu32*)&M)[i]=0;
 M.clkhz=hse?72000000:64000000;
 // по важности: 1 кГц, конец посылки, новая посылка, кнопки
 SCB_SHPR3=0xF0000000;NVIC_IPR(30)=0;NVIC_IPR(13)=0x10;NVIC_IPR(28)=0x40;
 ST_LOAD=71999;ST_VAL=0;ST_CTRL=7;
 TIM4->PSC=71;TIM4->ARR=499;TIM4->EGR=1;TIM4->SR=0;TIM4->DIER=1;TIM4->CR1=1;
 NVIC_ISER0=1u<<13|1u<<28|1u<<30;
 __asm volatile("cpsie i");
 lcd_init();
 lcd_fill(0,0,320,240,0);
 text(112,88,"DSO138 test",CL_YELLOW,0,0);text(112,120,"Жду ESP...",CL_WHITE,0,0);
 M.lcd=lcd_id;M.ver=MOST_VER
#ifdef RAMFW
  |0x100
#endif
 ;M.epoch=1+DWT_CNT%1000003;__asm volatile("dmb");M.magic=MOST_MAGIC;
 uint32_t hb=0,th=M.ms;int gone=1;
 for(;;){
  run();
  if(mode==2&&fh-ft<NB)make();
  if(M.hb!=hb){hb=M.hb;th=M.ms;if(gone)gone=0;}
  else if(!gone&&M.ms-th>4000){gone=1;lcd_fill(0,104,320,32,CL_RED);text(80,112,"Нет связи с ESP, жду",CL_WHITE,CL_RED,0);M.epoch=M.epoch+1;}
 }}

void reset(void){
#ifndef RAMFW
 uint32_t*s=&_sidata,*d=&_sdata;while(d<&_edata)*d++=*s++;
#else
 uint32_t*d;
#endif
 for(d=&_sbss;d<&_ebss;)*d++=0;
 main();for(;;);}
static void fault(void){__asm volatile("cpsid i");for(;;);}   // часы встанут, ESP увидит это и перезапустит DSO
__attribute__((section(".vec"),used,aligned(256))) void(*const vec[47])(void)={(void(*)(void))&_estack,reset,fault,fault,fault,fault,fault,0,0,0,0,fault,fault,0,fault,isr_systick,
 [16 ... 28]=fault,isr_dma,[30 ... 43]=fault,isr_tim2,fault,isr_tim4};
