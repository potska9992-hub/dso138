/* ---- карта ---- */
#undef free
static int64_t esp_timer_get_time(){timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000000LL+t.tv_nsec/1000;}
static uint32_t esp_random(){return rand()*2u+1;}
#define MALLOC_CAP_DMA 1
#define MALLOC_CAP_8BIT 1
/* куча как у ESP32: несколько отдельных областей, память дробится */
static size_t RG[]={113000,72000,15000,5000};static std::map<size_t,size_t> frr;static std::map<void*,std::pair<size_t,size_t>>hm;static pthread_mutex_t hmu=PTHREAD_MUTEX_INITIALIZER;
static void hinit(){if(frr.empty()&&hm.empty()){if(getenv("RG"))sscanf(getenv("RG"),"%zu,%zu,%zu,%zu",RG,RG+1,RG+2,RG+3);size_t o=1000000;for(size_t z:RG){frr[o]=z;o+=1000000;}}}
static size_t heap_caps_get_free_size(int){pthread_mutex_lock(&hmu);hinit();size_t s=0;for(auto&q:frr)s+=q.second;pthread_mutex_unlock(&hmu);return s;}
static size_t heap_caps_get_largest_free_block(int){pthread_mutex_lock(&hmu);hinit();size_t s=0;for(auto&q:frr)s=std::max(s,q.second);pthread_mutex_unlock(&hmu);return s;}
#define IRAM_CAP 99
static size_t IRF=70000;static std::map<void*,size_t> irm;static bool in_iram(const void*p){return irm.count((void*)p);}
static void*heap_caps_malloc(size_t n,int cap){if(cap==99){if(n>IRF)return 0;void*p=malloc(n);irm[p]=n;IRF-=n;return p;}n=(n+15)&~7;pthread_mutex_lock(&hmu);hinit();void*p=0;for(auto it=frr.begin();it!=frr.end();++it)if(it->second>=n){size_t a=it->first,z=it->second;frr.erase(it);if(z>n)frr[a+n]=z-n;p=malloc(n);hm[p]={a,n};break;}pthread_mutex_unlock(&hmu);return p;}
static void hfree(void*p){if(!p)return;if(irm.count(p)){IRF+=irm[p];irm.erase(p);free(p);return;}pthread_mutex_lock(&hmu);if(hm.count(p)){auto b=hm[p];hm.erase(p);size_t a=b.first,z=b.second;auto n=frr.lower_bound(a);if(n!=frr.end()&&a+z==n->first){z+=n->second;n=frr.erase(n);}if(n!=frr.begin()){auto q=std::prev(n);if(q->first+q->second==a){q->second+=z;z=0;}}if(z)frr[a]=z;}pthread_mutex_unlock(&hmu);free(p);}
static std::vector<void*>wm;static void wifimem(bool on){if(on){for(int i=0;i<60;i++)wm.push_back(heap_caps_malloc(1500,1));}else{for(size_t i=0;i<wm.size();i++)if(!HOLE||i%8)hfree(wm[i]);wm.clear();}}
#define heap_caps_free hfree
#define ESP_ERR_INVALID_CRC 0x109
#define ESP_ERR_TIMEOUT 0x107
#define ESP_ERR_NO_MEM 0x101
static const char*esp_err_to_name(int e){return e==0x101?"ESP_ERR_NO_MEM":"ESP_X";}
typedef int gpio_num_t;
enum{GPIO_MODE_INPUT,GPIO_MODE_OUTPUT,GPIO_PULLUP_ONLY,GPIO_PULLDOWN_ONLY,GPIO_FLOATING,GPIO_INTR_ANYEDGE};
static void gpio_reset_pin(int){}static int DIR_[40];static void gpio_set_direction(int p,int m){DIR_[p]=m==GPIO_MODE_OUTPUT;}static void gpio_set_pull_mode(int,int){}static void gpio_pullup_en(int){}static void gpio_set_intr_type(int,int){}static void gpio_install_isr_service(int){}static void gpio_intr_enable(int){}
static void(*isrf)(void*);static int isrp;static void gpio_isr_handler_add(int p,void(*f)(void*),void*){isrp=p;isrf=f;}static void gpio_isr_handler_remove(int){isrf=0;}
typedef struct{int slot;int max_freq_khz;int flags;}sdmmc_host_t;
#define SDMMC_HOST_DEFAULT() {1,20000,0}
#define SDMMC_SLOT_CONFIG_DEFAULT() {4,0}
enum{SDMMC_HOST_FLAG_1BIT=1,SDMMC_SLOT_FLAG_INTERNAL_PULLUP=1};
typedef struct{sdmmc_host_t host;struct{char name[8];int mfg_id;unsigned serial;}cid;struct{int capacity,sector_size;}csd;int max_freq_khz;}sdmmc_card_t;
typedef struct{int width,flags;}sdmmc_slot_config_t;static int SDM=getenv("SDM")?atoi(getenv("SDM")):0;static bool insd=false;static int E40=0;
static FILE*img;static int CAP,PAUSE=0,wc_;static double KBS=1500;static bool DEAD=0;static long FLIP=0;static pthread_mutex_t im=PTHREAD_MUTEX_INITIALIZER;
static int sdmmc_card_init(const sdmmc_host_t*h,sdmmc_card_t*k){k->host=*h;k->max_freq_khz=40000;if(insd)printf("SDINIT %d\n",h->max_freq_khz);k->csd.capacity=CAP;k->csd.sector_size=512;k->cid.serial=0xABCD;return 0;}
static int sdmmc_get_status(sdmmc_card_t*){return DEAD;}
static void io(void*b,size_t s,size_t n,bool w){pthread_mutex_lock(&im);fseek(img,s*512L,0);if(w){fwrite(b,512,n,img);fflush(img);}else{fread(b,512,n,img);if(FLIP&&s<=(size_t)FLIP&&s+n>(size_t)FLIP)((char*)b)[(FLIP-s)*512+7]^=4;}pthread_mutex_unlock(&im);}
static int sdmmc_write_sectors(sdmmc_card_t*k_,const void*b,size_t s,size_t n){if(DEAD)return 0x107;if(insd&&k_->host.max_freq_khz>20000&&E40++==(getenv("CRC40")?atoi(getenv("CRC40")):-9))return 0x109;if(!insd&&!dma_on){printf("DMA OFF\n");return 0x105;}usleep(n*512/(insd?KBS*2:KBS)*1000);if(PAUSE&&++wc_%200==0)usleep(PAUSE*1000);io((void*)b,s,n,1);return 0;}
static int sdmmc_read_sectors(sdmmc_card_t*k_,void*b,size_t s,size_t n){if(DEAD)return 0x107;if(insd&&k_->host.max_freq_khz>20000&&E40++==(getenv("CRC40")?atoi(getenv("CRC40")):-9))return 0x109;if(!insd&&!dma_on){printf("DMA OFF\n");return 0x105;}io(b,s,n,0);return 0;}
extern "C"{DSTATUS disk_status(BYTE){return 0;}DSTATUS disk_initialize(BYTE){return 0;}
DRESULT disk_read(BYTE,BYTE*b,LBA_t s,UINT n){io(b,s,n,0);return RES_OK;}DRESULT disk_write(BYTE,const BYTE*b,LBA_t s,UINT n){io((void*)b,s,n,1);return RES_OK;}
DRESULT disk_ioctl(BYTE,BYTE c,void*p){if(c==GET_SECTOR_COUNT)*(LBA_t*)p=CAP;if(c==GET_BLOCK_SIZE)*(DWORD*)p=1;return RES_OK;}}
enum{SPI2_HOST=1,SPI3_HOST=2,SPI_DMA_CH_AUTO=3,SPI_DMA_CH1=1,SPI_DMA_CH2=2,SPI_DEVICE_NO_DUMMY=64};
typedef struct{int mosi_io_num,miso_io_num,sclk_io_num,quadwp_io_num,quadhd_io_num,max_transfer_sz;}spi_bus_config_t;
#define SDSPI_HOST_DEFAULT() {0,0}
typedef struct{int host_id,gpio_cs;}sdspi_device_config_t;
#define SDSPI_DEVICE_CONFIG_DEFAULT() {0,0}
typedef struct{bool format_if_mount_failed;int max_files;}esp_vfs_fat_mount_config_t;
static FATFS fs_;static sdmmc_card_t cd;
static std::vector<void*> mm;static void munm(){for(void*p:mm)hfree(p);mm.clear();}
static int esp_vfs_fat_sdspi_mount(const char*,sdmmc_host_t*h,void*,void*,sdmmc_card_t**c){for(int n:{20000,4200,1200,900}){void*p=heap_caps_malloc(n,1);if(!p){munm();return 0x101;}mm.push_back(p);}if(f_mount(&fs_,"0:",1)){munm();return -1;}cd.host=*h;strcpy(cd.cid.name,"SD32G");sdmmc_card_init(h,&cd);*c=&cd;return 0;}
static int esp_vfs_fat_sdmmc_mount(const char*a,sdmmc_host_t*h,sdmmc_slot_config_t*,void*,sdmmc_card_t**c){if(!SDM)return 0x107;insd=true;return esp_vfs_fat_sdspi_mount(a,h,0,0,c);}static int sdmmc_host_init(){return SDM?0:0x107;}static int sdmmc_host_init_slot(int,void*){return 0;}static void sdmmc_host_deinit(){}
static void esp_vfs_fat_sdcard_unmount(const char*,sdmmc_card_t*){munm();f_mount(0,"0:",0);}
typedef int sdspi_dev_handle_t;static int sdspi_host_init(){return 0;}static int sdspi_host_init_device(void*,int*h){*h=1;return 0;}static int sdspi_host_remove_device(int){return 0;}static int sdspi_host_deinit(){return 0;}
static int ff_diskio_get_drive(BYTE*d){*d=0;return 0;}static void ff_diskio_register_sdmmc(int,sdmmc_card_t*k){k->csd.capacity=CAP;}static void ff_diskio_unregister(int){}
static void card_init(int mb){CAP=mb*2048;if(getenv("RST")){img=fopen("card.img","r+");return;}img=fopen("card.img","w+");ftruncate(fileno(img),CAP*512L);static uint8_t w[65536];MKFS_PARM m={FM_FAT32,2,0,0,2048};int e=f_mkfs("0:",&m,w,sizeof w);FATFS f;FIL x;UINT n;f_mount(&f,"0:",1);const char*nm[]={"FOTO1.JPG","README.TXT","MUSIC.MP3"};for(int i=0;i<3;i++){f_open(&x,(std::string("0:/")+nm[i]).c_str(),FA_WRITE|FA_CREATE_ALWAYS);for(int k=0;k<=i*5;k++)f_write(&x,w,60000,&n);f_close(&x);}f_mkdir("0:/PAPKA");f_mount(0,"0:",0);printf("mkfs %d\n",e);}
/* ответы карты на медленные команды ножками */
static int lv[40];static uint8_t sh_,osh=0xFF,osn=0xFF;static int bits,cnt_;static uint8_t c6[6];static int cn_=-1;static uint8_t oq[16];static int ol;static bool spi_;static int acmd;
static void byte_in(uint8_t b){osn=0xFF;if(ol){osn=oq[0];memmove(oq,oq+1,--ol);}else if(cn_<0&&(b&0xC0)==0x40){cn_=0;}
 if(cn_>=0){c6[cn_++]=b;if(cn_==6){cn_=-1;uint8_t c=c6[0]&63;oq[0]=0xFF;ol=1;if(c==0&&cnt_>=74){spi_=1;oq[ol++]=1;}else if(!spi_)ol=0;else if(c==8){uint8_t r[]={1,0,0,c6[3],c6[4]};memcpy(oq+1,r,5);ol=6;}else if(c==55)oq[ol++]=1;else if(c==41)oq[ol++]=++acmd>5?0:1;else oq[ol++]=4;}}}
