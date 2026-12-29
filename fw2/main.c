// Прошивка осциллографа DSO138, версия 2.0
// Осциллограф такой же, как в 1.0 (папка fw), плюс значок записи. OK на нём отдаёт экран и кнопки плате ESP32,
// а при записи сюда добавляются непрерывные замеры и живая картинка (rec.h).
#include "../fw/stm32.h"
#include "../fw/lcd.h"
#include <math.h>
#include <string.h>
#define FW_VER "2.0"
#define N 1024            // точек в кадре
#define PRE 512           // из них до триггера
#define TB_DMA 14         // с этой развёртки (20 мс) кадрами, медленнее прокрутка
#define TB_PEAK 17        // 2 мс и медленнее: замеры 250 тыс/с, на точку экрана минимум и максимум
#define TB_QUIET 19       // 0.5 мс и быстрее: во время замера экран и кнопки молчат
#define PEAK_CYC 288      // 72 МГц / 288 = 250 тыс/с
#define PEAK_RATE 250000
#define THIN 6            // разброс до 6 точек считаем шумом и рисуем среднее
enum{TB_20US=23,TB_10US=24,TB_MAX=24};
enum{AUTO,NORM,SING};
enum{F_TB,F_MODE,F_EDGE,F_ASET,F_LVL,F_REC,F_HPOS,F_VPOS,F_NUM};
enum{DONE=1,TRIGD=2,HOLD=4,ROLL=8,SINGLE=0x20,STARTED=0x80};
enum{D_CLEAR=1,D_PANEL=2,D_TRACE=4};
enum{M_SHOW=1,M_ASET=2};  // S.meas: измерения на экране, автосет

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
static const int16_t t_focus[4][4]={{110,221,50,18},{191,221,40,18},{256,221,16,18},{279,221,32,18}};
static const uint8_t ic_right[7]={0xF8,0xFC,0xFE,0xFF,0xFE,0xFC,0xF8};
static const uint8_t ic_left[7]={0x1F,0x3F,0x7F,0xFF,0x7F,0x3F,0x1F};
static const uint8_t ic_edge[2][10]={{0xF8,0x18,0x18,0x18,0x5A,0x3C,0x18,0x18,0x18,0x1F},{0x1F,0x18,0x18,0x18,0x3C,0x5A,0x18,0x18,0x18,0xF8}};

static const uint8_t ic_rec[2][14]={{0x00,0x00,0x3C,0x7E,0xFF,0xFF,0xFF,0xFF,0x7E,0x3C,0x00,0x00,0x00,0x00},{0x00,0x00,0xFF,0xFF,0x00,0x00,0xFF,0xFF,0x00,0x00,0xFF,0xFF,0x00,0x00}}; // точка и строчки меню
static const uint8_t ic_aset[3][14]={ // меандр и стрелка в обе стороны
 {0x00,0x3F,0x21,0x21,0x21,0x21,0xE1,0x00,0x10,0x30,0x7F,0x30,0x10,0x00},
 {0x00,0x0F,0x08,0x08,0x08,0x08,0xF8,0x00,0x00,0x00,0xFF,0x00,0x00,0x00},
 {0x00,0xC0,0x40,0x40,0x40,0x40,0x7C,0x00,0x08,0x0C,0xFE,0x0C,0x08,0x00}};

// ---- состояние
typedef struct{int16_t tb,hpos,vsen,cpl,vpos,mode,edge,lvl,ofs,meas;}Set;
static const Set defset={18,(N-300)/2,7,0,0,AUTO,0,0,0,0};
static Set S;
static volatile uint16_t raw[N];
// Точка записи: минимум, максимум и среднее по 10 бит
typedef uint32_t Cell;
#define CELL(lo,hi,m) ((uint32_t)(lo)|(uint32_t)(hi)<<10|(uint32_t)(m)<<20)
#define C_LO(c) ((int)((c)&1023))
#define C_HI(c) ((int)((c)>>10&1023))
#define C_M(c) ((int)((c)>>20&1023))
#include "../esp/most.h"
#define NB 5                               // посылок в очереди к ESP, это около 12 мс
// В меню записи осциллограф стоит, и его память занимает поток
static union{struct{Cell f[N],w[N];int16_t t[N+8];}s;uint32_t fr[NB][FR_SIZE/4];}U;
#define F U.s.f                            // готовый кадр
#define W U.s.w                            // запись, которая идёт сейчас
static Cell*volatile vb=F;static volatile uint16_t vs; // что показываем и с какой точки
#define tmp U.s.t                          // для расчёта 10 и 20 мкс; на медленных разброс внутри точки
static volatile uint16_t flags,dflags;
static volatile uint32_t ms;
static volatile uint16_t cap_delay;        // мс до следующего запуска кадра
static volatile uint8_t cap_start,key_tick=1;
static volatile uint16_t trig_at,cap_avg;
static uint8_t T=18;                       // рабочая развёртка, при пробах автосета не равна S.tb
static uint8_t probe;                      // автосет: номер пробы, 0 обычная работа
static uint32_t cap_t0;
static uint8_t focus,mdirty;
static int8_t save_wait;static uint32_t save_t;
static struct{int16_t max,min,avg,pp,rms;uint8_t ok,freq_ok;uint8_t fu,tu;float f,t,pw,duty,hz;}M,M0; // M0 на время проб автосета

