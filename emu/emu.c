// Эмулятор DSO138: STM32F103C8 + ILI9341 + кнопки + сигнал на АЦП
#include <unicorn/unicorn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
typedef uint32_t u32; typedef uint16_t u16; typedef uint8_t u8; typedef uint64_t u64;
static uc_engine*uc; static u8 flash[65536],ram[20480];
static u64 now; static double CPI=1.6; static int trace_unk=1;
static u16 fb[240][320]; static u64 lcdpix; static u32 lcdid=0x9341;
static u32 R[0x30000/4];            // 0x40000000
#define REG(a) R[((a)-0x40000000)/4]
static u32 iser[8],stk[4]; static u64 stk_last; static int stk_flag; static int pend_stk;
static int adon1,adon2,cal1,cal2;static int conv1,conv2;static u32 stuck1,stuck2; // замер до калибровки вешает её, как на приборе

static int extra;static u32 dma_rel; static double tim2_ph; static int pa8;
static u64 nsamp,ntrig; static u32 irqcnt[64];
static int keys=0; // 1 SEL 2 - 4 + 8 OK
static int sw[4]={0,0x600,0x600,0xA00}; // ADC2 каналы 1,2,3
static char sig[16]="sine"; static double sf=1000,samp=600,soff=0,duty=.5;
static int stop_req;
static int syncm,need0=1;static double t0;static unsigned long runs;static long freeze=-1;static int stopcap;
static int signal_at(double t){if(syncm)t=need0?0:t-t0;double p=t*sf;p-=floor(p);double v;
 if(!strcmp(sig,"sine"))v=sin(2*M_PI*p);else if(!strcmp(sig,"square"))v=p<duty?1:-1;
 else if(!strcmp(sig,"tri"))v=p<.5?4*p-1:3-4*p;else v=0;
 int x=(int)lrint(2048+soff+samp*v);return x<0?0:x>4095?4095:x;}
// ---- LCD
static int cs=1,rs=1,wr=1,rd=1;static u8 cmd;static int np;static u16 x0,x1,y0_,y1_,cx,cy;static u8 par[8];static int hib;static int idn;static u8 madctl;
static FILE*lcdlog;static u16 idx9325,r9325[256];static int half;static u8 hi;
static void px(u16 c){if(cy<240&&cx<320)fb[cy][cx]=c;lcdpix++;if(++cx>x1){cx=x0;if(++cy>y1_)cy=y0_;}}
static void lcd_w(u8 d){
 if(lcdid!=0x9341){ // 16-битные регистры двумя байтами
  if(!half){hi=d;half=1;return;}half=0;u16 v=hi<<8|d;
  if(!rs){idx9325=v;}else if(idx9325==0x22){if(cy<240&&cx<320)fb[cy][cx]=v;lcdpix++;
    int vs=r9325[0x52],ve=r9325[0x53],hs=r9325[0x50],he=r9325[0x51]; if(++cx>ve){cx=vs;if(++cy>he)cy=hs;}}
  else{r9325[idx9325&255]=v;if(idx9325==0x20)cy=v;if(idx9325==0x21)cx=v;if(lcdlog)fprintf(lcdlog,"%02X=%04X\n",idx9325,v);}
  return;}
 if(!rs){cmd=d;np=0;hib=0;idn=0;if(lcdlog&&d!=0x2a&&d!=0x2b&&d!=0x2c)fprintf(lcdlog,"\n%02X:",d);if(d==0x2c){cx=x0;cy=y0_;}return;}
 if(cmd==0x2c){if(!hib){hi=d;hib=1;}else{hib=0;px(hi<<8|d);}return;}
 if(np<8)par[np]=d;np++;
 if(cmd==0x2a&&np==4){x0=par[0]<<8|par[1];x1=par[2]<<8|par[3];}
 else if(cmd==0x2b&&np==4){y0_=par[0]<<8|par[1];y1_=par[2]<<8|par[3];}
 else if(lcdlog&&cmd!=0x2a&&cmd!=0x2b)fprintf(lcdlog," %02X",d);}
static u8 lcd_r(void){static const u8 id[4]={0,0,0x93,0x41};
 if(lcdid!=0x9341)return 0;
 return cmd==0xd3?id[(idn-1)&3]:0;}
