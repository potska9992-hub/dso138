// Прошивка осциллографа DSO138, версия 1.0
#include "stm32.h"
#include "lcd.h"
#include <math.h>
#include <string.h>
#define FW_VER "1.0"
#define N 1024            // точек в кадре
#define PRE 512           // из них до триггера
#define TB_DMA 14         // с этой развёртки (20 мс) кадрами, медленнее прокрутка
enum{TB_20US=23,TB_10US=24,TB_MAX=24};
enum{AUTO,NORM,SING};
enum{F_TB,F_MODE,F_EDGE,F_LVL,F_HPOS,F_VPOS,F_NUM};
enum{DONE=1,TRIGD=2,HOLD=4,ROLL=8,SINGLE=0x20,STARTED=0x80};
enum{D_CLEAR=1,D_PANEL=2,D_TRACE=4};

// ---- таблицы
static const uint16_t t_psc[24]={36000,36000,36000,36000,36000,36000,36000,36000,36000,36000,36000,9,9,9,9,9,9,9,9,9,9,9,9,9};
static const uint16_t t_arr[24]={40000,16000,8000,4000,1600,800,400,160,80,40,16,32000,16000,6400,3200,1600,640,320,160,64,32,16,16,16};
static const float t_rate[24]={.05f,.125f,.25f,.5f,1.25f,2.5f,5,12.5f,25,50,125,250,500,1250,2500,5000,12500,25000,50000,125000,250000,500000,1250000,2500000};
static const char s_tb[24][6]={"500s","200s","100s","50s","20s","10s","5s","2s","1s","0.5s","0.2s","0.1s","50ms","20ms","10ms","5ms","2ms","1ms","0.5ms","0.2ms","0.1ms","50us","20us","10us"};
static const char s_vs[9][5]={"5V","2V","1V","0.5V","0.2V","0.1V","50mV","20mV","10mV"};
static const uint16_t t_vs2[9]={500,200,100,50,20,10,5,2,1}; // масштаб x2
static const char s_cpl[3][4]={"DC","AC","GND"};
static const char s_mode[3][5]={"AUTO","NORM","SING"};
static const char s_unit[7][4]={"Hz","KHz","MHz","GHz","s","ms","us"};
static const int16_t t_focus[3][4]={{110,221,50,18},{191,221,40,18},{256,221,16,18}};
static const uint8_t ic_right[7]={0xF8,0xFC,0xFE,0xFF,0xFE,0xFC,0xF8};
static const uint8_t ic_left[7]={0x1F,0x3F,0x7F,0xFF,0x7F,0x3F,0x1F};
static const uint8_t ic_edge[2][10]={{0xF8,0x18,0x18,0x18,0x5A,0x3C,0x18,0x18,0x18,0x1F},{0x1F,0x18,0x18,0x18,0x3C,0x5A,0x18,0x18,0x18,0xF8}};

// ---- состояние
typedef struct{int16_t tb,hpos,vsen,cpl,vpos,mode,edge,lvl,ofs,meas;}Set;
static const Set defset={18,(N-300)/2,7,0,0,AUTO,0,0,0,0};
static Set S;
static volatile uint16_t raw[N];
static int16_t disp[N],tmp[N+8];
static volatile uint16_t flags,dflags;
static volatile uint32_t ms;
static volatile uint16_t cap_delay;        // мс до следующего запуска кадра
static volatile uint8_t cap_start,key_tick=1;
static const volatile uint16_t*volatile rawp;   // первая точка кадра в raw
static int16_t*volatile rollp;             // куда писать в прокрутке
static int16_t*volatile dispp;             // начало кадра в disp
static volatile uint16_t trig_at,cap_avg;
static uint8_t focus;
static int8_t save_wait;static uint32_t save_t;
static struct{int16_t max,min,avg,pp,rms;uint8_t ok,freq_ok;uint8_t fu,tu;float f,t,pw,duty;}M;

