// Змейка для DSO138. Проверочная прошивка: экран, кнопки, светодиод. Флеш не трогает, SWD не выключает.
#include "../fw/stm32.h"
#include "../fw/lcd.h"
#include "../fw/font.h"
#include "font_ru.h"
#define CELL 10
#define GW 31
#define GH 21
#define GX 5
#define GY 27
enum{SEL=1,DEC=2,INC=4,OK=8};
static uint8_t body[GW*GH][2],used[GH][GW];
static int head,len,dir,ndir,fx,fy,score,best,level=2,grow;
static uint32_t seed=1;
extern uint32_t _sidata,_sdata,_edata,_sbss,_ebss,_estack;

void delay_ms(uint32_t n){while(n--)while(!(ST_CTRL&0x10000));}
static uint32_t rnd(void){seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;return seed;}
static void led(int on){if(on)GPIOA->BRR=0x8000;else GPIOA->BSRR=0x8000;}
// текст UTF-8, русский и латиница
static int text(int x,int y,const char*s,uint16_t fg,uint16_t bg){
 while(*s){unsigned c=(uint8_t)*s++;if(c>=0xC0)c=(c&0x1F)<<6|(*s++&0x3F);
  const uint8_t*g=c<127&&c>31?font8x16[c-32]:c>=0x410&&c<0x450?font_ru[c-0x410]:c==0x401?font_ru[64]:c==0x451?font_ru[65]:font8x16[0];
  lcd_bits(x,y,g,16,fg,bg);x+=8;}
 return x;}
static int width(const char*s){int n=0;for(;*s;s++)if((*s&0xC0)!=0x80)n++;return n*8;}
static void center(int y,const char*s,uint16_t fg,uint16_t bg){text((320-width(s))/2,y,s,fg,bg);}
static int num(int x,int y,int v,int w,uint16_t fg){char b[8];b[w]=0;for(int i=w-1;i>=0;i--){b[i]=v||i==w-1?'0'+v%10:' ';v/=10;}return text(x,y,b,fg,0);}

static void cell(int x,int y,uint16_t c){lcd_fill(GX+x*CELL,GY+y*CELL,CELL,CELL,0);if(c)lcd_fill(GX+x*CELL+1,GY+y*CELL+1,CELL-2,CELL-2,c);}
static void food(void){do{fx=rnd()%GW;fy=rnd()%GH;}while(used[fy][fx]);cell(fx,fy,C_RED);lcd_fill(GX+fx*CELL+5,GY+fy*CELL,2,2,C_GREEN);}
static void bar(void){int x=text(5,5,"Счёт ",C_TEXT,0);num(x,5,score,3,C_YELLOW);x=text(112,5,"Рекорд ",C_TEXT,0);num(x,5,best,3,C_YELLOW);x=text(232,5,"Скорость ",C_TEXT,0);num(x,5,level,1,C_YELLOW);}
static void field(void){lcd_fill(0,0,320,240,0);lcd_fill(GX-3,GY-3,GW*CELL+6,2,C_CYAN);lcd_fill(GX-3,GY+GH*CELL+1,GW*CELL+6,2,C_CYAN);lcd_fill(GX-3,GY-3,2,GH*CELL+6,C_CYAN);lcd_fill(GX+GW*CELL+1,GY-3,2,GH*CELL+6,C_CYAN);bar();}

// кнопка по нажатию, с защитой от дребезга; вызывать раз в 1 мс
static int keys(void){static int st,cnt;int k=~(GPIOB->IDR>>12)&15;if(k==st){cnt=0;return 0;}if(++cnt<15)return 0;cnt=0;int n=k&~st;st=k;seed+=ST_VAL+n;return n;}
static int wait_key(void){for(;;){int k=keys();if(k)return k;delay_ms(1);}}

static void title(void){
 lcd_fill(0,0,320,240,0);
 for(int i=0;i<12;i++)lcd_fill(95+i*11,38+((i/3)&1)*11,10,10,i==11?C_YELLOW:C_GREEN);
 center(72,"З М Е Й К А",C_YELLOW,0);center(92,"проверочная прошивка DSO138",C_GRID,0);
 text(64,124,"-   повернуть влево",C_TEXT,0);text(64,144,"+   повернуть вправо",C_TEXT,0);text(56,164,"OK   старт и пауза",C_TEXT,0);text(48,184,"SEL   скорость:",C_TEXT,0);num(176,184,level,1,C_YELLOW);
 center(216,"Нажми OK",C_CYAN,0);
 for(;;){int k=wait_key();if(k&OK)return;if(k&SEL){level=level%5+1;num(176,184,level,1,C_YELLOW);}}}
