#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cstdarg>
#include <string>
#include <map>
#include <vector>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <openssl/evp.h>
extern "C" {
#include "ff.h"
#include "diskio.h"
}
#include <atomic>
#include <cctype>

static uint32_t millis();
static uint32_t emu_rd(uint32_t a);static void emu_reset();static void emu_regs(int r,uint32_t v);
/* ---- STM32F103C8 на уровне проводов SWD ---- */
struct T{ uint8_t fl[65536]; uint8_t ram[20480]; bool lockF=true,optl=true; uint32_t cr=0x80,sr=0,ar=0; int ks=0; bool rdp=false; uint32_t dhcsr=0,demcr=0; bool halt=false; long bsy=0; int resets=0;
 uint32_t csw=0,tar=0,sel=0,ctrl=0,rdb=0; bool dead=false,sticky=false; int noise=0; long clkn=0; int progs=0,erases=0; int dropAt=0;
 uint32_t bus(uint32_t a,int w,uint32_t v,bool wr,bool&err){ uint32_t al=a&~3u; int sh=(a&3)*8;
  if(a>=0x08000000&&a<0x08010000){uint8_t*p=fl+(al-0x08000000);if(wr){ if(cr&1){ if(w!=2){sr|=4;return 0;} uint16_t h=v>>sh,*q=(uint16_t*)(fl+(a-0x08000000)); if(*q!=0xFFFF&&h){sr|=4;}else{*q=h;sr|=0x20;progs++;bsy=clkn+20;} if(dropAt&&progs==dropAt)dead=true;} else err=true; return 0;} if(rdp){err=true;return 0;} return *(uint32_t*)p;}
  if(a>=0x20000000&&a<0x20005000){uint8_t*p=ram+(a-0x20000000);if(wr){v>>=sh;memcpy(p,&v,w);return 0;}return *(uint32_t*)(ram+(al-0x20000000));}
  if(wr)switch(a){case 0x40022004:if(v==0x45670123)ks=1;else if(v==0xCDEF89AB&&ks==1){cr&=~0x80;}else ks=0;return 0;case 0x40022008:if(v==0xCDEF89AB)cr|=0x200;return 0;case 0x4002200C:sr&=~v;return 0;case 0x40022014:ar=v;return 0;
   case 0x40022010:if(cr&0x80)return 0;cr=(v&0x3FF)|(v&0x80);if(v&0x40){if(v&2){memset(fl+((ar-0x08000000)&~1023u&65535),255,1024);erases++;}if(v&4){memset(fl,255,65536);}bsy=clkn+3000;}return 0;
   case 0x1FFFF800:if(cr&0x10&&(v&0xFFFF)==0xA5){if(rdp)memset(fl,255,65536);rdp=false;}return 0;
   case 0xE000EDF0:if(v>>16==0xA05F){dhcsr=v&0xFFFF;bool h=(v&2)&&(v&1);if(halt&&!h)runt=millis();halt=h&&!nrst;}return 0;case 0xE000EDFC:demcr=v;return 0;case 0xE000ED0C:if(v==0x05FA0004){resets++;cr=0x80;ks=0;halt=(demcr&1)&&(dhcsr&1);rstst=true;if(!halt)runt=millis();emu_reset();}return 0;}
  else switch(al){case 0x4002200C:return sr|(clkn<bsy);case 0x40022010:return cr;case 0x4002201C:return 0x3FFFFFC|(rdp?2:0);case 0x40022020:return ~0u;case 0xE0042000:return 0x20036410;case 0x1FFFF7E0:return 0xFFFF0040;case 0x1FFFF7E8:return 0x11223344;case 0x1FFFF7EC:return 0x55667788;case 0x1FFFF7F0:return 0x99AABBCC;case 0xE000EDF0:{uint32_t q=dhcsr|(halt?1<<17:0)|1<<16|(rstst||nrst?1<<25:0);rstst=false;return q;}case 0xE000EDFC:return demcr;}
  if(!wr&&(al>>16==0x4001))return emu_rd(al);
  if(wr&&a==0xE000EDF8){dcr=v;return 0;}if(wr&&a==0xE000EDF4){emu_regs(v&31,dcr);return 0;}if(wr&&a==0xE000ED08)return 0;
  err=true;return 0;}
 uint32_t dcr=0;
 /* линия */
 int st=0,n=0;uint32_t sh=0;int req=0;int ones=0;bool drv=false;int dout=1;uint64_t os=0;int on=0;bool on_=false,jt=false;uint32_t seq=0;int ackv=0;bool rdop=false;uint32_t wd=0;int wn=0;
 uint32_t apread(int a){bool e=false;uint32_t r=0;if(a==0)return csw;if(a==4)return tar;if(a==12){int w=1<<(csw&3);r=bus(tar,w,0,false,e);if((csw>>4&3)==1)tar=(tar&~1023u)|((tar+w)&1023);}if(e)sticky=true;return r;}
 void apwrite(int a,uint32_t v){bool e=false;if(a==0)csw=v&~0x40u|0x40;if(a==4)tar=v;if(a==12){int w=1<<(csw&3);bus(tar,w,v,true,e);if((csw>>4&3)==1)tar=(tar&~1023u)|((tar+w)&1023);}if(e)sticky=true;}
 bool killer=false,nrst=false;uint32_t runt=0;bool rstst=false;
 void press(bool b){if(b){nrst=true;halt=false;cr=0x80;ks=0;sticky=false;}else{nrst=false;resets++;rstst=true;if((demcr&1)&&(dhcsr&1))halt=true;else runt=millis();}}
 bool off(){return killer&&!nrst&&!halt&&millis()-runt>3;}
 void rise(int d){ clkn++; if(dead||off()){drv=false;return;}
  if(d&&!drv){if(++ones>=50){on_=true;st=0;jt=false;seq=0;n=0;}}else if(!drv){ones=0;}
  switch(st){case 0: if(d){n=1;sh=1;st=1;} break;
   case 1: sh|=d<<n;if(++n==8){st=0;if(ones>=8)break;int ap=sh>>1&1,r=sh>>2&1,a=(sh>>3&3)<<2;int p=(ap+r+(a>>2&1)+(a>>3&1))&1;if((sh>>5&1)!=p||(sh&0x40)||!(sh&0x80))break;
      req=ap|r<<1;rdop=r;addr=a;bool busy=clkn<bsy&&ap&&false;ackv=1;if(ap&&bsyw>0&&!r){}if(sticky&&!(ap==0&&((a==0)||(a==4&&r))))ackv=4;
      if(clkn<bsy&&ap&&(tar>>16==0x0800))ackv=2; uint32_t v=0;if(ackv==1&&r){if(ap){v=rdb;rdb=apread(a);}else v=a==0?0x1BA01477:a==4?(ctrl|(ctrl&0x50000000)<<1|(sticky?0x20:0)):a==12?rdb:0;}
      os=ackv;on=3;if(ackv==1&&r){uint64_t q=v;int par=__builtin_popcount(v)&1;if(noise&&rand()%noise==0)q^=1;os|=(q|(uint64_t)par<<32)<<3;on=36;}st=2;n=0;} break;
   case 2: /* turnaround прошёл */ drv=true;dout=os&1;os>>=1;st=3;n=1;break;
   case 3: if(n<on){dout=os&1;os>>=1;n++;}else{drv=false;st=5;}break;
   case 5: /* второй turnaround */ st=(ackv==1&&!rdop)?4:0;n=0;wd=0;ones=0;break;
   case 4: if(n<32){wd|=(uint32_t)d<<n;n++;}else{int par=__builtin_popcount(wd)&1;if(par==d){if(req&1)apwrite(addr,wd);else if(addr==0){if(wd&0x1E)sticky=false;}else if(addr==4)ctrl=wd&0x50000000;}else printf("PARITY\n");st=0;ones=0;}break;}
 }
 int addr=0,bsyw=0;
} tg;
static uint32_t gout=0,gen=0;static int SWAP=0,OFF=0;static pthread_mutex_t gm=PTHREAD_MUTEX_INITIALIZER;
static int lineIO(){int b=SWAP?22:21;return tg.drv?tg.dout:(gen>>b&1)?(gout>>b&1):1;}
static void upd(uint32_t no,uint32_t ne){int c=SWAP?21:22;int o=(gen>>c&1)?(gout>>c&1):1;gout=no;gen=ne;int q=(gen>>c&1)?(gout>>c&1):1;if(!OFF&&!o&&q)tg.rise(lineIO());}
#define SIM
#define P_SET(m) upd(gout|(m),gen)
#define P_CLR(m) upd(gout&~(m),gen)
#define P_OUT(m) upd(gout,gen|(m))
#define P_IN(m) upd(gout,gen&~(m))
static uint32_t P_GET(uint32_t m){int b=SWAP?22:21;if(OFF)return m;if(m==1u<<b)return lineIO()?m:0;int c=SWAP?21:22;return (gen>>c&1)?((gout>>c&1)?m:0):m;}
/* ---- Arduino ---- */
struct String{std::string s;String(){}String(const char*c):s(c){}String(std::string c):s(c){}const char*c_str()const{return s.c_str();}bool operator==(const char*c)const{return s==c;}size_t length()const{return s.size();}};
static uint32_t millis(){timespec t;clock_gettime(CLOCK_MONOTONIC,&t);static long b=t.tv_sec;return (t.tv_sec-b)*1000+t.tv_nsec/1000000;}
static void delay(int n){usleep(n*1000);}static void esp_rom_delay_us(int n){tg.clkn+=n;}
#define pinMode(...)
static void digitalWrite(int,int){}
enum{OUTPUT,INPUT_PULLUP};static int BOOTB=1;static int digitalRead(int){return BOOTB;}
extern char**environ;static int HOLE=getenv("HOLE")?atoi(getenv("HOLE")):0;void ESPr();
static std::string md5s(const std::string&d){unsigned char o[16];unsigned n;EVP_Digest(d.data(),d.size(),o,&n,EVP_md5(),0);char h[33];for(int i=0;i<16;i++)sprintf(h+2*i,"%02x",o[i]);return h;}
struct MD5Builder{std::string d;void begin(){d="";}void add(const uint8_t*b,size_t n){d.append((char*)b,n);}void calculate(){}String toString(){return String(md5s(d));}};
static const char*MYMD5="00000000000000000000000000000000";
struct ESPC{uint32_t c=0;uint32_t getCycleCount(){return c+=1000;}uint32_t getFreeHeap();String getSketchMD5(){return String(MYMD5);}uint32_t getMaxAllocHeap(){return 60000;}void restart();}ESP;
void ESPr();void ESPC::restart(){ESPr();}
struct{std::string d,m;size_t sz;bool begin(size_t n){sz=n;d="";return true;}void setMD5(const char*x){m=x;}size_t write(uint8_t*b,size_t n){d.append((char*)b,n);return n;}void abort(){}bool end(bool){bool k=md5s(d)==m&&d.size()==sz;printf("OTA %d %zu\n",k,d.size());fflush(stdout);return k;}const char*errorString(){return "e";}}Update;
extern "C" int esp_reset_reason(){return getenv("RST")?atoi(getenv("RST")):1;}
enum{ESP_RST_POWERON=1,ESP_RST_SW=3,ESP_RST_PANIC,ESP_RST_INT_WDT,ESP_RST_TASK_WDT,ESP_RST_WDT,ESP_RST_BROWNOUT=9};static void crash();
#define RTC_NOINIT_ATTR
struct Preferences{std::map<std::string,std::string>m;bool begin(const char*,bool){if(getenv("RST")||getenv("PREF")){FILE*f=fopen("prefs.sav","rb");int a,b;while(f&&fread(&a,4,1,f)==1){fread(&b,4,1,f);std::string x(a,0),y(b,0);fread(&x[0],1,a,f);fread(&y[0],1,b,f);m[x]=y;}if(f)fclose(f);}return true;}void save(){FILE*f=fopen("prefs.sav","wb");for(auto&q:m){int a=q.first.size(),b=q.second.size();fwrite(&a,4,1,f);fwrite(&b,4,1,f);fwrite(q.first.data(),1,a,f);fwrite(q.second.data(),1,b,f);}fclose(f);}size_t getString(const char*k,char*b,size_t n){if(!m.count(k))return 0;snprintf(b,n,"%s",m[k].c_str());return m[k].size()+1;}void putString(const char*k,const char*v){m[k]=v;}void remove(const char*k){m.erase(k);}void putInt(const char*k,int v){m[k]=std::to_string(v);}int getInt(const char*k,int d){return m.count(k)?atoi(m[k].c_str()):d;}void putBytes(const char*k,const void*b,size_t n){m[k]=std::string((const char*)b,n);}size_t getBytes(const char*k,void*b,size_t n){if(!m.count(k)||m[k].size()>n)return 0;memcpy(b,m[k].data(),m[k].size());return m[k].size();}bool getBool(const char*k,bool d){return m.count(k)?m[k]=="1":d;}void putBool(const char*k,bool v){m[k]=v?"1":"0";}};
enum{WIFI_STA=1,WL_CONNECTED=3,WL_IDLE=0,WIFI_SCAN_RUNNING=-1,WIFI_AP_STA=3,WIFI_AUTH_OPEN=0,WIFI_OFF=9};
struct IP{String toString(){return String("127.0.0.1");}};
static int NONET=getenv("NONET")?1:0;static bool dma_on=true;static int64_t TSET=getenv("TOK")?1:0;static time_t simtime(time_t*p){time_t t=TSET&&millis()>TSET||TSET==1?::time(0):1000;if(p)*p=t;return t;}
struct{int st=0;std::string s;uint32_t t=0;int sc=-2;uint32_t tb=0;bool okp=false;int status(){if(tb&&millis()-tb>1500){st=okp?3:0;tb=0;}return st;}String SSID(){return String(s);}IP localIP(){return IP();}int RSSI(){return -55;}int scanComplete(){if(sc==-1&&millis()-t>1200)sc=3;return sc;}void scanDelete(){sc=-2;}int scanNetworks(bool as=false){if(!as){usleep(1200000);return NONET?0:3;}sc=-1;t=millis();return -1;}String SSID(int i){const char*n[]={"Dom \"5\"","Sosed","Dom \"5\""};return String(n[i]);}int RSSI(int i){return -50-i*9;}int encryptionType(int i){return i==1?0:3;}void disconnect(bool){st=0;tb=0;}void begin(const char*a,const char*p){s=a;okp=!strcmp(p,"parol&1+2");tb=millis();if(!tb)tb=1;}int softAPgetStationNum(){return 0;}void persistent(bool){}void setAutoReconnect(bool){}int md=0;void mode(int m){extern void wifimem_(bool);if((m==3||m==1)&&md!=3&&md!=1)wifimem_(1);if(m==9&&(md==3||md==1))wifimem_(0);md=m;if(m==9)st=0;printf("WIFI %d\n",m);fflush(stdout);}int getMode(){return md;}void setSleep(bool){}void softAP(const char*,const char*){}}WiFi;
struct{void begin(const char*){}void addService(const char*,const char*,int){}void end(){}}MDNS;static void configTzTime(const char*,const char*,const char*){if(!TSET)TSET=millis()+800;}
typedef struct TK{pthread_t t,th;void*sp;pthread_mutex_t m;pthread_cond_t c;int n;}*TaskHandle_t;static __thread TK*self;static TK*mk(){TK*k=(TK*)calloc(1,sizeof(TK));pthread_mutex_init(&k->m,0);pthread_cond_init(&k->c,0);return k;}
#define pdMS_TO_TICKS(x)(x)
#define portMAX_DELAY 0xffffffff
#define pdTRUE 1
#define pdPASS 1
typedef int BaseType_t;
#define portYIELD_FROM_ISR()
#define IRAM_ATTR
static TaskHandle_t xTaskGetCurrentTaskHandle(){if(!self)self=mk();return self;}
static void xTaskNotifyGive(TK*k){pthread_mutex_lock(&k->m);k->n++;pthread_cond_signal(&k->c);pthread_mutex_unlock(&k->m);}
static void vTaskNotifyGiveFromISR(TK*k,int*){xTaskNotifyGive(k);}
static uint32_t ulTaskNotifyTake(int,uint32_t ms){TK*k=xTaskGetCurrentTaskHandle();pthread_mutex_lock(&k->m);if(!k->n&&ms){timespec t;clock_gettime(CLOCK_REALTIME,&t);if(ms>1000000)ms=1000000;t.tv_nsec+=(ms%1000)*1000000L;t.tv_sec+=ms/1000+t.tv_nsec/1000000000;t.tv_nsec%=1000000000;pthread_cond_timedwait(&k->c,&k->m,&t);}int r=k->n;k->n=0;pthread_mutex_unlock(&k->m);return r;}
struct A{void(*f)(void*);void*a;TK*k;};static void*tr(void*p){A a=*(A*)p;self=a.k;a.f(a.a);return 0;}
extern void*stk_(int);static int xTaskCreatePinnedToCore(void(*f)(void*),const char*,int st,void*a,int,TaskHandle_t*h,int){void*sp=stk_(st);if(!sp)return 0;TK*k=mk();if(h)*h=k;pthread_t t;k->sp=sp;pthread_create(&t,0,tr,new A{f,a,k});k->th=t;pthread_detach(t);return 1;}
static void vTaskDelete(TK*k){if(!k)pthread_exit(0);pthread_cancel(k->th);extern void unstk(TK*);unstk(k);}static void vTaskDelay(int n){delay(n);}
typedef pthread_mutex_t*SemaphoreHandle_t;static SemaphoreHandle_t xSemaphoreCreateMutex(){auto*m=new pthread_mutex_t;pthread_mutex_init(m,0);return m;}
static int xSemaphoreTake(SemaphoreHandle_t m,uint32_t ms){timespec t;clock_gettime(CLOCK_REALTIME,&t);if(ms>1000000)ms=1000000;t.tv_nsec+=(ms%1000)*1000000L;t.tv_sec+=ms/1000+t.tv_nsec/1000000000;t.tv_nsec%=1000000000;return !pthread_mutex_timedlock(m,&t);}static void xSemaphoreGive(SemaphoreHandle_t m){pthread_mutex_unlock(m);}
typedef pthread_mutex_t portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED PTHREAD_MUTEX_INITIALIZER
#define portENTER_CRITICAL(m) pthread_mutex_lock(m)
#define portEXIT_CRITICAL(m) pthread_mutex_unlock(m)
typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
typedef struct{uint32_t size;}esp_partition_t;static esp_partition_t PT={0x160000};static uint8_t FL[0x160000];enum{ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_ANY};
static const esp_partition_t*esp_partition_find_first(int,int,const char*){return &PT;}static int esp_partition_read(const esp_partition_t*,int o,void*b,int n){memcpy(b,FL+o,n);return 0;}
static int esp_partition_erase_range(const esp_partition_t*,int o,int n){if(o&4095||n&4095){printf("BAD ERASE\n");return 1;}memset(FL+o,255,n);return 0;}static int esp_partition_write(const esp_partition_t*,int o,const void*b,int n){for(int i=0;i<n;i++){if(FL[o+i]!=255&&((uint8_t*)b)[i]!=FL[o+i]){printf("WRITE OVER %x\n",o+i);fflush(stdout);return 1;}FL[o+i]=((uint8_t*)b)[i];}return 0;}
static const esp_partition_t*esp_ota_get_running_partition(){static esp_partition_t p={0x1C0000};return &p;}static int esp_ota_mark_app_valid_cancel_rollback(){return 0;}
static int esp_crt_bundle_attach(void*){return 0;}
typedef struct{const char*url;int(*crt_bundle_attach)(void*);int timeout_ms,buffer_size;}esp_http_client_config_t;struct HC{std::string d;size_t p=0;int st=200;};typedef HC*esp_http_client_handle_t;static int CUT=0;
static HC*esp_http_client_init(esp_http_client_config_t*c){HC*h=new HC;std::string u=c->url;u="gh/"+u.substr(u.find("/firmware/")+10);FILE*f=fopen(u.c_str(),"rb");if(!f)h->st=404;else{char b[4096];int n;while((n=fread(b,1,4096,f))>0)h->d.append(b,n);fclose(f);}return h;}
static int esp_http_client_open(HC*,int){return 0;}static int esp_http_client_fetch_headers(HC*h){return h->d.size();}static int esp_http_client_get_status_code(HC*h){return h->st;}static int esp_http_client_read(HC*h,char*b,int n){int k=1+rand()%n;if(k>(int)(h->d.size()-h->p))k=h->d.size()-h->p;memcpy(b,h->d.data()+h->p,k);h->p+=k;usleep(3000);return k;}static bool esp_http_client_is_complete_data_received(HC*h){return h->p==h->d.size();}static void esp_http_client_close(HC*){}static void esp_http_client_cleanup(HC*h){delete h;}
#define HTTPD_RESP_USE_STRLEN -1
#define HTTPD_SOCK_ERR_TIMEOUT -3
typedef enum{HTTP_GET,HTTP_POST}httpd_method_t;typedef struct{int fd;std::string q,out,type,status,hdr,body,disp;size_t bp;size_t content_len;}httpd_req_t;
typedef struct{const char*uri;httpd_method_t method;esp_err_t(*handler)(httpd_req_t*);void*user_ctx;}httpd_uri_t;typedef struct{int stack_size,max_open_sockets;bool lru_purge_enable;int max_uri_handlers;}httpd_config_t;
#define HTTPD_DEFAULT_CONFIG() {0,0,0,0}
typedef int httpd_handle_t;static std::vector<std::pair<std::string,httpd_uri_t>>RT;static void*srv(void*);static int httpd_start(int*h,httpd_config_t*){*h=1;return 0;}static void httpd_stop(int){RT.clear();}static void httpd_register_uri_handler(int,httpd_uri_t*x){RT.push_back({x->uri,*x});}
static int httpd_resp_set_type(httpd_req_t*r,const char*t){r->type=t;return 0;}static int httpd_resp_set_status(httpd_req_t*r,const char*t){r->status=t;return 0;}static int httpd_resp_set_hdr(httpd_req_t*r,const char*k,const char*v){r->hdr+=std::string(k)+": "+v+"\r\n";return 0;}
static int httpd_resp_send_chunk(httpd_req_t*r,const char*b,int n){if(b)r->out.append(b,n<0?strlen(b):n);return 0;}static int httpd_resp_send(httpd_req_t*r,const char*b,int){r->out=b;return 0;}static int httpd_resp_sendstr(httpd_req_t*r,const char*b){r->out=b;return 0;}
static int httpd_req_get_url_query_str(httpd_req_t*r,char*b,size_t n){if(r->q.empty()||r->q.size()>=n)return 1;strcpy(b,r->q.c_str());return 0;}
static int httpd_query_key_value(const char*q,const char*k,char*v,size_t n){std::string s=std::string("&")+q,t=std::string("&")+k+"=";size_t p=s.find(t);if(p==std::string::npos)return 1;p+=t.size();std::string w=s.substr(p,s.find('&',p)-p);if(w.size()>=n)return 1;strcpy(v,w.c_str());return 0;}
static int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*k,char*v,size_t n){size_t p=strcasestr(r->hdr.c_str(),k)?strcasestr(r->hdr.c_str(),k)-r->hdr.c_str():std::string::npos;if(p==std::string::npos)return 1;p=r->hdr.find(':',p)+2;snprintf(v,n,"%s",r->hdr.substr(p,1).c_str());r->hdr="";return 0;}
static int httpd_req_recv(httpd_req_t*r,char*b,int n){int k=r->body.size()-r->bp;if(k>n)k=n;if(k>1000)k=1+rand()%k;memcpy(b,r->body.data()+r->bp,k);r->bp+=k;return k;}
#include "emu2.inc"
void unstk(TK*k){hfree(k->sp);}static void*rxs;void*stk_(int n){if(n==3072&&rxs)hfree(rxs);void*p=heap_caps_malloc(n,1);if(n==3072)rxs=p;return p;}
uint32_t ESPC::getFreeHeap(){return heap_caps_get_free_size(1);}
void wifimem_(bool b){wifimem(b);}
#define time(x) simtime(x)
#include "body.inc"
#undef time
static char**gv;static int CR;void ESPr(){fflush(img);printf("RESTART\n");fflush(stdout);{if(TSET)setenv("TOK","1",1);{FILE*q=fopen("syn.sav","wb");fwrite(&SYN,4,1,q);fclose(q);}prefs.save();FILE*f=fopen("rt.sav","wb");fwrite(&KEEP,sizeof KEEP,1,f);fclose(f);setenv("RST",CR?"4":"3",1);for(int i=3;i<60;i++)close(i);execv("./esim",gv);}}static void crash(){CR=1;ESPr();}
static void*srv(void*){int s=socket(AF_INET,SOCK_STREAM,0),o=1;setsockopt(s,SOL_SOCKET,SO_REUSEADDR,&o,4);sockaddr_in a={};a.sin_family=AF_INET;a.sin_port=htons(8098);a.sin_addr.s_addr=htonl(0x7f000001);if(bind(s,(sockaddr*)&a,sizeof a))perror("bind");listen(s,20);
 for(;;){int c=accept(s,0,0);timeval tv={1,0};setsockopt(c,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof tv);std::string b;char t[8192];int n;size_t e;while((e=b.find("\r\n\r\n"))==std::string::npos&&(n=recv(c,t,sizeof t,0))>0)b.append(t,n);if(e==std::string::npos){close(c);continue;}
  httpd_req_t r{};r.hdr=b.substr(0,e+2);size_t L=0;const char*cl=strcasestr(r.hdr.c_str(),"content-length:");if(cl)L=atoi(cl+15);r.body=b.substr(e+4);while(r.body.size()<L&&(n=recv(c,t,sizeof t,0))>0)r.body.append(t,n);r.content_len=L;char m[8],u[600];sscanf(b.c_str(),"%7s %599s",m,u);std::string p=u;size_t q=p.find('?');if(q!=std::string::npos){r.q=p.substr(q+1);p=p.substr(0,q);}
  /* управление имитатором */
  if(p=="/sim"){char v[60];if(query(&r,"key",v,20))KEYS=atoi(v);if(query(&r,"crash",v,20))crash();if(query(&r,"boot",v,20))BOOTB=!atoi(v);if(query(&r,"pause",v,20))PAUSE=atoi(v);if(query(&r,"maxhz",v,20))MAXHZ=atoi(v);if(query(&r,"map",v,20))for(int i=0;i<3;i++)WIR[i]=v[i]-48;if(query(&r,"slip",v,20))SLIP=atoi(v);if(query(&r,"reg",v,20)){extern uint32_t rg_(uint32_t);printf("REG %s %x\n",v,rg_(strtoul(v,0,16)));fflush(stdout);}if(query(&r,"vdump",v,20)){printf("VDUMP %lld %lld %d ",(long long)pV->p,(long long)pV->span,pV->tb);for(int i=0;i<600;i++)printf("%02x",pV->c[i]);printf(" %d ",pV->clean?pV->flt:0);for(int i=0;i<300;i++)printf("%04x",pV->f[i]);printf("\n");fflush(stdout);}if(query(&r,"sw",v,20))SWV[2]=atoi(v);if(query(&r,"const",v,20))CONST=atoi(v);if(query(&r,"flip",v,20))FLIP=atol(v);if(query(&r,"nocard",v,20))DEAD=atoi(v);if(query(&r,"snap",v,50)){FILE*f=fopen(v,"wb");fwrite(FBUF,1,sizeof FBUF,f);fclose(f);}if(query(&r,"kill",v,20)){tg.killer=atoi(v);tg.runt=millis();}if(query(&r,"btn",v,20))tg.press(atoi(v));if(query(&r,"off",v,20))OFF=atoi(v);if(query(&r,"swap",v,20))SWAP=atoi(v);if(query(&r,"rdp",v,20))tg.rdp=atoi(v);if(query(&r,"drop",v,20)){tg.dropAt=atoi(v)?tg.progs+atoi(v):0;tg.dead=false;}if(query(&r,"noise",v,20))tg.noise=atoi(v);r.out=md5s(std::string((char*)tg.fl,65536))+" "+std::to_string(tg.halt)+" "+std::to_string(tg.resets)+""+std::to_string(jk)+" emu "+std::to_string(now/72e6)+" p"+std::to_string(tg.progs)+" e"+std::to_string(tg.erases);r.type="text/plain";r.hdr="";}
  else{int k=0;for(auto&x:RT)if(p==x.first&&(x.second.method==HTTP_POST)==(!strcmp(m,"POST"))){std::string keep=r.hdr;x.second.handler(&r);if(r.hdr.compare(0,4,"GET ")==0||r.hdr.compare(0,5,"POST ")==0)r.hdr=r.hdr.substr(keep.size());k=1;break;}if(!k)r.status="404 N";}
  std::string h="HTTP/1.1 "+(r.status.empty()?"200 OK":r.status)+"\r\nContent-Type: "+r.type+"\r\n"+r.hdr+"Connection: close\r\nContent-Length: "+std::to_string(r.out.size())+"\r\n\r\n"+r.out;send(c,h.data(),h.size(),MSG_NOSIGNAL);close(c);}}
int main(int n,char**v){gv=v;if(getenv("RST")){FILE*f=fopen("rt.sav","rb");fread(&KEEP,sizeof KEEP,1,f);fclose(f);f=fopen("syn.sav","rb");if(f){fread(&SYN,4,1,f);fclose(f);}}memset(FL,255,sizeof FL);memset(tg.fl,255,65536);FILE*f=fopen("chip.bin","rb");fread(tg.fl,1,65536,f);fclose(f);for(int i=0;i<0x100000;i+=4096)memcpy(FL+i,"KARTA",5);if(n>1){f=fopen(v[1],"rb");memset(tg.fl,255,0xE000);fread(tg.fl,1,0xE000,f);fclose(f);}card_init(n>2?atoi(v[2]):256);emu_start();{pthread_t t;pthread_create(&t,0,srv,0);}setup();for(;;){loop();}}