static u32 odrB=0xffff,odrC=0xffff,odrA=0xffff;static u32 led_edges;
static void pins(u32 nb,u32 nc){
 int nrd=(nb>>10)&1; if(rd&&!nrd&&!cs)idn++; rd=nrd;
 cs=(nc>>13)&1;rs=(nc>>14)&1;int nw=(nc>>15)&1; odrB=nb;odrC=nc;
 if(!wr&&nw&&!cs)lcd_w(nb&255); wr=nw;}
// ---- регистры
static u64 rd_cb(uc_engine*u,u64 off,unsigned sz,void*d){u32 a=0x40000000+(u32)off;u32 w=a&~3;u32 v=REG(w);
 switch(w){
 case 0x40021000:v&=~0x02020000;v|=(v&0x10000)<<1;v|=(v&0x01000000)<<1;v|=2;break;
 case 0x40021004:v=(v&~0xc)|((v&3)<<2);break;
 case 0x4002200c:v=0x20;break;
 case 0x40013800:v=0xc0;break;
 case 0x40010808:v=(odrA&0x8000)|(pa8<<8)|0x40|(getenv("ESPON")?0x20:0);break;
 case 0x40010c08:v=(((odrB&0x0f00))|((keys&1)?0:0x1000)|((keys&2)?0:0x2000)|((keys&4)?0:0x4000)|((keys&8)?0:0x8000));
   v|=(REG(0x40010c00)&0x33333333)==0x33333333?(odrB&255):lcd_r();break;
 case 0x40010c0c:v=odrB;break;case 0x4001100c:v=odrC;break;case 0x4001080c:v=odrA;break;
 case 0x40011008:v=odrC&0xe000;break;
 case 0x40011408:v=3;break;
 case 0x40012408:v|=stuck1;if(stuck1)v&=~(0xcu&~stuck1);else if(cal1){cal1--; v|=4;}else v&=~0xcu;break;
 case 0x40012808:v|=stuck2;if(stuck2)v&=~(0xcu&~stuck2);else if(cal2){cal2--; v|=4;}else v&=~0xcu;break;
 case 0x4001244c:REG(0x40012400)&=~2u;break;
 case 0x4001284c:REG(0x40012800)&=~2u;break;
 }
 if(sz==2)v=(a&2)?v>>16:v&0xffff;else if(sz==1)v=(v>>(8*(a&3)))&255;return v;}
static void erase(u32 a){a&=0xfc00;memset(flash+a,0xff,1024);uc_mem_write(uc,0x08000000+a,flash+a,1024);}
static void wr_cb(uc_engine*u,u64 off,unsigned sz,u64 val,void*d){u32 a=0x40000000+(u32)off,w=a&~3;u32 v=val;
 switch(w){
 case 0x40010810:odrA=(odrA|(v&0xffff))&~(v>>16);return;
 case 0x40010814:odrA&=~(v&0xffff);return;case 0x4001080c:odrA=v;return;
 case 0x40010c10:pins((odrB|(v&0xffff))&~((v>>16)&~v),odrC);return;
 case 0x40010c14:pins(odrB&~v&0xffff,odrC);return;case 0x40010c0c:pins(v&0xffff,odrC);return;
 case 0x40011010:pins(odrB,(odrC|(v&0xffff))&~((v>>16)&~v));return;
 case 0x40011014:pins(odrB,odrC&~v&0xffff);return;case 0x4001100c:pins(odrB,v&0xffff);return;
 case 0x40012c10:REG(w)&=v;return; case 0x40000010:REG(w)&=v;return;
 case 0x40012400:REG(w)&=v;return; case 0x40012800:REG(w)&=v;return;
 case 0x40020004:REG(0x40020000)&=~v; if(v&1)REG(0x40020000)&=~0xfu;return;
 case 0x40020000:return;
 case 0x4002100c:if(v&0x200){conv1=0;stuck1=0;for(u32 a=0x40012400;a<0x40012450;a+=4)REG(a)=0;}
   if(v&0x400){conv2=0;stuck2=0;for(u32 a=0x40012800;a<0x40012850;a+=4)REG(a)=0;}REG(w)=v;return;
 case 0x40012408:if((v&0xc)&~REG(w)&&(conv1||getenv("CALBAD")))stuck1|=v&0xc;
   if((v&1)&&(v&0x100000)&&!(REG(w)&0x100000))conv1=1;              // включение внешнего запуска даёт фронт и замер
   if((v&1)&&(REG(w)&1)&&(v&~0xcu)==REG(w)&&!(v&0xc)){conv1=1;REG(0x4001244c)=stuck1?0:2048;REG(0x40012400)|=2;}
   if((v&4)&&!cal1){static int d1;if(!d1)cal1=1;d1=1;} if(!getenv("NOQUIRK")&&(v&1)&&(v&~0xcu)==REG(w)){extra=1;}REG(w)=v&~0xcu;return;
 case 0x40012808:{static int done;if((v&4)&&!done){done=1;cal2=1;REG(w)=v&~0xcu;return;}v&=~0xcu;}
   if((v&1)&&(REG(w)&1)){int ch=REG(0x40012834)&31;REG(0x4001284c)=ch<4?sw[ch]:0;REG(0x40012800)|=2;}REG(w)=v;return;
 case 0x40022010:REG(w)=v;if((v&0x42)==0x42){erase(REG(0x40022014));REG(w)=v&~0x40u;}return;
 case 0x40020008:if((v&1)&&!(REG(w)&1)){dma_rel=REG(0x4002000c); if(extra&&(REG(0x40012408)&0x100)){extra=0;int a=signal_at(0);u16 h=a;uc_mem_write(uc,REG(0x40020014),&h,2);REG(0x4002000c)--;}}break;
 case 0x4002000c:dma_rel=v;break;
 case 0x40012c14:if(v&1){REG(0x40012c24)=0;void t1ug_(void);t1ug_();}return;case 0x40000014:return;
 }
 if(w==0x40000000&&(v&1)&&!(REG(w)&1))need0=1;
 if(sz==4)REG(w)=v;else if(sz==2){u32 s=(a&2)*8;REG(w)=(REG(w)&~(0xffffu<<s))|((v&0xffff)<<s);if(!(a&2)&&w<0x40018000&&w!=0x40010c00)REG(w)&=0xffff;}
 else{u32 s=(a&3)*8;REG(w)=(REG(w)&~(0xffu<<s))|((v&255)<<s);}}