void delay_ms(uint32_t n){uint32_t t=ms;while(ms-t<=n);}
static int clamp(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
static void update(int f){__asm volatile("cpsid i");dflags|=f;__asm volatile("cpsie i");}
static void set_level_pwm(void){TIM4->CCR3=S.lvl+0x800+S.ofs*4;}
static int auto_mode(void){return probe||S.mode==AUTO;}

// ---- медленные развёртки: быстрые замеры сжимаются в точки экрана
static uint32_t pk_k,pk_n,pk_i,pk_trig;    // замеров на точку, набрано, номер точки, точка триггера
static uint64_t pk_sum,pk_sq;static int64_t pk_sc;static uint16_t pk_mn,pk_mx;
// счётчик периодов прямо по замерам, поэтому частота верна на любой развёртке
static struct{uint32_t now,win,n,r1,rl,hs,ht;uint16_t lo,hi,mn,mx;uint8_t st,ok;}Q={.lo=2016,.hi=2080,.mn=4095};
static volatile struct{uint32_t n,w,hs;}QP;// последнее измерение: периодов, их длина и время вверху
static void q_level(int mn,int mx){int m=(mn+mx)/2,h=(mx-mn)/8;if(h<32)h=32;Q.lo=clamp(m-h,0,4095);Q.hi=clamp(m+h,0,4095);}
static void q_reset(void){Q.win=Q.now;Q.n=Q.hs=Q.ht=0;Q.mn=4095;Q.mx=0;}
static void q_publish(void){
 if(Q.n>1){QP.n=Q.n-1;QP.w=Q.rl-Q.r1;QP.hs=Q.hs;}else QP.n=0;
 Q.ok=Q.n>1;
 if(Q.mx>=Q.mn)q_level(Q.mn,Q.mx);
 q_reset();}
static uint32_t isqrt(uint32_t v){uint32_t r=0,b=1u<<30;while(b>v)b>>=2;while(b){if(v>=r+b){v-=r+b;r=(r>>1)+b;}else r>>=1;b>>=2;}return r;}
static void pk_reset(void){pk_n=0;pk_sum=pk_sq=0;pk_sc=0;pk_mn=4095;pk_mx=0;}
static void frame_done(void);
static int pk_point(void){                 // точка набрана; 1 = кадр готов
 int m=(int)(pk_sum/pk_k)>>2,lo=pk_mn>>2,hi=pk_mx>>2;
 if(hi-lo<=THIN)lo=hi=m;
 int64_t v=((int64_t)pk_sq-pk_sc*pk_sc/(int64_t)pk_k)/(int64_t)pk_k;
 int i=pk_i%N;W[i]=CELL(lo,hi,m);tmp[i]=v>0?isqrt(v):0;pk_i++;pk_reset();
 if(T<TB_DMA){flags|=ROLL;return 0;}
 if(pk_i==PRE){TIM1->SR=~2u;TIM1->DIER|=2;TIM1->CCER|=1;}
 return flags&TRIGD?pk_i>=pk_trig+(N-PRE):pk_i==N&&auto_mode();}
static int pk_feed(const volatile uint16_t*p,int n){
 while(n){
  int m=pk_k-pk_n<(uint32_t)n?(int)(pk_k-pk_n):n;uint32_t sum=0,sq=0,t=Q.now;int sc=0;uint32_t mn=4095,mx=0,st=Q.st,lo=Q.lo,hi=Q.hi;
  for(int i=0;i<m;i++){uint32_t x=p[i];
   if(x<mn)mn=x;
   if(x>mx)mx=x;
   sum+=x;int c=(int)(x>>2)-512;sc+=c;sq+=c*c;
   if(st){if(x<=lo){st=0;if(Q.n)Q.ht+=t+i-Q.rl;}}
   else if(x>=hi){st=1;if(!Q.n++)Q.r1=t+i;Q.rl=t+i;Q.hs=Q.ht;}}
  Q.st=st;Q.now=t+m;p+=m;n-=m;
  if(mn<Q.mn)Q.mn=mn;
  if(mx>Q.mx)Q.mx=mx;
  if(mn<pk_mn)pk_mn=mn;
  if(mx>pk_mx)pk_mx=mx;
  pk_sum+=sum;pk_sq+=sq;pk_sc+=sc;pk_n+=m;
  if(pk_n>=pk_k&&pk_point())return 1;}
 if(!Q.ok&&Q.mx>Q.mn+64&&(Q.hi>Q.mx||Q.lo<Q.mn))q_level(Q.mn,Q.mx); // уровень от прошлого сигнала не подошёл
 if(T<TB_DMA){uint32_t w=Q.now-Q.win;if((w>=PEAK_RATE/2&&Q.n>1)||w>=PEAK_RATE*10u)q_publish();}
 return 0;}

// ---- захват
static uint32_t base_cyc(int tb){return(uint32_t)t_psc[tb-1]*t_arr[tb-1];}
static void set_timebase(void){
 if(T<=TB_PEAK){TIM2->PSC=8;TIM2->ARR=PEAK_CYC/9-1;TIM2->CCR2=PEAK_CYC/18-1;
  __asm volatile("cpsid i");pk_k=base_cyc(T)/PEAK_CYC;pk_reset();__asm volatile("cpsie i");}
 else{TIM2->PSC=t_psc[T-1]-1;TIM2->ARR=t_arr[T-1]-1;TIM2->CCR2=(t_arr[T-1]-1)>>1;}}
static void capture_start(void){
 __asm volatile("cpsid i");flags&=~(DONE|TRIGD|ROLL|SINGLE);__asm volatile("cpsie i");
 if(flags&HOLD)return;
 TIM2->CR1&=~1;TIM1->DIER&=~6;TIM1->CCER&=~1;
 DMA1_1->CCR&=~1;DMA1_1->CCR&=~6;DMA_IFCR=0xF;
 // Повторная запись того же значения в CR2 запускает лишний замер, поэтому бит DMA снимаем и ставим заново
 if(ADC1->CR2&0x100){ADC1->CR2&=~0x100;for(volatile int i=0;i<12;i++);}
 (void)ADC1->DR;ADC1->SR=~2u;ADC1->CR2|=0x100;
 int peak=T<=TB_PEAK,roll=T<TB_DMA;
 if(roll&&vb==F){for(int i=0;i<N;i++){W[i]=F[i];tmp[i]=0;}pk_i=0;vs=0;vb=W;}
 if(!roll&&vb==W){int k=pk_i%N;for(int i=0;i<N;i++)F[i]=W[(k+i)%N];vs=0;vb=F;}
 if(peak){if(!roll)pk_i=0;Q.now=0;q_reset();QP.n=0;}
 DMA1_1->CMAR=(uint32_t)raw;DMA1_1->CNDTR=N;DMA1_1->CCR|=peak?6:4; // середина буфера: предыстория набрана
 TIM1->CCR2=N;TIM1->SR=~6u;
 if(!peak&&auto_mode())TIM1->DIER|=4;       // AUTO: конец кадра и без триггера
 set_timebase();
 if(S.edge)TIM1->CCER&=~2;else TIM1->CCER|=2;
 __asm volatile("cpsid i");flags|=STARTED;__asm volatile("cpsie i");
 cap_t0=ms;DMA1_1->CCR|=1;
 TIM1->CNT=0;TIM2->CR1|=1;}
// промежуточные точки между соседними выборками (x100000)
static inline int ip(int a,int b,int c,int d,const int32_t*k){return(a*k[0]+b*k[1]+c*k[2]+d*k[3])/100000;}
static const int32_t K1[4]={-7867,93549,17700,-4425},K2[4]={-7955,70800,43310,-4425},K3[4]={-4425,43310,70800,-7955},K4[4]={-4425,17700,93549,-7867},K5[4]={-7867,93549,17700,0};
static inline Cell one(int v){v=clamp(v,0,1023);return CELL(v,v,v);}
static void frame_done(void){          // вызывается в прерывании
 TIM2->CR1&=~1;DMA1_1->CCR&=~1;TIM1->DIER&=~6;TIM1->CCER&=~1;
 GPIOA->BSRR=0x8000;
 if((flags&TRIGD)&&S.mode==SING&&!probe)flags|=SINGLE;
 if((flags&HOLD)&&(flags&SINGLE)){flags&=~SINGLE;dflags|=D_PANEL;}
 uint32_t sum=0;
 if(T<=TB_PEAK){
  int k=pk_i%N;if(!probe){for(int i=0;i<N;i++){Cell c=W[(k+i)%N];F[i]=c;sum+=C_M(c);}cap_avg=sum/N;}
  q_publish();}
 else{
  const volatile uint16_t*p=raw;if(flags&TRIGD)p+=(N-PRE+trig_at)%N;
  for(int i=0;i<N;i++)sum+=raw[i];
  int a=(sum/N)>>2;Cell*o=probe?W:F;if(!probe)cap_avg=a;   // проба не трогает картинку
  if(T<TB_20US){for(int i=0;i<N;i++){o[i]=one(*p++>>2);if(p==raw+N)p=raw;}}
  else{
   for(int i=0;i<N;i++){tmp[i]=(int)(*p++>>2)-a;if(p==raw+N)p=raw;}
   int16_t*t=tmp;
   for(int i=0;i<N/5;i++,o+=5){
    o[0]=one(t[2]+a);
    if(T==TB_10US){o[1]=one(ip(t[1],t[2],t[3],t[4],K1)+a);o[2]=one(ip(t[1],t[2],t[3],t[4],K2)+a);o[3]=one(ip(t[1],t[2],t[3],t[4],K3)+a);o[4]=one(ip(t[1],t[2],t[3],t[4],K4)+a);t+=1;}
    else{o[1]=one(ip(t[1],t[2],t[3],t[4],K2)+a);o[2]=one(ip(t[1],t[2],t[3],t[4],K4)+a);o[3]=one(ip(t[2],t[3],t[4],0,K5)+a);o[4]=one(ip(t[2],t[3],t[4],t[5],K3)+a);t+=2;}}}}
 if(!probe){vs=0;vb=F;}
 if(flags&SINGLE){flags=(flags|HOLD)&~SINGLE;dflags|=D_PANEL;}
 flags|=DONE;}
static volatile uint8_t menu;              // 1 = экраном и кнопками распоряжается ESP
static uint8_t esp;                        // ESP подключена
static void isr_adc(void);static void menu_tick(void);static void menu_run(void);
void isr_dma1_1(void){
 if(menu){isr_adc();return;}
 uint32_t f=DMA_ISR;DMA_IFCR=f&6;
 if(T<=TB_PEAK){
  if(!(TIM2->CR1&1)&&!(flags&STARTED))return;
  if((f&4)&&pk_feed(raw,N/2)){frame_done();return;}
  if((f&2)&&pk_feed(raw+N/2,N/2))frame_done();}
 else if(f&4){DMA1_1->CCR&=~4;TIM1->SR=~2u;TIM1->DIER|=2;TIM1->CCER|=1;}} // ждём триггер
void isr_tim1(void){
 if((TIM1->SR&2)&&(TIM1->DIER&2)){
  trig_at=TIM1->CCR1;TIM1->DIER&=~2;TIM1->CCER&=~1;
  if(T<=TB_PEAK)pk_trig=(Q.now+(int16_t)(trig_at-(uint16_t)Q.now))/pk_k;
  else{TIM1->CCR2=trig_at+N-PRE;TIM1->SR=~4u;TIM1->DIER|=4;}
  flags|=TRIGD;TIM1->SR=~2u;GPIOA->BRR=0x8000;}
 if((TIM1->SR&4)&&(TIM1->DIER&4)){TIM1->SR=~4u;frame_done();}}
void isr_systick(void){
 static uint8_t k;ms++;menu_tick();
 if(menu)return;
 if(++k>=10){k=0;if(key_tick<8)key_tick++;}
 if(cap_delay&&!--cap_delay)cap_start=1;}
// 1 = идёт быстрый замер, экран и кнопки не трогаем
static int quiet(void){return T>=TB_QUIET&&(TIM2->CR1&1)&&ms-cap_t0<=3+(uint32_t)(2*N*1000/(T>TB_20US-1?500000:(uint32_t)t_rate[T-1]));}

// ---- измерения
// ---- поправка вольт: своя для каждого положения делителя, приходит от ESP и хранится в последней странице
#define PG_CAL 0x0800FC00u
static uint32_t CAL[9];
static int cal_z(void){return((int16_t)(CAL[S.vsen-4]>>16)+8)>>4;}
static void measure(void){
 int so=S.ofs+cal_z();
 int max=0,min=0xFFF,sum=0,peak=T<=TB_PEAK;uint32_t sq=0;const Cell*b=probe?W:vb;int s=probe?0:vb==W?pk_i%N:vs;
 for(int i=0;i<N;i++){Cell c=b[i];int d=C_M(c)-so,h=C_HI(c)-so,l=C_LO(c)-so;if(h>max)max=h;if(l<min)min=l;sum+=d;sq+=(d-512)*(d-512);if(peak)sq+=tmp[i]*tmp[i];}
 int avg=sum/N;if(b==W&&!probe)cap_avg=clamp(avg+so,0,1023);
 M.ok=max<0xFFD&&min>3;M.max=max-512;M.min=min-512;M.avg=avg-512;M.pp=max-min;M.rms=(int)sqrtf((float)sq/N);
 int n,w,hs=0;float rate;
 if(peak){__asm volatile("cpsid i");n=QP.n;w=QP.w;hs=QP.hs;__asm volatile("cpsie i");rate=PEAK_RATE;M.freq_ok=n>0;if(!n)return;}
 else{
  // верх и низ считаем от середины сигнала, а не от нуля
  int mid=(max+min)/2,g=M.pp/8<8?8:M.pp/8,rise=0,fall=0,r1=0,rl=0,f1=0,fl=0;
  q_level(clamp((min+so)*4,0,4095),clamp((max+so)*4,0,4095));
  int hi=C_M(b[s])-so>mid;
  for(int i=0;i<N;i++){int d=C_M(b[i])-so;
   if(hi){if(d<=mid-g){if(!fall++)f1=i;fl=i;if(rise)hs+=i-rl;hi=0;}}
   else if(d>=mid+g){if(!rise++)r1=i;rl=i;hi=1;}}
  M.freq_ok=Q.ok=rise>1||fall>1;
  if(!M.freq_ok)return;
  if(hi){n=rise-1;w=rl-r1;}else{n=fall-1;w=fl-f1;if(r1<f1)hs+=r1-f1;}
  if(n<1||w<1){M.freq_ok=0;return;}
  rate=t_rate[T-1];}
 M.hz=M.f=(float)n/w*rate;M.t=1/M.f;M.pw=(float)hs/n/rate;M.duty=(float)hs/w*100;
 M.fu=0;while(M.f>=1000&&M.fu<3){M.f/=1000;M.fu++;}
 M.tu=4;while(M.t<0.01f&&M.tu<6){M.t*=1000;M.pw*=1000;M.tu++;}}

// ---- автосет: подбор развёртки, на экране 2-5 периодов
static float periods(float hz,int tb){return hz*300/t_rate[tb-1];}
static void probe_end(void){if(probe){probe=0;M=M0;}T=S.tb;}
static int aset(void){                     // после каждого измерения; 1 = замер перезапущен
 static uint32_t t0;static uint16_t wait=300;static uint8_t cnt,fine;
 if(!(S.meas&M_ASET)||S.mode==SING||(flags&HOLD)){cnt=0;if(!probe)return 0;probe_end();capture_start();return 1;}
 int good=M.pp>=20&&M.freq_ok;float hz=M.hz,p=good?periods(hz,S.tb):0;int out=good&&(p<1.6f||p>6.5f);
 if(!probe){
  int truth=T<=TB_PEAK||T>=22;             // на остальных быстрый сигнал может казаться медленным
  fine=good&&!out;
  if(M.pp<20){                             // ровная линия: изредка смотрим, нет ли медленного сигнала
   cnt=0;if(T<=TB_DMA||ms-t0<wait)return 0;
   M0=M;fine=0;probe=T>TB_PEAK?2:3;T=probe==2?TB_PEAK:TB_DMA;capture_start();return 1;}
  if(fine){cnt=0;if(truth||ms-t0<1000)return 0;}
  else if(++cnt<2)return 0;
  if(!(good&&truth)){
   if(T<TB_DMA||ms-t0<wait)return 0;
   M0=M;probe=1;T=22;capture_start();return 1;}}
 else if(!good&&!(probe==1&&fine)&&probe<3){probe++;T=probe==2?TB_PEAK:TB_DMA;M=M0;capture_start();return 1;}
 if(good&&out){int tb=TB_MAX;while(tb>12&&periods(hz,tb)<2)tb--;S.tb=tb;update(D_PANEL);}
 wait=good||fine?300:5000;probe_end();cnt=0;t0=ms;capture_start();return 1;}

// ---- числа в текст
static void volts(int v,char*o,int level){ // v в точках экрана
 int k=S.vsen-4;uint32_t m=(uint32_t)(v<0?-v:v)*825u*t_vs2[k]/2048u;m=(m*(CAL[k]&0xFFFF)+5000)/10000;char sg=v<0?'-':' ';char d[5];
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
 int k=tcur^1,q=((vb==W?pk_i:vs)+S.hpos)%N,ofs=S.vpos-S.ofs,pl=1023+600,ph=-600;
 for(int i=0;i<299;i++){Cell c=vb[q];if(++q>=N)q=0;
  int lo=clamp(C_LO(c)+ofs,412,611),hi=clamp(C_HI(c)+ofs,412,611),l=lo,h=hi;
  if(i){if(l>ph)l=ph;if(h<pl)h=pl;}      // соединяем с соседней точкой
  pl=lo;ph=hi;ty[k][i]=117-(h-512);tl[k][i]=h-l+1;}
 // стираем только то, чего нет в новой линии, тогда картинка не мигает
 for(int i=0;i<299;i++){int a=ty[tcur][i],b=a+tl[tcur][i],c=ty[k][i],d=c+tl[k][i];
  if(b<=c||a>=d)lcd_fill(11+i,a,1,b-a,C_BLACK);
  else{lcd_fill(11+i,a,1,c-a,C_BLACK);lcd_fill(11+i,d,1,b-d,C_BLACK);}}
 grid();tcur=k;trace_put(k,C_YELLOW);}
static void rect(int x,int y,int w,int h,uint16_t c){lcd_fill(x,y,w-1,1,c);lcd_fill(x,y+h-1,w,1,c);lcd_fill(x,y,1,h-1,c);lcd_fill(x+w-1,y,1,h-1,c);}
static void panel(void){
 static int vm=117,lm=117,hx=110,hw=1;char b[12];int y;
 lcd_fill(0,218,320,22,C_BLACK);
 lcd_text(16,225,s_vs[S.vsen-4],C_YELLOW,0);lcd_text(60,225,s_cpl[S.cpl],C_YELLOW,0);
 lcd_text(115,225,s_tb[S.tb-1],C_GREEN,0);lcd_text(195,225,s_mode[S.mode],C_PINK,0);lcd_bits(260,227,ic_edge[S.edge],10,C_PINK,0);
 for(int i=0;i<3;i++)lcd_bits(283+i*8,223,ic_aset[i],14,S.meas&M_ASET?C_GREEN:C_GRID,0);
 if(focus<4)rect(t_focus[focus][0],t_focus[focus][1],t_focus[focus][2],t_focus[focus][3],C_CYAN);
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
 lcd_fill(217,0,22,16,0);lcd_bits(219,1,ic_rec[0],14,esp?C_RED:C_GRID,0);lcd_bits(229,1,ic_rec[1],14,esp&&focus==F_REC?C_WHITE:C_GRID,0);
 if(esp&&focus==F_REC)rect(217,0,22,16,C_CYAN);
 volts(S.lvl>>2,b,1);lcd_text(240,0,b,C_LRED,0);}
static void draw(void){
 __asm volatile("cpsid i");int f=dflags;dflags=0;__asm volatile("cpsie i");
 if(f)mdirty=1;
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
static int fl_wait(void){__asm volatile("dsb\n nop\n nop\n nop");for(uint32_t i=0;(FL_SR&1)&&i<2000000;i++);int e=FL_SR&0x14;FL_SR=0x34;return e;}
static void fl_unlock(void){if(FL_CR&0x80){FL_KEYR=0x45670123;FL_KEYR=0xCDEF89AB;}}
static int fl_erase(uint32_t a){fl_wait();FL_CR=2;FL_AR=a;FL_CR=0x42;int e=fl_wait();FL_CR=0;return e;}
static int fl_write(uint32_t a,const void*d,int n){const uint16_t*s=d;int e=fl_wait();FL_CR=1;while(n--){REG16(a)=*s;e|=fl_wait();if(REG16(a)!=*s)e|=1;a+=2;s++;}FL_CR=0;return e;}
static uint16_t csum(const uint16_t*p){uint16_t s=0x1D5;for(int i=0;i<REC-1;i++)s=(s<<1|s>>15)+p[i];return s==0xFFFF?0:s;}
static uint32_t rec_next;
static void fix(void){S.tb=clamp(S.tb,1,TB_MAX);S.hpos=clamp(S.hpos,0,N-301);S.vsen=clamp(S.vsen,4,12);S.cpl=clamp(S.cpl,0,2);S.vpos=clamp(S.vpos,-500,500);
 S.mode=clamp(S.mode,0,2);S.edge=clamp(S.edge,0,1);S.lvl=clamp(S.lvl,-1200,1200);S.ofs=clamp(S.ofs,-500,500);S.meas&=3;}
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
 int st=vb==W?pk_i%N:vs;
 for(int i=0;i<N;i++){Cell c=vb[(st+i)%N];tmp[i]=i&1?C_HI(c):C_LO(c);} // полоса сохраняется зигзагом
 if(!e)e=fl_write(PG_WAVE,tmp,N);
 if(!e)e=fl_write(PG_WAVE+2048,r,REC);
 if(e){lcd_text(14,0,"Failed ",C_RED,0);delay_ms(1500);}
 update(D_PANEL);}
static void hold(void){probe_end();__asm volatile("cpsid i");flags|=HOLD;TIM2->CR1&=~1;__asm volatile("cpsie i");}
static void wave_load(void){
 if(!rec_ok(PG_WAVE+2048))return;                 // ничего не сохранено
 lcd_text(14,0,"Loading",C_ORANGE,0);hold();
 int16_t vs=S.vsen,cp=S.cpl,me=S.meas;
 memcpy(&S,(void*)(PG_WAVE+2050),sizeof S);S.meas=me;fix();(void)vs;(void)cp;
 flags&=~ROLL;for(int i=0;i<N;i++)F[i]=one(((const int16_t*)PG_WAVE)[i]);vs=0;vb=F;
 update(D_PANEL|D_TRACE);}

// ---- кнопки: 1 SEL, 2 минус, 4 плюс, 8 OK
enum{K_NONE,K_OK,K_INC,K_DEC,K_SEL,K_OKH,K_INCH,K_DECH,K_SAVE,K_LOAD,K_RESET};
static uint8_t key_deb=2;
static int key_code(int k){return k==8?K_OK:k==4?K_INC:k==2?K_DEC:k==1?K_SEL:k==5?K_SAVE:k==3?K_LOAD:K_NONE;}
static int key_hold(int k){return k==8||k==1?K_OKH:k==4?K_INCH:k==2?K_DECH:k==6?K_RESET:K_NONE;}
static int adc2(int ch){ADC2->SQR3=ch;ADC2->CR2|=1;for(int i=0;!(ADC2->SR&2)&&i<10000;i++);return ADC2->DR&0xFFFF;}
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
 case F_TB:if(S.meas&M_ASET)break;        // развёртку ведёт автосет
  S.tb=T=clamp(S.tb+d,1,TB_MAX);if(S.tb<(d>0?TB_DMA:TB_DMA-1))set_timebase();else capture_start();
  if(d>0)key_deb=S.tb>=10&&S.tb<14?5:2;
  break;
 case F_MODE:S.mode=clamp(S.mode+d,0,2);capture_start();break;
 case F_EDGE:S.edge=clamp(S.edge+d,0,1);break;
 case F_ASET:if(d>0)S.meas|=M_ASET;else S.meas&=~M_ASET;break;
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
 case K_OK:if(focus==F_REC){if(esp)menu_run();break;}if(flags&HOLD){__asm volatile("cpsid i");flags&=~HOLD;__asm volatile("cpsie i");capture_start();}else hold();update(D_PANEL);break;
 case K_INC:step(1);break;case K_DEC:step(-1);break;
 case K_SEL:focus=(focus+1)%F_NUM;if(focus==F_REC&&!esp)focus=F_HPOS;update(D_PANEL);break;
 case K_INCH:step_fast(1);break;case K_DECH:step_fast(-1);break;
 case K_OKH:
  if(focus==F_TB){S.meas^=M_SHOW;mdirty=1;if(!(S.meas&M_SHOW)){lcd_fill(205,20,100,80,0);lcd_fill(15,20,140,70,0);}changed();}
  else if(focus==F_LVL){S.lvl=(M.max+M.min)/2*4;set_level_pwm();update(D_PANEL);changed();}
  else if(focus==F_HPOS){S.hpos=(N-300)/2;update(D_PANEL);changed();}
  else if(focus==F_VPOS){S.ofs=clamp(cap_avg-512-cal_z(),-500,500);set_level_pwm();changed();}
  break;
 case K_SAVE:wave_save();break;case K_LOAD:wave_load();break;
 case K_RESET:{int v=S.vsen,c=S.cpl;S=defset;S.vsen=v;S.cpl=c;probe_end();set_level_pwm();changed();cap_start=1;}break;}}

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
 GPIOA->ODR=0xFFCF;GPIOA->CRL=0xB4834440;GPIOA->CRH=0x344444B4;
 GPIOB->ODR=0xFFFF;GPIOB->CRL=0x33333333;GPIOB->CRH=0x888833BB;
 GPIOC->ODR=0xFFFF;GPIOC->CRH=0x33300000;GPIOD->CRL=0x44;
 ST_LOAD=71999;ST_VAL=0;ST_CTRL=7;
 // TIM3: тестовый меандр 1 кГц на PA7
 TIM3->CR1=0x80;TIM3->CCMR1=0x3000;TIM3->CCER=0x10;TIM3->PSC=3599;TIM3->ARR=9;TIM3->CCR2=5;TIM3->CR1=0x81;
 // TIM4: PB8 уровень триггера, PB9 накачка минусового питания
 TIM4->CR1=0x80;TIM4->CCMR2=0x6060;TIM4->CCER=0x1100;TIM4->PSC=0;TIM4->ARR=0xFFF;TIM4->CCR3=0x7FF;TIM4->CCR4=0x3FF;TIM4->CR1=0x81;}