static void gpio_set_level(int p,int v){if(p==14&&!v&&lv[14]&&!lv[26]&&!bits)osh=osn;if(p==14&&v&&!lv[14]){cnt_++;if(!lv[26]){sh_=sh_<<1|lv[13];if(++bits==8){bits=0;byte_in(sh_);}}else{bits=0;}}lv[p]=v;}
/* ---- сам DSO: настоящая прошивка в эмуляторе процессора ---- */
#include <unicorn/unicorn.h>
typedef uint32_t u32;typedef uint8_t u8;typedef uint16_t u16;
static uc_engine*uc;static u32 Rg_[0x30000/4];
#define REG(a) Rg_[((a)-0x40000000)/4]
static u16 FBUF[240][320];static volatile int KEYS=0;static uint64_t now=0;static volatile bool rstq=true;static bool regset=false;static u32 rr[20];static int jk=0;
static int cs=1,rs=1,wrp=1,rdp_=1;static u8 cmd_;static int npp;static u16 x0,x1,y0_,y1_,cx,cy;static u8 par[8];static int hib,idn;static u8 hi;
static u32 oB=0xffff,oC=0xffff;static std::atomic<u32> oA{0xffff};
static void px(u16 c){if(cy<240&&cx<320)FBUF[cy][cx]=c;if(++cx>x1){cx=x0;if(++cy>y1_)cy=y0_;}}
static void lcd_w(u8 d){if(!rs){cmd_=d;npp=0;hib=0;idn=0;if(d==0x2c){cx=x0;cy=y0_;}return;}if(cmd_==0x2c){if(!hib){hi=d;hib=1;}else{hib=0;px(hi<<8|d);}return;}if(npp<8)par[npp]=d;npp++;if(cmd_==0x2a&&npp==4){x0=par[0]<<8|par[1];x1=par[2]<<8|par[3];}if(cmd_==0x2b&&npp==4){y0_=par[0]<<8|par[1];y1_=par[2]<<8|par[3];}}
static void pins(u32 b,u32 c){int r=b>>10&1;if(rdp_&&!r&&!cs)idn++;rdp_=r;cs=c>>13&1;rs=c>>14&1;int w=c>>15&1;oB=b;oC=c;if(!wrp&&w&&!cs)lcd_w(b);wrp=w;}
static int SWV[4]={0,0x600,0x600,0xA00};static uint64_t adn,sk;static u32 af,apos;static int CONST=-1;
static int sigv(uint64_t k){if(CONST>=0)return CONST;int64_t p=k%4000;int v=p<2000?700+p*3/4:2200-(p-2000)*3/4;if(k/857143%5==4)v=2048+(v-1450)/8;if(getenv("NOISE")){static int ns=atoi(getenv("NOISE"));v+=(int)((uint32_t)(k*2654435761u)>>20)%(2*ns)-ns;}if((k/3000000)&&k%3000000<40)v=3900;return v;}
static int pal(int i){u32 m=REG(0x40010800)>>(i*4)&15;return (m&3)&&!(m&8)?oA>>i&1:i==5&&DIR_[18]?lv[18]&1:i==6?1:0;}   /* PA4..6 */
static int WIR[3]={5,8,9},MAXHZ=99000000,SLIP=0; /* TP i пришла на D (8 = D18, 9 = D19) */
static int gpio_get_level(int p){if(p==27){if(DEAD||lv[26]||SDM)return 1;return osh>>(bits?8-bits:0)&1;}for(int i=0;i<3;i++)if((WIR[i]>=8?WIR[i]+10:WIR[i])==p)return pal(4+i);return p>=5&&p<=19&&p!=13&&p!=14?0:1;}
static void rdy(){auto f=isrf;if(f)f(0);}
static void setA(u32 v){u32 o=oA;oA=v;if((o^v)&0x10)rdy();if((o^v)&0x80)jk++;}
static std::atomic<int> dmaL{0},dmaTC{0};static std::atomic<u32> dmaA{0};static std::atomic<bool> armed{false};
static int64_t armt;static int late;static int64_t lmax;static void arm(){bool a=(REG(0x40020030)&1)&&(REG(0x40013000)&0x240)==0x240&&(REG(0x40013004)&2)&&!(REG(0x4001300C&~3u)&0);if(a&&!armed)armt=esp_timer_get_time();armed=a;}
static bool t1p;static uint64_t t1n;static int nj2;static u32 stk[4];static uint64_t stl;static bool stp,t2p,t4p;static uint64_t t2n,t4n;static u32 iser;
static u32 emu_rd(uint32_t a){if(a==0x40010C08)return ~(KEYS<<12)&0xF000;return Rg_[(a-0x40000000)/4];}
static uint64_t rcb(uc_engine*,uint64_t off,unsigned sz,void*){u32 a=0x40000000+off,w=a&~3,v=REG(w);
 switch(w){case 0x40021000:v&=~0x02020000;v|=(v&0x10000)<<1;v|=(v&0x01000000)<<1;break;case 0x40021004:v=(v&~0xc)|((v&3)<<2);break;
 case 0x40010C08:v=(oB&0x0f00)|(~(KEYS<<12)&0xF000);v|=(REG(0x40010C00)&0x33333333)==0x33333333?(oB&255):(cmd_==0xd3?(const u8[]){0,0,0x93,0x41}[(idn-1)&3]:0);break;
 case 0x40013008:v=2;break;case 0x40010808:v=0;for(int i=4;i<7;i++)v|=pal(i)<<i;v|=oA&0x80;break;case 0x40012408:case 0x40012808:v&=~0xcu;break;case 0x40012800:v|=2;break;case 0x4001284C:v=SWV[REG(0x40012834)&3];break;case 0x40020000:v=af|(dmaTC?0x600:0);break;case 0x4001080C:v=oA;break;case 0x40010C0C:v=oB;break;case 0x4001100C:v=oC;break;}
 if(sz==2)v=(a&2)?v>>16:v&0xffff;else if(sz==1)v=v>>(8*(a&3))&255;return v;}