static u64 sys_r(uc_engine*u,u64 off,unsigned sz,void*d){u32 w=off&~3;
 if(w==0x10){u32 v=stk[0]|(stk_flag?0x10000:0);stk_flag=0;return v;}
 if(w==0x14)return stk[1];if(w==0x18){u32 l=stk[1]+1;return l?stk[1]-(now-stk_last)%l:0;}
 if(w==0xd00)return 0x411fc231;if(w>=0x100&&w<0x120)return iser[(w-0x100)/4];return 0;}
static void sys_w(uc_engine*u,u64 off,unsigned sz,u64 v,void*d){u32 w=off&~3;
 if(w==0x10){stk[0]=v;stk_last=now;}else if(w==0x14)stk[1]=v;
 else if(w>=0x100&&w<0x120)iser[(w-0x100)/4]|=v;else if(w>=0x180&&w<0x1a0)iser[(w-0x180)/4]&=~v;}
static u64 dwt_r(uc_engine*u,u64 off,unsigned sz,void*d){return off==4?(u32)now:0;}static void dwt_w(uc_engine*u,u64 off,unsigned sz,u64 v,void*d){}
// ---- время
static void t1ug(void);void t1ug_(void){t1ug();}
static u32 t1psc,t1arr=0xffff,t1pc;static void t1ug(void){t1psc=REG(0x40012c28)&0xffff;t1arr=REG(0x40012c2c)&0xffff;t1pc=0;} // теневые регистры TIM1
static void trig(double t);
static void sample(double t){conv1=1;if(need0){need0=0;t0=t;runs=0;}runs++;int a=stuck1?0:signal_at(t+1e-9);
 // АЦП1 от TIM2 CC2
 u32 c2=REG(0x40012408);
 if((c2&1)&&(c2&0x100000)){REG(0x4001244c)=a;nsamp++;
  if((c2&0x100)&&(REG(0x40020008)&1)){u32 n=REG(0x4002000c);u32 p=REG(0x40020014)+(dma_rel-n)*2;u16 h=a;uc_mem_write(uc,p,&h,2);
   n--;if(n==dma_rel/2)REG(0x40020000)|=5;if(!n){REG(0x40020000)|=3;n=dma_rel;}REG(0x4002000c)=n;}
  else REG(0x40012400)|=2;}
}
static void trig(double t){int a=signal_at(t);int p=a>(int)(REG(0x4000083c)&0xffff);
 if(p!=pa8){int fall=REG(0x40012c20)&2;if((REG(0x40012c20)&1)&&(fall?!p:p)){REG(0x40012c34)=REG(0x40012c24);REG(0x40012c10)|=2;ntrig++;}}
 pa8=p;}