// ждём, пока бит сбросится, но не вечно; 1 = не дождались
static int bit_wait(vu32*r,uint32_t b){for(int i=0;i<200000;i++)if(!(*r&b))return 0;return 1;}
static void adc_reset(uint32_t b){RCC_APB2RSTR|=b;for(volatile int i=0;i<20;i++);RCC_APB2RSTR&=~b;for(volatile int i=0;i<20;i++);}
// Запуск АЦП. Калибровка только до первого замера и без внешнего запуска: после замера она зависает навсегда.
// Не вышло - сбрасываем АЦП и пробуем ещё, в крайнем случае работаем без калибровки.
// 0 = в порядке, 1 = работает без калибровки, 2 = не отвечает
static int adc_start(ADC*a,uint32_t rst){
 for(int k=0;k<6;k++){
  adc_reset(rst);a->CR1=0;a->SMPR2=0;a->SQR1=0;a->SQR3=0;a->CR2=1;delay_ms(2);
  int e=0;
  if(k<5){a->CR2=1|8;e=bit_wait(&a->CR2,8);if(!e){a->CR2=1|4;e=bit_wait(&a->CR2,4);}}
  if(e)continue;
  a->CR2=1;                                  // пробный замер
  for(int i=0;i<10000;i++)if(a->SR&2){(void)a->DR;a->SR=0;return k==5;}}
 return 2;}