static void wcb(uc_engine*,uint64_t off,unsigned,uint64_t val,void*){u32 a=0x40000000+off,w=a&~3,v=val;
 switch(w){case 0x40010810:setA((oA|(v&0xffff))&~(v>>16));return;case 0x40010814:setA(oA&~(v&0xffff));return;case 0x4001080C:setA(v);return;
 case 0x40010C10:pins((oB|(v&0xffff))&~((v>>16)&~v),oC);return;case 0x40010C14:pins(oB&~v&0xffff,oC);return;case 0x40010C0C:pins(v,oC);return;
 case 0x40011010:pins(oB,(oC|(v&0xffff))&~((v>>16)&~v));return;case 0x40011014:pins(oB,oC&~v&0xffff);return;case 0x4001100C:pins(oB,v);return;
 case 0x40000010:t2p=t2p&&(v&1);return;case 0x40000810:t4p=t4p&&(v&1);return;case 0x40000014:case 0x40000814:return;
 case 0x40020004:if(v&0xF00)dmaTC=0;af&=~(v&15);return;case 0x40012C10:t1p=t1p&&(v&1);return;case 0x40012C14:return;
 case 0x40020008:if((v&1)&&!(REG(w)&1))apos=0;break;case 0x40012C00:if((v&1)&&!(REG(w)&1))t1n=now+(REG(0x40012C28)+1)*(REG(0x40012C2C)+1);break;
 case 0x4002100C:if((v&0x1000)&&!(REG(w)&0x1000)){REG(0x40013000)=REG(0x40013004)=0;armed=false;}break;
 case 0x40020034:dmaL=v;break;case 0x4002003C:dmaA=v;break;
 case 0x40000000:if((v&1)&&!(REG(w)&1))t2n=now+(REG(0x40000028)+1)*(REG(0x4000002C)+1);break;
 case 0x40000800:if((v&1)&&!(REG(w)&1))t4n=now+(REG(0x40000828)+1)*(REG(0x4000082C)+1);break;}
 REG(w)=v;if(w==0x40020030||w==0x40013000||w==0x40013004)arm();}