void delay_ms(uint32_t n){uint32_t t=ms;while(ms-t<=n);}
static int clamp(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
static void update(int f){__asm volatile("cpsid i");dflags|=f;__asm volatile("cpsie i");}
static void set_level_pwm(void){TIM4->CCR3=S.lvl+0x800+S.ofs*4;}

// ---- захват
static void set_timebase(void){TIM2->PSC=t_psc[S.tb-1]-1;TIM2->ARR=t_arr[S.tb-1]-1;TIM2->CCR2=(t_arr[S.tb-1]-1)>>1;}
static void capture_start(void){
 __asm volatile("cpsid i");flags&=~(DONE|TRIGD|ROLL|SINGLE);__asm volatile("cpsie i");
 if(flags&HOLD)return;
 TIM2->CR1&=~1;TIM1->DIER&=~6;
 DMA1_1->CCR&=~1;DMA1_1->CCR&=~6;DMA_IFCR=0xF;
 ADC1->CR1&=~0x20;ADC1->SR=~2u;
 int fast=S.tb>=TB_DMA;
 DMA1_1->CMAR=(uint32_t)raw;DMA1_1->CNDTR=N;DMA1_1->CCR|=4;   // прерывание на середине: набрана предыстория
 rawp=raw;rollp=disp;
 TIM1->CCR2=N;TIM1->SR=~6u;
 if(fast&&S.mode==AUTO)TIM1->DIER|=4;                         // AUTO: конец кадра и без триггера
 set_timebase();
 if(fast)ADC1->CR2|=0x100;else{ADC1->CR1|=0x20;ADC1->CR2&=~0x100;}
 if(S.edge)TIM1->CCER&=~2;else TIM1->CCER|=2;
 __asm volatile("cpsid i");flags|=STARTED;__asm volatile("cpsie i");
 if(fast)DMA1_1->CCR|=1;
 TIM1->CNT=0;TIM2->CR1|=1;}
// промежуточные точки между соседними выборками (x100000)
static inline int ip(int a,int b,int c,int d,const int32_t*k){return(a*k[0]+b*k[1]+c*k[2]+d*k[3])/100000;}
static const int32_t K1[4]={-7867,93549,17700,-4425},K2[4]={-7955,70800,43310,-4425},K3[4]={-4425,43310,70800,-7955},K4[4]={-4425,17700,93549,-7867},K5[4]={-7867,93549,17700,0};
static void frame_ready(void){          // вызывается в прерывании
 GPIOA->BSRR=0x8000;
 if(flags&TRIGD){rawp=raw+(N-PRE+trig_at)%N;if(S.mode==SING)flags|=SINGLE;}
 if((flags&HOLD)&&(flags&SINGLE)){flags&=~SINGLE;dflags|=D_PANEL;}
 const volatile uint16_t*p=rawp;uint32_t sum=0;
 for(int i=0;i<N;i++){sum+=raw[i];}
 int a=(sum/N)>>2;cap_avg=a;
 if(S.tb<TB_20US){for(int i=0;i<N;i++){disp[i]=*p++>>2;if(p==raw+N)p=raw;}}
 else{
  for(int i=0;i<N;i++){tmp[i]=(int)(*p++>>2)-a;if(p==raw+N)p=raw;}
  int16_t*t=tmp,*o=disp;
  for(int i=0;i<N/5;i++,o+=5){
   o[0]=t[2]+a;
   if(S.tb==TB_10US){o[1]=ip(t[1],t[2],t[3],t[4],K1)+a;o[2]=ip(t[1],t[2],t[3],t[4],K2)+a;o[3]=ip(t[1],t[2],t[3],t[4],K3)+a;o[4]=ip(t[1],t[2],t[3],t[4],K4)+a;t+=1;}
   else{o[1]=ip(t[1],t[2],t[3],t[4],K2)+a;o[2]=ip(t[1],t[2],t[3],t[4],K4)+a;o[3]=ip(t[2],t[3],t[4],0,K5)+a;o[4]=ip(t[2],t[3],t[4],t[5],K3)+a;t+=2;}}}
 dispp=disp;
 if(flags&SINGLE){flags=(flags|HOLD)&~SINGLE;dflags|=D_PANEL;}}
void isr_dma1_1(void){
 uint32_t f=DMA_ISR;
 if(f&2)DMA_IFCR=2;
 if(f&4){DMA_IFCR=4;DMA1_1->CCR&=~4;TIM1->SR=~2u;TIM1->DIER|=2;TIM1->CCER|=1;}} // ждём триггер
void isr_adc(void){
 if(ADC1->SR&2){ADC1->SR=~2u;*rollp=(ADC1->DR&0xFFFF)>>2;if(rollp+1>=disp+N)rollp=disp;else rollp++;flags|=ROLL;}}
void isr_tim1(void){
 if(TIM1->SR&2){
  trig_at=TIM1->CCR1;TIM1->DIER&=~2;TIM1->CCER&=~1;TIM1->CCR2=trig_at+N-PRE;TIM1->SR=~4u;
  if(S.tb>=TB_DMA||S.mode!=AUTO)TIM1->DIER|=4;
  flags|=TRIGD;TIM1->SR=~2u;GPIOA->BRR=0x8000;}
 if(TIM1->SR&4){
  DMA1_1->CCR&=~1;TIM1->SR=~4u;TIM1->DIER&=~4;TIM2->CR1&=~1;
  frame_ready();flags|=DONE;}}
void isr_systick(void){
 static uint8_t k;ms++;
 if(++k>=10){k=0;key_tick=1;}
 if(cap_delay&&!--cap_delay)cap_start=1;}

// ---- измерения
static void measure(void){
 int max=0,min=0xFFF,sum=0;uint32_t sq=0;
 for(int i=0;i<N;i++){int d=disp[i]-S.ofs;if(d>max)max=d;if(d<min)min=d;sum+=d;sq+=(d-512)*(d-512);}
 int avg=sum/N;
 M.ok=max<0xFFD&&min>3;M.max=max-512;M.min=min-512;M.avg=avg-512;M.pp=max-min;M.rms=(int)sqrtf((float)sq/N);
 int hi=disp[0]-S.ofs>511,rise=0,fall=0,r1=0,rl=0,f1=0,fl=0,hs=0;
 for(int i=0;i<N;i++){int d=disp[i]-S.ofs;
  if(hi){if(d<=avg-8){if(!fall++)f1=i;fl=i;if(rise)hs+=i-rl;hi=0;}}
  else if(d>=avg+8){if(!rise++)r1=i;rl=i;hi=1;}}
 M.freq_ok=rise>1||fall>1;
 if(!M.freq_ok)return;
 int n,w;
 if(hi){n=rise-1;w=rl-r1;}else{n=fall-1;w=fl-f1;if(r1<f1)hs+=r1-f1;}
 float rate=t_rate[S.tb-1];
 M.f=(float)n/w*rate;M.t=1/M.f;M.pw=(float)hs/n/rate;M.duty=(float)hs/w*100;
 M.fu=0;while(M.f>=1000&&M.fu<3){M.f/=1000;M.fu++;}
 M.tu=4;while(M.t<0.01f&&M.tu<6){M.t*=1000;M.pw*=1000;M.tu++;}}

// ---- числа в текст
static void volts(int v,char*o,int level){ // v в точках экрана
 int k=S.vsen-4;uint32_t m=(uint32_t)(v<0?-v:v)*825u*t_vs2[k]/2048u;char sg=v<0?'-':' ';char d[5];
 for(int i=4;i>=0;i--){d[i]='0'+m%10;m/=10;}
 if(S.vsen<10){o[0]=sg;o[1]=d[0];o[2]=d[1];o[3]='.';o[4]=d[2];o[5]=d[3];o[6]='V';o[7]=0;
  if(o[1]=='0'){if(level)o[1]=' ';else{o[1]=sg;o[0]=' ';}}}
 else{o[0]=' ';o[1]=d[1];o[2]=d[2];o[3]=d[3];o[4]=d[4];o[5]='m';o[6]='V';o[7]=0;
  int i=1;while(i<4&&o[i]=='0')o[i++]=' ';o[i-1]=sg;}}
static char*fnum(float v,int dec,char*o){  // " 1.000"
 char b[12];int n=0;uint32_t i=(uint32_t)v;int p=1;float r=v-i;for(int k=0;k<dec;k++){p*=10;r*=10;}uint32_t f=(uint32_t)r;
 *o++=' ';do{b[n++]='0'+i%10;i/=10;}while(i);while(n)*o++=b[--n];*o++='.';
 for(p/=10;p;p/=10)*o++='0'+f/p%10;
 *o=0;return o;}

// ---- экран
static void grid(void){
 for(int i=1;i<12;i++)lcd_fill(i*25+10,17,1,200,C_GRID);
 for(int i=1;i<8;i++)lcd_fill(10,i*25+17,300,1,C_GRID);
 lcd_fill(10,17,300,1,C_FRAME);lcd_fill(10,217,300,1,C_FRAME);lcd_fill(10,17,1,200,C_FRAME);lcd_fill(310,17,1,200,C_FRAME);
 for(int i=1;i<60;i++)lcd_fill(i*5+10,115,1,5,C_GRID);
 for(int i=1;i<40;i++)lcd_fill(158,i*5+17,5,1,C_GRID);}
static uint8_t ty[2][299],tl[2][299],tcur;
static void trace_put(int k,uint16_t c){for(int i=0;i<299;i++)if(tl[k][i])lcd_fill(11+i,ty[k][i],1,tl[k][i],c);}
static void trace(void){
 int k=tcur^1;int16_t*p=dispp+S.hpos;if(p>=disp+N)p-=N;
 int ofs=S.vpos-S.ofs,prev=clamp(*p+ofs,412,611);
 for(int i=0;i<299;i++){int v=clamp(*p+ofs,412,611);int hi=v>prev?v:prev,lo=v<prev?v:prev;prev=v;
  ty[k][i]=117-(hi-512);tl[k][i]=hi-lo+1;if(++p>=disp+N)p=disp;}
 trace_put(tcur,C_BLACK);grid();tcur=k;trace_put(k,C_YELLOW);}
static void rect(int x,int y,int w,int h,uint16_t c){lcd_fill(x,y,w-1,1,c);lcd_fill(x,y+h-1,w,1,c);lcd_fill(x,y,1,h-1,c);lcd_fill(x+w-1,y,1,h-1,c);}
static void panel(void){
 static int vm=117,lm=117,hx=110,hw=1;char b[12];int y;
 lcd_fill(0,218,320,22,C_BLACK);
 lcd_text(16,225,s_vs[S.vsen-4],C_YELLOW,0);lcd_text(60,225,s_cpl[S.cpl],C_YELLOW,0);
 lcd_text(115,225,s_tb[S.tb-1],C_GREEN,0);lcd_text(195,225,s_mode[S.mode],C_PINK,0);lcd_bits(260,227,ic_edge[S.edge],10,C_PINK,0);
 if(focus<3)rect(t_focus[focus][0],t_focus[focus][1],t_focus[focus][2],t_focus[focus][3],C_CYAN);
 lcd_text(14,0,"        ",0,0);
 if(flags&HOLD)lcd_text(14,0,"HOLD",C_RED,0);else lcd_text(14,0,"Running",C_GREEN,0);
 lcd_bits(2,vm-3,ic_right,7,0,0);
 y=clamp(117-S.vpos,17,217);lcd_bits(2,y-3,ic_right,7,focus==F_VPOS?C_CYAN:C_YELLOW,0);vm=y;
 lcd_fill(hx,8,hw,5,0);
 lcd_fill(107,6,1,8,C_GREEN);lcd_fill(107,6,4,1,C_GREEN);lcd_fill(107,14,4,1,C_GREEN);
 lcd_fill(213,6,1,8,C_GREEN);lcd_fill(210,6,4,1,C_GREEN);lcd_fill(210,14,4,1,C_GREEN);lcd_fill(110,10,101,1,C_GREEN);
 hx=110+S.hpos*101/N;hw=300*101/N;lcd_fill(hx,8,hw,5,focus==F_HPOS?C_CYAN:C_GREEN);
 lcd_bits(311,lm-3,ic_left,7,0,0);
 y=clamp(117-((S.lvl>>2)+S.vpos),17,217);lcd_bits(311,y-3,ic_left,7,focus==F_LVL?C_CYAN:C_PINK,0);lm=y;
 volts(S.lvl>>2,b,1);lcd_text(240,0,b,C_LRED,0);}
static void draw(void){
 __asm volatile("cpsid i");int f=dflags;dflags=0;__asm volatile("cpsie i");
 if(f&D_CLEAR){lcd_fill(0,0,320,240,0);grid();}
 if(f&D_PANEL)panel();
 if(f&D_TRACE)trace();}
static void row(int y,const char*n,int v,uint16_t c){char b[12];lcd_text(205,y,n,C_TEXT,0);volts(v,b,0);lcd_text(247,y,b,c,0);}
static void val(int i,int y,const char*b){static uint8_t len[4];int n=strlen(b);if(n<len[i])lcd_fill(57,y,len[i]*8,16,0);len[i]=n;lcd_text(57,y,b,C_TEXT,0);}
static void draw_measure(void){
 static uint8_t blank;uint16_t c=M.ok?C_TEXT:C_RED;char b[20];
 row(20,"Vmax:",M.max,c);row(36,"Vmin:",M.min,c);row(52,"Vavr:",M.avg,c);row(68,"Vpp:",M.pp,c);row(84,"Vrms:",M.rms,c);
 lcd_text(15,20,"Freq:",C_TEXT,0);lcd_text(15,36,"Cycl:",C_TEXT,0);lcd_text(15,52,"PW:",C_TEXT,0);lcd_text(15,68,"Duty:",C_TEXT,0);
 if(!M.freq_ok){if(!blank){lcd_fill(57,20,120,70,0);blank=1;}for(int i=0;i<4;i++)lcd_text(57,20+16*i,"----",C_TEXT,0);return;}
 blank=0;
 strcpy(fnum(M.f,3,b),s_unit[M.fu]);val(0,20,b);
 strcpy(fnum(M.t,3,b),s_unit[M.tu]);val(1,36,b);
 strcpy(fnum(M.pw,3,b),s_unit[M.tu]);val(2,52,b);
 strcpy(fnum(M.duty,1,b)," %");lcd_text(57,68,b,C_TEXT,0);}

// ---- память настроек и кадра
#define PG_SET 0x0800F000u   // 2 страницы по 1 КБ
#define PG_WAVE 0x0800E000u  // 2 КБ точки, следом настройки
#define MAGIC 0x5D38
#define REC 12               // полуслов в записи: метка, 10 настроек, сумма
static int fl_wait(void){while(FL_SR&1);int e=FL_SR&0x14;FL_SR=0x34;return e;}
static void fl_unlock(void){if(FL_CR&0x80){FL_KEYR=0x45670123;FL_KEYR=0xCDEF89AB;}}
static int fl_erase(uint32_t a){fl_wait();FL_CR=2;FL_AR=a;FL_CR=0x42;int e=fl_wait();FL_CR=0;return e;}
static int fl_write(uint32_t a,const void*d,int n){const uint16_t*s=d;int e=fl_wait();FL_CR=1;while(n--){REG16(a)=*s;e|=fl_wait();if(REG16(a)!=*s)e|=1;a+=2;s++;}FL_CR=0;return e;}
static uint16_t csum(const uint16_t*p){uint16_t s=0x1D5;for(int i=0;i<REC-1;i++)s=(s<<1|s>>15)+p[i];return s==0xFFFF?0:s;}
static uint32_t rec_next;
static void fix(void){S.tb=clamp(S.tb,1,TB_MAX);S.hpos=clamp(S.hpos,0,N-301);S.vsen=clamp(S.vsen,4,12);S.cpl=clamp(S.cpl,0,2);S.vpos=clamp(S.vpos,-500,500);
 S.mode=clamp(S.mode,0,2);S.edge=clamp(S.edge,0,1);S.lvl=clamp(S.lvl,-1200,1200);S.ofs=clamp(S.ofs,-500,500);S.meas&=1;}
static int rec_ok(uint32_t a){const uint16_t*p=(const uint16_t*)a;return p[0]==MAGIC&&p[REC-1]==csum(p);}
static int rec_blank(uint32_t a){const uint16_t*p=(const uint16_t*)a;for(int i=0;i<REC;i++)if(p[i]!=0xFFFF)return 0;return 1;}
#define PER (1024/(REC*2))
// записи идут по кругу через две страницы, последняя запись перед пустым местом свежая
static uint32_t slot(int i){return PG_SET+(i/PER)*1024+(i%PER)*REC*2;}
static void set_load(void){
 int last=-1;
 for(int i=0;i<2*PER;i++)if(rec_ok(slot(i))&&rec_blank(slot((i+1)%(2*PER))))last=i;
 if(last>=0){memcpy(&S,(void*)(slot(last)+2),sizeof S);rec_next=(last+1)%(2*PER);}
 else{S=defset;fl_unlock();fl_erase(PG_SET);fl_erase(PG_SET+1024);rec_next=0;}
 fix();}
static void set_save(void){
 uint16_t r[REC];r[0]=MAGIC;memcpy(r+1,&S,sizeof S);r[REC-1]=csum(r);
 fl_unlock();uint32_t a=slot(rec_next);
 if(!rec_blank(a))fl_erase(a&~1023u);
 fl_write(a,r,REC);rec_next=(rec_next+1)%(2*PER);
 uint32_t b=slot(rec_next);if(!rec_blank(b))fl_erase(b&~1023u);}   // следующее место всегда пустое
static void changed(void){save_wait=1;save_t=ms;}
static void wave_save(void){
 lcd_text(14,0,"Saving ",C_ORANGE,0);fl_unlock();
 int e=fl_erase(PG_WAVE)|fl_erase(PG_WAVE+1024)|fl_erase(PG_WAVE+2048);
 uint16_t r[REC];r[0]=MAGIC;memcpy(r+1,&S,sizeof S);r[REC-1]=csum(r);
 if(!e)e=fl_write(PG_WAVE,disp,N);
 if(!e)e=fl_write(PG_WAVE+2048,r,REC);
 if(e){lcd_text(14,0,"Failed ",C_RED,0);delay_ms(1500);}
 update(D_PANEL);}
static void hold(void){__asm volatile("cpsid i");flags|=HOLD;TIM2->CR1&=~1;__asm volatile("cpsie i");}
static void wave_load(void){
 if(!rec_ok(PG_WAVE+2048))return;                 // ничего не сохранено
 lcd_text(14,0,"Loading",C_ORANGE,0);hold();
 int16_t vs=S.vsen,cp=S.cpl,me=S.meas;
 memcpy(&S,(void*)(PG_WAVE+2050),sizeof S);S.meas=me;fix();(void)vs;(void)cp;
 memcpy(disp,(void*)PG_WAVE,sizeof disp);dispp=disp;
 update(D_PANEL|D_TRACE);}

// ---- кнопки: 1 SEL, 2 минус, 4 плюс, 8 OK
enum{K_NONE,K_OK,K_INC,K_DEC,K_SEL,K_OKH,K_INCH,K_DECH,K_SAVE,K_LOAD,K_RESET};
static uint8_t key_deb=2;
static int key_code(int k){return k==8?K_OK:k==4?K_INC:k==2?K_DEC:k==1?K_SEL:k==5?K_SAVE:k==3?K_LOAD:K_NONE;}
static int key_hold(int k){return k==8||k==1?K_OKH:k==4?K_INCH:k==2?K_DECH:k==6?K_RESET:K_NONE;}
static int adc2(int ch){ADC2->SQR3=ch;ADC2->CR2|=1;while(!(ADC2->SR&2));return ADC2->DR&0xFFFF;}
static int sw3(int v){return v>0x900?2:v>0x300?1:0;}
static int key_scan(void){
 static uint8_t prev,held;static uint16_t cnt,hcnt,hchk=30;static int8_t pvs=-1,pcp=-1;int ev=K_NONE;
 int k=~(GPIOB->IDR>>12)&15;
 if(!k||k!=prev){if(prev)ev=key_code(prev);prev=k;cnt=hcnt=0;hchk=30;held=0;}
 else if(++cnt==key_deb+3){cnt=key_deb;
  if(++hcnt==hchk){if(!held){ev=key_hold(k);held=1;hchk=hcnt+20;}else{ev=key_code(k);hchk=hcnt+1;}}}
 int v=4+3*sw3(adc2(2))+sw3(adc2(1));if(v!=pvs){pvs=v;S.vsen=clamp(v,4,12);update(D_PANEL);}
 v=2-sw3(adc2(3));if(v!=pcp){pcp=v;S.cpl=v;update(D_PANEL);}
 return ev;}
static void step(int d){   // короткое нажатие + или -
 switch(focus){
 case F_TB:S.tb=clamp(S.tb+d,1,TB_MAX);if(S.tb<(d>0?TB_DMA:TB_DMA-1))set_timebase();else capture_start();
  if(d>0)key_deb=S.tb>=10&&S.tb<14?5:2;
  break;
 case F_MODE:S.mode=clamp(S.mode+d,0,2);capture_start();break;
 case F_EDGE:S.edge=clamp(S.edge+d,0,1);break;
 case F_LVL:S.lvl=clamp(S.lvl+2*d,-1200,1200);set_level_pwm();break;
 case F_HPOS:S.hpos=clamp(S.hpos-d,0,N-301);update(D_TRACE);break;
 case F_VPOS:S.vpos=clamp(S.vpos+d,-500,500);update(D_TRACE);break;}
 changed();update(D_PANEL);}
static void step_fast(int d){
 if(focus==F_HPOS)S.hpos=clamp(S.hpos-20*d,0,N-301);
 else if(focus==F_VPOS)S.vpos=clamp(S.vpos+10*d,-500,500);
 else if(focus==F_LVL){S.lvl=clamp(S.lvl+40*d,-1200,1200);set_level_pwm();}
 changed();update(D_PANEL);}
static void key(int k){
 switch(k){
 case K_OK:if(flags&HOLD){__asm volatile("cpsid i");flags&=~HOLD;__asm volatile("cpsie i");capture_start();}else hold();update(D_PANEL);break;
 case K_INC:step(1);break;case K_DEC:step(-1);break;
 case K_SEL:focus=(focus+1)%F_NUM;update(D_PANEL);break;
 case K_INCH:step_fast(1);break;case K_DECH:step_fast(-1);break;
 case K_OKH:
  if(focus==F_TB){S.meas^=1;if(!S.meas){lcd_fill(205,20,100,80,0);lcd_fill(15,20,140,70,0);}changed();}
  else if(focus==F_LVL){S.lvl=(M.max+M.min)/2*4;set_level_pwm();update(D_PANEL);changed();}
  else if(focus==F_HPOS){S.hpos=(N-300)/2;update(D_PANEL);changed();}
  else if(focus==F_VPOS){S.ofs=clamp(cap_avg-512,-500,500);changed();}
  break;
 case K_SAVE:wave_save();break;case K_LOAD:wave_load();break;
 case K_RESET:{int v=S.vsen,c=S.cpl;S=defset;S.vsen=v;S.cpl=c;(void)v;changed();cap_start=1;}break;}}

// ---- запуск
static void clock_init(void){
 FL_ACR=0x32;RCC_CR|=0x10000;int hse=0;for(int i=0;i<200000;i++)if(RCC_CR&0x20000){hse=1;break;}
 // 72 МГц от кварца 8 МГц; без кварца 64 МГц от внутреннего генератора
 RCC_CFGR=hse?0x1D8400:0x388400;RCC_CR|=0x1000000;while(!(RCC_CR&0x2000000));
 RCC_CFGR|=2;while((RCC_CFGR&0xC)!=8);
 RCC_AHBENR=0x15;RCC_APB1ENR=7;RCC_APB2ENR=0x4E3D;}
static void hw_init(void){
 clock_init();
 AFIO_MAPR=0x2000000;                       // SWD остаётся включённым
 GPIOA->ODR=0xFFFF;GPIOA->CRL=0xB4444440;GPIOA->CRH=0x344444B4;
 GPIOB->ODR=0xFFFF;GPIOB->CRL=0x33333333;GPIOB->CRH=0x888833BB;
 GPIOC->ODR=0xFFFF;GPIOC->CRH=0x33300000;GPIOD->CRL=0x44;
 ST_LOAD=71999;ST_VAL=0;ST_CTRL=7;
 // TIM3: тестовый меандр 1 кГц на PA7
 TIM3->CR1=0x80;TIM3->CCMR1=0x3000;TIM3->CCER=0x10;TIM3->PSC=3599;TIM3->ARR=9;TIM3->CCR2=5;TIM3->CR1=0x81;
 // TIM4: PB8 уровень триггера, PB9 накачка минусового питания
 TIM4->CR1=0x80;TIM4->CCMR2=0x6060;TIM4->CCER=0x1100;TIM4->PSC=0;TIM4->ARR=0xFFF;TIM4->CCR3=0x7FF;TIM4->CCR4=0x3FF;TIM4->CR1=0x81;}
static void cap_init(void){
 // TIM2 задаёт темп, TIM1 считает точки и ловит триггер на PA8
 TIM1->CR1=0x80;TIM1->SMCR=0x17;TIM1->CCMR1=0x3001;TIM1->CCER=0x11;TIM1->PSC=0;TIM1->ARR=0xFFFF;TIM1->CR1=0x81;
 TIM2->CR1=0x80;TIM2->CR2=0x50;TIM2->CCMR1=0x6000;TIM2->CCER=0x10;TIM2->PSC=8;TIM2->ARR=9;TIM2->CCR2=5;
 ADC1->CR1=0;ADC1->CR2=0x160101;delay_ms(1);ADC1->CR2|=8;while(ADC1->CR2&8);ADC1->CR2|=4;while(ADC1->CR2&4);ADC1->SMPR2=0;ADC1->SQR3=0;
 ADC2->CR1=0;ADC2->CR2=1;delay_ms(1);ADC2->CR2|=8;while(ADC2->CR2&8);ADC2->CR2|=4;while(ADC2->CR2&4);
 DMA1_1->CPAR=0x4001244C;DMA1_1->CMAR=(uint32_t)raw;DMA1_1->CNDTR=N;DMA1_1->CCR=0x25A0;
 NVIC_ISER0=1u<<11|1u<<18|1u<<27;}
int main(void){
 hw_init();__asm volatile("cpsie i");
 lcd_init();
 lcd_fill(0,0,320,240,0);
 lcd_text(24,50,"DSO138",C_CYAN,0);lcd_text(24,100,"FW: " FW_VER,C_WHITE,0);
 lcd_text(24,140,"TFT Controller:",C_WHITE,0);lcd_text(152,140,lcd_id==0x9341?"9341":"9325",C_WHITE,0);lcd_text(24,180,"Booting...",C_WHITE,0);
 for(int i=0;i<2;i++){GPIOA->BRR=0x8000;delay_ms(150);GPIOA->BSRR=0x8000;delay_ms(150);}
 set_load();set_level_pwm();cap_init();dispp=rollp=disp;for(int i=0;i<N;i++)disp[i]=0;
 delay_ms(700);
 update(D_CLEAR|D_PANEL);cap_start=1;
 for(;;){
  draw();
  int f=flags;
  if((f&STARTED)&&S.meas)draw_measure();
  if(cap_start){cap_start=0;capture_start();}
  if(key_tick){key_tick=0;int k=key_scan();if(k)key(k);}
  if(!cap_delay&&(f&DONE)){measure();update(D_TRACE);if(S.tb<19)capture_start();else cap_delay=40;}
  if(f&ROLL){measure();__asm volatile("cpsid i");flags&=~ROLL;__asm volatile("cpsie i");if(S.mode==AUTO||(flags&TRIGD)){dispp=rollp;update(D_TRACE);}}
  if(save_wait&&ms-save_t>1000){save_wait=0;set_save();}
 }}
// ---- старт контроллера
extern uint32_t _sidata,_sdata,_edata,_sbss,_ebss,_estack;
void reset(void){uint32_t*s=&_sidata,*d=&_sdata;while(d<&_edata)*d++=*s++;for(d=&_sbss;d<&_ebss;)*d++=0;main();for(;;);}
static void fault(void){for(;;);}
__attribute__((section(".vec"),used)) void(*const vec[16+43])(void)={(void(*)(void))&_estack,reset,fault,fault,fault,fault,fault,0,0,0,0,fault,fault,0,fault,isr_systick,
 [16 ... 26]=fault,isr_dma1_1,[28 ... 33]=fault,isr_adc,[35 ... 42]=fault,isr_tim1,[44 ... 58]=fault};