static int cap_init(void){
 // TIM2 задаёт темп, TIM1 считает точки и ловит триггер на PA8
 TIM1->CR1=0x80;TIM1->SMCR=0x17;TIM1->CCMR1=0x3001;TIM1->CCER=0x11;TIM1->PSC=0;TIM1->ARR=0xFFFF;TIM1->EGR=1;TIM1->SR=0;TIM1->CR1=0x81; // EGR: делитель и предел вступают в силу сразу, после меню в таймере остались чужие
 TIM2->CR1=0x80;TIM2->CR2=0x50;TIM2->CCMR1=0x6000;TIM2->CCER=0x10;TIM2->PSC=8;TIM2->ARR=9;TIM2->CCR2=5;
 int e1=adc_start(ADC1,0x200),e2=adc_start(ADC2,0x400);
 ADC1->CR2=0x160101;                         // внешний запуск от TIM2 включаем только теперь
 DMA1_1->CPAR=0x4001244C;DMA1_1->CMAR=(uint32_t)raw;DMA1_1->CNDTR=N;DMA1_1->CCR=0x25A0;
 NVIC_ISER0=1u<<11|1u<<27;return e1|e2<<4;}
#include "rec.h"
int main(void){
 hw_init();rec_init();__asm volatile("cpsie i");
 lcd_init();
 lcd_fill(0,0,320,240,0);
 lcd_text(24,50,"DSO138",C_CYAN,0);lcd_text(24,100,"FW: " FW_VER,C_WHITE,0);
 lcd_text(24,140,"TFT Controller:",C_WHITE,0);lcd_text(152,140,lcd_id==0x9341?"9341":"9325",C_WHITE,0);lcd_text(24,180,"Booting...",C_WHITE,0);
 for(int i=0;i<2;i++){GPIOA->BRR=0x8000;delay_ms(150);GPIOA->BSRR=0x8000;delay_ms(150);}
 // цифры этапов на заставке: по ним видно, где запуск остановился
 lcd_text(112,180,"1",C_GREEN,0);
 if((~GPIOB->IDR>>12&15)==1){fl_unlock();fl_erase(PG_SET);fl_erase(PG_SET+1024);lcd_text(24,210,"Reset settings",C_ORANGE,0);} // SEL при включении
 set_load();set_level_pwm();lcd_text(128,180,"2",C_GREEN,0);
 int e=cap_init();lcd_text(144,180,"3",e?C_ORANGE:C_GREEN,0); // оранжевая: АЦП работает без калибровки
 if(e&0x22){lcd_text(24,210,e&2?"ADC1 error":"ADC2 error",C_RED,0);delay_ms(3000);}
 T=S.tb;for(int i=0;i<N;i++)F[i]=0;
 delay_ms(700);
 update(D_CLEAR|D_PANEL);cap_start=1;
 for(;;){
  if(quiet())continue;
  {static uint32_t t;static uint8_t n;       // ESP держит TP12 поднятой, пока она жива
   if(ms-t>=50){t=ms;int e=GPIOA->IDR>>5&1;if(e==esp)n=0;else if(++n>=4){n=0;esp=e;if(!e&&focus==F_REC)focus=F_HPOS;update(D_PANEL);}}}
  draw();
  int f=flags;
  if((f&STARTED)&&(S.meas&M_SHOW)&&mdirty){mdirty=0;draw_measure();}
  if(cap_start){cap_start=0;capture_start();f=flags;if(quiet())continue;}
  while(key_tick){__asm volatile("cpsid i");key_tick--;__asm volatile("cpsie i");int k=key_scan();if(k){key(k);f=flags;}}
  if(!cap_delay&&(f&DONE)){
   measure();
   if(!aset()){update(D_TRACE);if(T<TB_QUIET)capture_start();else cap_delay=40;}}
  if((f&ROLL)&&!(flags&HOLD)){
   __asm volatile("cpsid i");flags&=~ROLL;__asm volatile("cpsie i");
   if(auto_mode()||(flags&TRIGD)){measure();if(!aset())update(D_TRACE);}}
  if(save_wait&&ms-save_t>1000){save_wait=0;set_save();}
 }}