static uint64_t sr(uc_engine*,uint64_t off,unsigned,void*){if(off==0x10)return stk[0];if(off==0x18)return stk[1]-(now-stl)%(stk[1]+1);return 0;}
static void sw_(uc_engine*,uint64_t off,unsigned,uint64_t v,void*){if(off==0x10){stk[0]=v;stl=now;}if(off==0x14)stk[1]=v;if(off==0x100)iser|=v;if(off==0x180)iser&=~v;}
static uint64_t dr(uc_engine*,uint64_t off,unsigned,void*){return off==4?(u32)now:0;}static void dw(uc_engine*,uint64_t,unsigned,uint64_t,void*){}
static void emu_reset(){rstq=true;regset=false;}
static void emu_regs(int r,uint32_t v){rr[r]=v;if(r==15)regset=true;}
static bool badm(uc_engine*u,uc_mem_type,uint64_t a,int,int64_t,void*){u32 pc;uc_reg_read(u,UC_ARM_REG_PC,&pc);static int k;if(k++<5){printf("EMU BAD %lx pc=%x\n",(long)a,pc);fflush(stdout);}return false;}
static void*emu_loop(void*){
 uc_open(UC_ARCH_ARM,UC_MODE_THUMB|UC_MODE_MCLASS,&uc);uc_ctl_set_cpu_model(uc,UC_CPU_ARM_CORTEX_M3);
 uc_mem_map_ptr(uc,0x08000000,65536,UC_PROT_ALL,tg.fl);uc_mem_map_ptr(uc,0x20000000,20480,UC_PROT_ALL,tg.ram);uc_mem_map(uc,0x10000000,4096,UC_PROT_ALL);u16 bx[8]={0xe7fe,0xe7fe};uc_mem_write(uc,0x10000000,bx,16);
 uc_mmio_map(uc,0x40000000,0x30000,rcb,0,wcb,0);uc_mmio_map(uc,0xE000E000,0x1000,sr,0,sw_,0);uc_mmio_map(uc,0xE0001000,0x1000,dr,0,dw,0);uc_hook h;uc_hook_add(uc,&h,UC_HOOK_MEM_INVALID,(void*)badm,0,1,0);
 static const int rg[]={UC_ARM_REG_R0,UC_ARM_REG_R1,UC_ARM_REG_R2,UC_ARM_REG_R3,UC_ARM_REG_R12,UC_ARM_REG_LR,UC_ARM_REG_SP,UC_ARM_REG_XPSR};
 u32 pc=0,saved[9],vb=0x08000000;bool in=false,dead=false;int64_t T0=esp_timer_get_time();uint64_t N0=0;u32 rnd=1;
 for(;;){
  if(tg.halt||tg.nrst){usleep(200);T0=esp_timer_get_time();N0=now;continue;}
  if(rstq){rstq=false;uc_ctl_flush_tb(uc);u32 sp;if(regset){sp=rr[13];pc=rr[15];vb=0x20000A00u;regset=false;printf("EMU RAM START %x\n",pc);}else{sp=*(u32*)tg.fl;pc=*(u32*)(tg.fl+4)&~1u;vb=0x08000000;printf("EMU RESET pc=%x\n",pc);}fflush(stdout);dead=pc>>24!=8&&pc>>24!=0x20;uc_reg_write(uc,UC_ARM_REG_SP,&sp);memset(Rg_,0,sizeof Rg_);iser=0;stk[0]=0;in=false;armed=false;dmaTC=0;t2p=t4p=stp=t1p=false;af=0;setA(0xffff);}
  if(dead){usleep(1000);continue;}
  rnd=rnd*1103515245+12345;int n=40+(rnd>>16)%17;
  int e=uc_emu_start(uc,pc|1,pc==0x10000000?0:0x10000000,0,n);uc_reg_read(uc,UC_ARM_REG_PC,&pc);if(e){printf("EMU ERR %s pc=%x\n",uc_strerror((uc_err)e),pc);fflush(stdout);dead=true;continue;}
  now+=n*1.6;
  if((stk[0]&1)&&now-stl>stk[1]){stl+=stk[1]+1;stp=true;}
  if((REG(0x40000000)&1)&&now>=t2n){t2n+=(REG(0x40000028)+1)*(REG(0x4000002C)+1);t2p=true;}
  if((REG(0x40000800)&1)&&now>=t4n){t4n+=(REG(0x40000828)+1)*(REG(0x4000082C)+1);t4p=true;}
  if((REG(0x40012C00)&1)&&(REG(0x40012C0C)&1)&&!(REG(0x40012C08)&7)&&now>=t1n){t1n+=(REG(0x40012C28)+1)*(REG(0x40012C2C)+1);t1p=true;}
  if((REG(0x40012408)&0x103)==0x103&&(REG(0x40020008)&0x21)==0x21){u32 L=REG(0x4002000C),A=REG(0x40020014)-0x20000000;while(adn<=now){adn+=84;if(L&&A+L*2<=20480){*(u16*)(tg.ram+A+apos*2)=sigv(sk);if(apos==0&&sk==0){printf("ADC START\n");fflush(stdout);}sk++;if(++apos==L/2){if(af&4)printf("ADC OVERRUN\n");af|=5;}if(apos>=L){if(af&2)printf("ADC OVERRUN\n");af|=3;apos=0;}}}}else {adn=now;sk=0;}
  if(pc==0x10000000&&in){for(int i=0;i<8;i++)uc_reg_write(uc,rg[i],&saved[i]);pc=saved[8];in=false;}
  if(!in){u32 pm;uc_reg_read(uc,UC_ARM_REG_PRIMASK,&pm);int q=0;if(!(pm&1)){if(t4p&&(iser>>30&1)&&(REG(0x4000080C)&1))q=46;else if(dmaTC&&(iser>>13&1))q=29;else if((af&15)&&(iser>>11&1)&&(REG(0x40020008)&6))q=27;else if(t1p&&(iser>>25&1))q=41;else if(t2p&&(iser>>28&1)&&(REG(0x4000000C)&1))q=44;else if(stp&&(stk[0]&2)){q=15;stp=false;}}
   if(q){for(int i=0;i<8;i++)uc_reg_read(uc,rg[i],&saved[i]);saved[8]=pc;in=true;u32 l=0x10000001,ns=(saved[6]-32)&~7u;uc_reg_write(uc,UC_ARM_REG_LR,&l);uc_reg_write(uc,UC_ARM_REG_SP,&ns);u32 vec;uc_mem_read(uc,vb+q*4,&vec,4);pc=vec&~1u;}}
  if((now&0xFFF)<100){int64_t ah=(int64_t)((now-N0)/72)-(esp_timer_get_time()-T0);if(ah>300)usleep(ah);else if(ah<-1500){if(ah<-6000){printf("EMUSTALL %d f%d\n",(int)-ah,0);fflush(stdout);}T0=esp_timer_get_time();N0=now;}}
 }}