static void adv(u32 dt){
 u64 end=now+dt;
 if(REG(0x40000000)&1){double per=(double)((REG(0x40000028)&0xffff)+1)*((REG(0x4000002c)&0xffff)+1);double left=dt;
  static double tq; while(left>0){double tochk=36-tq; double ton=per-tim2_ph; if(ton<=0)ton=1e-9; double s=ton<tochk?ton:tochk; if(s>left)s=left;
   tim2_ph+=s;tq+=s;left-=s;double t=(end-left)/72e6;
   if(tq>=36-1e-6){tq=0;if(!syncm)trig(t);}
   if(tim2_ph>=per-1e-6){tim2_ph=0;if(freeze>=0&&!need0&&(long)runs>=freeze)continue;if(stopcap&&need0)continue;sample(t);if(syncm)trig(t+1e-9);
     if((REG(0x40012c00)&1)&&(REG(0x40012c08)&7)==7)if(++t1pc>t1psc){t1pc=0;u32 c=(REG(0x40012c24)&0xffff)+1;if(c>t1arr){c=0;t1ug();}REG(0x40012c24)=c;if(c==(REG(0x40012c38)&0xffff))REG(0x40012c10)|=4;}
     per=(double)((REG(0x40000028)&0xffff)+1)*((REG(0x4000002c)&0xffff)+1);}
  }} else if(!syncm){static u32 z;z+=dt;if(z>36){z=0;trig(end/72e6);}}
 now=end;
 if(stk[0]&1){u64 l=stk[1]+1;if(now-stk_last>=l){stk_last+=l*((now-stk_last)/l);stk_flag=1;if(stk[0]&2)pend_stk=1;}}}
static int irq(void){ if(pend_stk){pend_stk=0;return 15;}
 if((iser[0]&(1u<<11))){u32 i=REG(0x40020000),c=REG(0x40020008);if(((i&2)&&(c&2))||((i&4)&&(c&4)))return 16+11;}
 if((iser[0]&(1u<<18))&&(REG(0x40012400)&2)&&(REG(0x40012404)&0x20))return 16+18;
 if((iser[0]&(1u<<27))&&(REG(0x40012c10)&REG(0x40012c0c)&6))return 16+27;
 return 0;}
static int inirq;static u32 saved[17];
static void run(u32*pc,u32 until,int n){uc_err e=uc_emu_start(uc,*pc|1,until,0,n);uc_reg_read(uc,UC_ARM_REG_PC,pc);
 if(e){printf("ERR %s pc=%08x t=%.3f\n",uc_strerror(e),*pc,now/72e6);stop_req=1;}}