// ---- старт контроллера
extern uint32_t _sidata,_sdata,_edata,_sbss,_ebss,_estack;
void reset(void){uint32_t*s=&_sidata,*d=&_sdata;while(d<&_edata)*d++=*s++;for(d=&_sbss;d<&_ebss;)*d++=0;main();for(;;);}
// сбой: показываем адрес команды и причину
__attribute__((used)) static void fault_show(uint32_t*sp){
 static const char h[]="0123456789ABCDEF";uint32_t v[3]={sp[6],REG(0xE000ED28),REG(0xE000ED38)};
 __asm volatile("cpsid i");lcd_text(0,0,"FAULT",C_RED,0);
 for(int k=0;k<3;k++){char b[9];for(int i=0;i<8;i++)b[i]=h[v[k]>>(28-4*i)&15];b[8]=0;lcd_text(48+80*k,0,b,C_WHITE,0);}
 for(;;);}
__attribute__((naked)) static void fault(void){__asm volatile("mov r0,sp\n b fault_show");}
__attribute__((section(".vec"),used)) void(*const vec[16+43])(void)={(void(*)(void))&_estack,reset,fault,fault,fault,fault,fault,0,0,0,0,fault,fault,0,fault,isr_systick,
 [16 ... 26]=fault,isr_dma1_1,fault,isr_dma,[30 ... 40]=fault,isr_1khz,fault,isr_tim1,isr_tim2,[45 ... 58]=fault};