static void emu_start(){pthread_t t;pthread_create(&t,0,emu_loop,0);}
/* ESP забирает посылку */
typedef struct SD{int hz,mode;}*spi_device_handle_t;typedef struct{int flags;size_t length,rxlength;void*rx_buffer;const void*tx_buffer;}spi_transaction_t;
typedef struct{int mode,clock_speed_hz,input_delay_ns,spics_io_num,flags,queue_size;}spi_device_interface_config_t;
static int spi_bus_initialize(int h,spi_bus_config_t*b,int){dma_on=true;if(h==2){bool ok=b->sclk_io_num==(WIR[1]>=8?WIR[1]+10:WIR[1])&&b->miso_io_num==(WIR[2]>=8?WIR[2]+10:WIR[2]);if(!ok){printf("BAD SPI PINS\n");fflush(stdout);}}return 0;}static void spi_bus_free(int h){dma_on=false;}
static int spi_bus_add_device(int,spi_device_interface_config_t*d,spi_device_handle_t*h){*h=new SD{d->clock_speed_hz,d->mode};return 0;}static void spi_bus_remove_device(spi_device_handle_t h){delete h;}
static int spi_device_transmit(spi_device_handle_t h,spi_transaction_t*t){int n=t->length/8;uint8_t*o=(uint8_t*)t->rx_buffer;memset(o,255,n);
 if(armed&&dmaL>0){if(n>100){int64_t L=esp_timer_get_time()-armt;if(L>5000){late++;if(L>lmax)lmax=L;printf("LATE %d %d\n",late,(int)L);fflush(stdout);}}int k=dmaL<n?(int)dmaL:n;static long c;bool slip=SLIP&&++c%SLIP==0;if(slip)k-=1;u32 a=dmaA;memcpy(o,tg.ram+(a-0x20000000),k);if(slip)for(int i=n-1;i>0;i--)o[i]=o[i]<<3|o[i-1]>>5;dmaA=a+k;if(h->hz>MAXHZ&&rand()%3==0)o[rand()%n]^=8;{int64_t q=esp_timer_get_time();usleep(n*8*1000000LL/h->hz);q=esp_timer_get_time()-q;if(q>4000){printf("OVERSLEEP %d frame %d\n",(int)q,n>100?*(int*)(o+4):-1);fflush(stdout);}}if((dmaL-=k)==0){armed=false;dmaTC=1;}}else usleep(n*8*1000000LL/h->hz);return 0;}
#define free hfree
#define malloc(n) heap_caps_malloc(n,1)

uint32_t rg_(uint32_t a){return Rg_[(a-0x40000000)/4];}