static bool bad(uc_engine*u,uc_mem_type t,u64 a,int s,int64_t v,void*d){u32 pc;uc_reg_read(u,UC_ARM_REG_PC,&pc);printf("BAD mem %d %08lx pc=%08x\n",t,(long)a,pc);return false;}
static void snap(const char*f){FILE*o=fopen(f,"wb");fwrite(fb,1,sizeof fb,o);fclose(o);}
int main(int c,char**v){ // emu fw.bin script [lcdlog]
 memset(flash,0xff,65536);FILE*f=fopen(v[1],"rb");size_t _=fread(flash,1,65536,f);(void)_;fclose(f);
 if(getenv("LCDID"))lcdid=strtoul(getenv("LCDID"),0,16);
 syncm=getenv("SYNC")!=0;
 if(c>3)lcdlog=fopen(v[3],"w");
 uc_open(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS,&uc);uc_ctl_set_cpu_model(uc,UC_CPU_ARM_CORTEX_M3);
 uc_mem_map(uc,0x08000000,65536,UC_PROT_ALL);uc_mem_write(uc,0x08000000,flash,65536);
 uc_mem_map_ptr(uc,0,65536,UC_PROT_ALL,flash);
 uc_mem_map(uc,0x20000000,20480,UC_PROT_ALL);memset(ram,0xA5,20480);uc_mem_write(uc,0x20000000,ram,20480);
 uc_mem_map(uc,0x10000000,4096,UC_PROT_ALL);u16 bx[8]={0xe7fe,0xe7fe,0xe7fe};uc_mem_write(uc,0x10000000,bx,16);
 uc_mmio_map(uc,0x40000000,0x30000,rd_cb,0,wr_cb,0);uc_mmio_map(uc,0xE000E000,0x1000,sys_r,0,sys_w,0);uc_mmio_map(uc,0xE0001000,0x1000,dwt_r,0,dwt_w,0);
 uc_hook h;uc_hook_add(uc,&h,UC_HOOK_MEM_INVALID,bad,0,1,0);
 u32 sp=*(u32*)flash,pc=*(u32*)(flash+4)&~1u;uc_reg_write(uc,UC_ARM_REG_SP,&sp);
 int N=60;u32 rnd=1; // шаг меняется, иначе он может совпасть с длиной цикла программы и прерывания не пройдут
 FILE*s=fopen(v[2],"r");char ln[256];
 while(!stop_req&&fgets(ln,256,s)){char cm[32],a1[128]="",a2[32]="",a3[32]="",a4[32]="";double ms;
  if(sscanf(ln,"%lf %31s %127s %31s %31s %31s",&ms,cm,a1,a2,a3,a4)<2||ln[0]=='#')continue;
  u64 tgt=now+(u64)(ms*72000);
  while(now<tgt&&!stop_req){
   rnd=rnd*1103515245+12345;N=50+(rnd>>16)%17;run(&pc,0x10000000,N);
   adv((u32)(N*CPI));
   if(pc==0x10000000&&inirq){ // выход из прерывания
     static const int rg[]={UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_R12,UC_ARM_REG_LR,UC_ARM_REG_SP,UC_ARM_REG_XPSR};
     for(int i=0;i<8;i++)uc_reg_write(uc,rg[i],&saved[i]);pc=saved[8];inirq=0;}
   if(!inirq){u32 pm;uc_reg_read(uc,UC_ARM_REG_PRIMASK,&pm);int q;if(!(pm&1)&&(q=irq())){
     static const int rg[]={UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_R12,UC_ARM_REG_LR,UC_ARM_REG_SP,UC_ARM_REG_XPSR};
     for(int i=0;i<8;i++)uc_reg_read(uc,rg[i],&saved[i]);saved[8]=pc;inirq=1;irqcnt[q]++;
     u32 l=0x10000001,ns=(saved[6]-32)&~7u;uc_reg_write(uc,UC_ARM_REG_LR,&l);uc_reg_write(uc,UC_ARM_REG_SP,&ns);
     u32 vec;uc_mem_read(uc,0x08000000+q*4,&vec,4);pc=vec&~1u;}}
  }
  if(!strcmp(cm,"stopcap"))stopcap=1;
  else if(!strcmp(cm,"freeze"))freeze=atol(a1);
  else if(!strcmp(cm,"key"))keys=atoi(a1);
  else if(!strcmp(cm,"snap"))snap(a1);
  else if(!strcmp(cm,"sig")){strcpy(sig,a1);sf=atof(a2);samp=atof(a3);soff=atof(a4);}
  else if(!strcmp(cm,"sw"))sw[atoi(a1)]=strtol(a2,0,0);
  else if(!strcmp(cm,"stat")){printf("%-14s t=%.3f pc=%08x pix=%llu samp=%llu trig=%llu dma=%u adc=%u tim1=%u PSC=%u ARR=%u TIM4=%u RAM:",a1,now/72e6,pc,(unsigned long long)lcdpix,(unsigned long long)nsamp,(unsigned long long)ntrig,irqcnt[27],irqcnt[34],irqcnt[43],REG(0x40000028),REG(0x4000002c),REG(0x4000083c));
    u8 m[20];if(a2[0]){uc_mem_read(uc,strtoul(a2,0,16),m,20);for(int i=0;i<20;i++)printf("%02x",m[i]);}puts("");fflush(stdout);}
  else if(!strcmp(cm,"flash")){uc_mem_read(uc,0x08000000,flash,65536);FILE*o=fopen(a1,"wb");fwrite(flash,1,65536,o);fclose(o);}
  else if(!strcmp(cm,"ram")){uc_mem_read(uc,0x20000000,ram,20480);FILE*o=fopen(a1,"wb");fwrite(ram,1,20480,o);fclose(o);}
 }
 return stop_req;}