static void reset_game(void){
 for(int y=0;y<GH;y++)for(int x=0;x<GW;x++)used[y][x]=0;
 head=3;len=4;dir=ndir=0;score=grow=0;field();
 for(int i=0;i<4;i++){body[i][0]=8+i;body[i][1]=GH/2;used[GH/2][8+i]=1;cell(8+i,GH/2,i==3?C_YELLOW:C_GREEN);}
 food();}
// 1 = врезалась, 2 = поле заполнено
static int step(void){
 static const int8_t dx[]={1,0,-1,0},dy[]={0,1,0,-1};
 dir=ndir;int x=body[head][0]+dx[dir],y=body[head][1]+dy[dir];
 if(!grow){int t=(head-len+1+GW*GH)%(GW*GH);used[body[t][1]][body[t][0]]=0;cell(body[t][0],body[t][1],0);}else{grow=0;len++;}
 if(x<0||y<0||x>=GW||y>=GH||used[y][x])return 1;
 cell(body[head][0],body[head][1],C_GREEN);
 head=(head+1)%(GW*GH);body[head][0]=x;body[head][1]=y;used[y][x]=1;cell(x,y,C_YELLOW);
 if(x==fx&&y==fy){grow=1;score++;if(score>best)best=score;if(len+1>=GW*GH)return 2;led(1);bar();food();}else led(0);
 return 0;}
static void play(void){
 reset_game();
 for(;;){
  int t=260-level*40-(score>60?60:score);if(t<45)t=45;      // чем длиннее, тем быстрее
  while(t--){int k=keys();if(k&DEC)ndir=(dir+3)&3;if(k&INC)ndir=(dir+1)&3;
   if(k&SEL)return;
   if(k&OK){text(136,5," ПАУЗА ",0,C_YELLOW);while(!(wait_key()&OK)){}
    lcd_fill(100,3,120,20,0);bar();}
   delay_ms(1);}
  int e=step();if(!e)continue;
  for(int i=0;i<6;i++){led(!(i&1));if(e==1)cell(body[head][0],body[head][1],i&1?C_YELLOW:C_RED);delay_ms(120);}
  led(0);lcd_fill(70,95,180,72,C_CYAN);lcd_fill(72,97,176,68,0);
  center(104,e==2?"Поле заполнено!":"Врезалась",e==2?C_GREEN:C_RED,0);int x=text(112,124,"Счёт ",C_TEXT,0);num(x,124,score,3,C_YELLOW);center(144,"OK - ещё раз",C_CYAN,0);
  while(!(wait_key()&OK)){}
  reset_game();}}

int main(void){
 FL_ACR=0x32;RCC_CR|=0x10000;int hse=0;for(int i=0;i<200000;i++)if(RCC_CR&0x20000){hse=1;break;}
 RCC_CFGR=hse?0x1D8400:0x388400;RCC_CR|=0x1000000;while(!(RCC_CR&0x2000000));RCC_CFGR|=2;while((RCC_CFGR&0xC)!=8);
 RCC_AHBENR=0x14;RCC_APB2ENR=0x3D;
 AFIO_MAPR=0x2000000;                        // SWD остаётся включённым
 GPIOA->ODR=0xFFFF;GPIOA->CRL=0x44444440;GPIOA->CRH=0x34444444;
 GPIOB->ODR=0xFFFF;GPIOB->CRL=0x33333333;GPIOB->CRH=0x88883344;
 GPIOC->ODR=0xFFFF;GPIOC->CRH=0x33300000;
 ST_LOAD=71999;ST_VAL=0;ST_CTRL=5;
 lcd_init();
 for(;;){title();play();}}

void reset(void){uint32_t*s=&_sidata,*d=&_sdata;while(d<&_edata)*d++=*s++;for(d=&_sbss;d<&_ebss;)*d++=0;main();for(;;);}
static void fault(void){for(;;);}
__attribute__((section(".vec"),used)) void(*const vec[16])(void)={(void(*)(void))&_estack,reset,fault,fault,fault,fault,fault,0,0,0,0,fault,fault,0,fault,fault};
