/*
  Плата ESP32 для осциллографа DSO138: меню на экране DSO, тесты связи и записи, карта памяти,
  прошивка DSO по SWD, как ST-Link Utility, и обновление самой себя с GitHub.

  Arduino IDE: плата "ESP32 Dev Module" или "DOIT ESP32 DEVKIT V1", остальное по умолчанию.
  Рядом с этим файлом, в той же папке esp, должен лежать partitions.csv: разметка памяти с запасом на будущее.
  Собирается на GitHub, ESP берёт сборку оттуда сама.

  DSO138, разъём J6:  DIO - D21   CLK - D22   GND - GND   (+3.3V не подключать!)
  DSO138, точки:      TP11 - D5   TP12 - D18  TP13 - D19  (поток данных)
  Карта: 1-D26  2-D13  3,6-GND  4-3V3  5-D14  7-D27
  Сеть DSO-ESP, пароль 88888888, страница http://192.168.4.1
*/
#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <Update.h>
#include <MD5Builder.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <sys/time.h>
#include "esp_http_server.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_partition.h"
#include "esp_ota_ops.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_heap_caps.h"
#include "ff.h"
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/sdmmc_host.h"
#include "driver/spi_common.h"
#include "driver/spi_master.h"
#include "soc/dport_reg.h"
#include "soc/gpio_struct.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#define FW_VER "1.2"
#define GH "https://raw.githubusercontent.com/potska9992-hub/dso138/firmware/"
#define AP_NAME "DSO-ESP"
#define AP_PASS "88888888"
#define PIN_A 21          /* DIO */
#define PIN_B 22          /* CLK */
#define PIN_LED 23        /* светодиод по желанию: D2 занята картой */
#define PIN_SDCS 26
#define PIN_BOOT 0        /* держать 3 с: включить Wi-Fi, даже если экран DSO не работает */

/* ---------- типы (все до первой функции: так требует Arduino IDE) ---------- */
#define SLOT_MAX 0x20000u /* данные до 128 КБ */
#define SLOT_SZ  0x21000u /* плюс сектор заголовка */
#define SMAGIC   0x534C4F54u
enum { S_WORK, S_N };
typedef struct { uint32_t magic, len, addr, when; char name[48], md5[36]; } slot_t;
typedef struct {          /* что узнали о чипе */
  uint8_t  ok, rdp, halted, swapped, same;
  uint16_t dev, rev, kb, page;
  uint32_t id, uid[3], wrp, khz;
  char     ver[16];
} chip_t;
typedef bool (*sink_t)(uint32_t off, const uint8_t *b, uint32_t n);
typedef struct { char ver[16], md5[36], date[20], about[120]; uint32_t size; } gh_t;
#define NFW 8
enum { J_NONE, J_CONNECT, J_FLASH, J_FREE, J_VERIFY, J_ERASE, J_UNLOCK, J_RESET, J_HALT, J_RUN, J_CHECK, J_DSO, J_OTA, J_LIST };

static chip_t  chip;
static gh_t    ghEsp, fw[NFW];                 /* fw: прошивки DSO на GitHub, новые сверху */
static volatile int nfw;
static char    pickMd5[36];
static slot_t  slots[S_N];
static Preferences prefs;
static SemaphoreHandle_t swdLock;
static TaskHandle_t work;
/* то, что нужно только вместе с Wi-Fi: пока он выключен, эта память отдана буферу записи */
static struct wm_t { char txt[2600], out[1600]; uint8_t b1[1024], b2[2048]; uint32_t b3[256]; } *wmem;
static volatile uint8_t job, busy, result, pct;   /* result: 0 нет, 1 хорошо, 2 ошибка */
static char step_[120], msg_[420];
static char myMd5[36];
static uint32_t eraseFrom, eraseTo;
static __thread bool quiet;                   /* задача меню и тестов: ошибки связи не показывать на странице */

/* Arduino иначе сразу признаёт новую прошивку годной. Признаём сами, когда страница заработала:
   если новая сборка не запустится, загрузчик вернёт прежнюю */
extern "C" bool verifyRollbackLater() { return true; }

static void say(int p, const char *f, ...)
{
  char t[120]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
  memcpy(step_, t, sizeof t); pct = p;
}
static bool fail(const char *f, ...)
{
  if (quiet) return false;
  char t[420]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
  memcpy(msg_, t, sizeof t); result = 2; return false;
}
static bool good(const char *f, ...)
{
  char t[420]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
  memcpy(msg_, t, sizeof t); result = 1; return true;
}

/* ========================= SWD, ножками ========================= */
#ifndef SIM
#define P_SET(m) (GPIO.out_w1ts = (m))
#define P_CLR(m) (GPIO.out_w1tc = (m))
#define P_OUT(m) (GPIO.enable_w1ts = (m))
#define P_IN(m)  (GPIO.enable_w1tc = (m))
#define P_GET(m) (GPIO.in & (m))
#endif
static uint32_t mIO = 1u << PIN_A, mCK = 1u << PIN_B, half = 60;
static uint32_t csw;
enum { A_OK = 1, A_WAIT = 2, A_FAULT = 4 };

static inline void tick(void) { uint32_t t = ESP.getCycleCount(); while (ESP.getCycleCount() - t < half) ; }
static inline void clk(void) { P_CLR(mCK); tick(); P_SET(mCK); tick(); }
static inline void wbit(uint32_t b) { if (b) P_SET(mIO); else P_CLR(mIO); clk(); }
static inline uint32_t rbit(void) { P_CLR(mCK); tick(); uint32_t b = P_GET(mIO) ? 1 : 0; P_SET(mCK); tick(); return b; }
static void wbits(uint32_t v, int n) { while (n--) { wbit(v & 1); v >>= 1; } }

/* одна посылка. a: адрес регистра 0,4,8,C; ap: 1 AP, 0 DP; rd: чтение */
static int swd(int ap, int rd, int a, uint32_t *d)
{
  int par = (ap + rd + (a >> 2 & 1) + (a >> 3 & 1)) & 1, ack = 0;
  wbits(1 | ap << 1 | rd << 2 | (a >> 2 & 3) << 3 | par << 5 | 0 << 6 | 1 << 7, 8);
  P_IN(mIO);
  clk();
  for (int i = 0; i < 3; i++) ack |= rbit() << i;
  if (ack == A_OK) {
    if (rd) {
      uint32_t v = 0, p = 0;
      for (int i = 0; i < 32; i++) { uint32_t b = rbit(); v |= b << i; p ^= b; }
      p ^= rbit();
      clk();
      P_SET(mIO); P_OUT(mIO);
      if (p) return 8;                        /* ошибка чётности: помеха */
      *d = v;
    } else {
      clk();
      P_OUT(mIO);
      uint32_t v = *d, p = 0;
      for (int i = 0; i < 32; i++) { wbit(v & 1); p ^= v & 1; v >>= 1; }
      wbit(p);
    }
    wbits(0, 4);
    P_SET(mIO);
    return A_OK;
  }
  clk();
  P_SET(mIO); P_OUT(mIO);
  if (ack == 7 || !ack) wbits(0xFFFFFFFF, 32);  /* нет ответа: пропускаем возможные данные */
  return ack;
}
static bool xf(int ap, int rd, int a, uint32_t *d)
{
  for (int i = 0; i < 4000; i++) {
    int k = swd(ap, rd, a, d);
    if (k == A_OK) return true;
    if (k == A_WAIT) { if (i > 50) esp_rom_delay_us(20); continue; }
    if (k == A_FAULT) { uint32_t c = 0x1E; swd(0, 0, 0, &c); csw = 0; }
    return false;
  }
  uint32_t c = 0x1F; swd(0, 0, 0, &c);
  return false;
}
static bool dpw(int a, uint32_t v) { return xf(0, 0, a, &v); }
static bool dpr(int a, uint32_t *v) { return xf(0, 1, a, v); }
static bool apw(int a, uint32_t v) { return xf(1, 0, a, &v); }
static bool sz(uint32_t c) { if (csw == c) return true; if (!apw(0, c)) return false; csw = c; return true; }
#define CSW32 0x23000052u
#define CSW16 0x23000051u
/* память чипа словами; адрес внутри куска наращивает сам чип, но только в пределах 1 КБ */
static bool rd(uint32_t ad, uint32_t *b, int n)
{
  if (!sz(CSW32)) return false;
  while (n) {
    int k = (1024 - (ad & 1023)) / 4; if (k > n) k = n;
    uint32_t x;
    if (!apw(4, ad) || !xf(1, 1, 12, &x)) return false;
    for (int i = 0; i < k - 1; i++) if (!xf(1, 1, 12, b + i)) return false;
    if (!dpr(12, b + k - 1)) return false;
    b += k; ad += k * 4; n -= k;
  }
  return true;
}
static bool r32(uint32_t ad, uint32_t *v) { return rd(ad, v, 1); }
static bool w32(uint32_t ad, uint32_t v) { uint32_t x; return sz(CSW32) && apw(4, ad) && apw(12, v) && dpr(12, &x); }

static void pins_on(void)
{
  P_SET(mIO | mCK); P_OUT(mIO | mCK);
}
static volatile bool swdOn;                   /* линия подключена для меню; любое отпускание ножек это сбрасывает */
static void pins_off(void) { P_IN(mIO | mCK); swdOn = false; }
static bool wake(uint32_t *id)
{
  pins_on();
  csw = 0;
  wbits(0xFFFFFFFF, 32); wbits(0xFFFFFFFF, 28);
  wbits(0xE79E, 16);
  wbits(0xFFFFFFFF, 32); wbits(0xFFFFFFFF, 28);
  wbits(0, 8);
  return swd(0, 1, 0, id) == A_OK && *id && *id != 0xFFFFFFFF;
}
/* подключиться, не мешая чипу работать. Сам пробует помедленнее и с перепутанными проводами */
static bool attach(void)
{
  static const uint16_t sp[] = { 60, 240, 1200 };
  uint32_t id = 0, v = 0;
  bool ok = wake(&id);
  for (int i = 0; !ok && i < 6; i++) {
    half = sp[i / 2];
    if (i) { uint32_t t = mIO; pins_off(); mIO = mCK; mCK = t; }
    ok = wake(&id);
  }
  if (!ok) {
    pins_off();
    half = 60; mIO = 1u << PIN_A; mCK = 1u << PIN_B;
    if (!quiet) memset(&chip, 0, sizeof chip);
    return fail("DSO не отвечает. Проверь: DSO включён, земля соединена, DIO на D21, CLK на D22, ST-Link отключён");
  }
  if (!quiet) chip.id = id; 
  chip.swapped = mIO != 1u << PIN_A; chip.khz = half == 60 ? 2000 : half == 240 ? 500 : 100;
  if (!dpw(0, 0x1E) || !dpw(8, 0) || !dpw(4, 0x50000000)) return fail("Связь с DSO срывается, укороти провода");
  for (int i = 0; i < 100; i++) {
    if (dpr(4, &v) && (v & 0xA0000000) == 0xA0000000) return true;
    esp_rom_delay_us(100);
  }
  return fail("Чип отвечает, но не включает отладку");
}
#define DHCSR 0xE000EDF0u
#define DEMCR 0xE000EDFCu
#define AIRCR 0xE000ED0Cu
#define F_KEYR 0x40022004u
#define F_OPTK 0x40022008u
#define F_SR   0x4002200Cu
#define F_CR   0x40022010u
#define F_AR   0x40022014u
#define F_OBR  0x4002201Cu
#define F_WRP  0x40022020u
#define FBASE  0x08000000u

static bool info(void)
{
  uint32_t v, u[3];
  if (!r32(0xE0042000, &v)) return fail("Чип подключился, но память не читается");
  chip.dev = v & 0xFFF; chip.rev = v >> 16;
  if (!r32(0x1FFFF7E0, &v)) return fail("Не читается размер памяти чипа");
  chip.kb = v & 0xFFFF;
  if (chip.kb == 0 || chip.kb > 1024) chip.kb = 64;
  if (!rd(0x1FFFF7E8, u, 3) || !r32(F_OBR, &v)) return fail("Не читаются данные чипа");
  memcpy(chip.uid, u, 12);
  chip.rdp = v >> 1 & 1;
  r32(F_WRP, &chip.wrp);
  if (r32(DHCSR, &v)) chip.halted = v >> 17 & 1;
  chip.page = chip.dev == 0x414 || chip.dev == 0x418 || chip.dev == 0x428 || chip.dev == 0x430 ? 2048 : 1024;
  chip.ok = 1;
  return true;
}
static bool f103(void)
{
  if (chip.dev == 0x410 || chip.dev == 0x412 || chip.dev == 0x414 || chip.dev == 0x418 || chip.dev == 0x420 || chip.dev == 0x428) return true;
  return fail("Этот чип (код 0x%03X) пока не поддержан: пишу только STM32F1", chip.dev);
}
/* сброс с остановкой до первой команды программы */
static bool reset_halt(void)
{
  uint32_t v = 0;
  if (!w32(DHCSR, 0xA05F0003) || !w32(DEMCR, 1)) return fail("Не удалось остановить процессор DSO");
  w32(AIRCR, 0x05FA0004);
  delay(20);
  uint32_t c = 0x1E; swd(0, 0, 0, &c); csw = 0;
  for (int i = 0; i < 100; i++) {
    if (r32(DHCSR, &v) && v >> 17 & 1) { w32(DEMCR, 0); chip.halted = 1; return true; }
    delay(2);
  }
  return fail("Процессор DSO не остановился после сброса");
}
static bool reset_run(void)
{
  w32(DEMCR, 0);
  w32(DHCSR, 0xA05F0001);
  w32(AIRCR, 0x05FA0004);
  delay(5);
  uint32_t c = 0x1E; swd(0, 0, 0, &c); csw = 0;
  chip.halted = 0;
  return w32(DHCSR, 0xA05F0000);
}

/* ---------- флеш STM32F1 ---------- */
static bool fwait(int ms)
{
  uint32_t v = 1, t = millis();
  do { if (!r32(F_SR, &v)) return fail("Связь с DSO оборвалась во время записи"); if (!(v & 1)) break; delay(1); } while ((int)(millis() - t) < ms);
  if (v & 1) return fail("Флеш DSO не освободился за отведённое время");
  if (v & 0x10) { w32(F_SR, 0x34); return fail("Страница защищена от записи"); }
  if (v & 4) { w32(F_SR, 0x34); return fail("Флеш DSO не принял запись"); }
  w32(F_SR, 0x34);
  return true;
}
static bool funlock(void)
{
  uint32_t v;
  if (!r32(F_CR, &v)) return fail("Не читается управление флешем");
  if (v & 0x80) { w32(F_KEYR, 0x45670123); w32(F_KEYR, 0xCDEF89AB); }
  if (!r32(F_CR, &v) || v & 0x80) return fail("Флеш DSO не открылся для записи");
  return w32(F_SR, 0x34);
}
static bool ferase(uint32_t ad)
{
  return w32(F_CR, 2) && w32(F_AR, ad) && w32(F_CR, 0x42) && fwait(200) && w32(F_CR, 0);
}
static bool fprog(uint32_t ad, const uint8_t *b, int n)
{
  if (!w32(F_CR, 1)) return fail("Связь с DSO оборвалась во время записи");
  bool cont = false;
  for (int i = 0; i < n; i += 2) {
    uint32_t h = b[i] | b[i + 1] << 8, a = ad + i;
    if (h == 0xFFFF) { cont = false; continue; }
    if (!sz(CSW16) || ((!cont || !(a & 1023)) && !apw(4, a)) || !apw(12, a & 2 ? h << 16 : h))
      return fail("Связь с DSO оборвалась на адресе 0x%08X", (unsigned)a);
    cont = true;
    esp_rom_delay_us(60);                     /* запись полуслова до 70 мкс */
  }
  return fwait(50) && w32(F_CR, 0);
}

/* ========================= хранилище файлов во флеше ESP ========================= */
static const esp_partition_t *sp;
static uint32_t soff(int s) { return sp->size - (S_N - s) * SLOT_SZ; }
static void slots_init(void)
{
  sp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
  if (sp && sp->size < S_N * SLOT_SZ) sp = NULL;
  for (int s = 0; sp && s < S_N; s++) {
    esp_partition_read(sp, soff(s) + SLOT_MAX, &slots[s], sizeof(slot_t));
    if (slots[s].magic != SMAGIC || slots[s].len > SLOT_MAX) memset(&slots[s], 0, sizeof(slot_t));
    slots[s].name[47] = 0; slots[s].md5[32] = 0;
  }
}
static bool sbegin(int s)
{
  if (!sp) return fail("Нет места под файлы: прошей ESP из папки, где лежит partitions.csv");
  memset(&slots[s], 0, sizeof(slot_t));
  return !esp_partition_erase_range(sp, soff(s) + SLOT_MAX, 4096) || fail("Не стирается память ESP");
}
/* писать подряд; сектор стирается, когда до него дошли */
static bool sput(int s, uint32_t o, const void *b, uint32_t n)
{
  if (o + n > SLOT_MAX) return fail("Файл больше 128 КБ");
  for (uint32_t a = (o + 4095) & ~4095u; a < o + n; a += 4096)
    if (esp_partition_erase_range(sp, soff(s) + a, 4096)) return fail("Не стирается память ESP");
  return !esp_partition_write(sp, soff(s) + o, b, n) || fail("Не пишется память ESP");
}
static bool sget(int s, uint32_t o, void *b, uint32_t n) { return !esp_partition_read(sp, soff(s) + o, b, n); }
static bool send_(int s, uint32_t len, uint32_t addr, const char *name)
{
  slot_t h; memset(&h, 0, sizeof h);
  uint8_t (&b)[1024] = wmem->b1;
  MD5Builder m; m.begin();
  for (uint32_t o = 0; o < len; o += 1024) { uint32_t n = len - o < 1024 ? len - o : 1024; if (!sget(s, o, b, n)) return fail("Не читается память ESP"); m.add(b, n); }
  m.calculate();
  h.len = len; h.addr = addr; h.magic = SMAGIC;
  time_t t = time(NULL); h.when = t > 1700000000 ? t : 0;
  snprintf(h.name, sizeof h.name, "%s", name);
  snprintf(h.md5, sizeof h.md5, "%s", m.toString().c_str());
  if (esp_partition_write(sp, soff(s) + SLOT_MAX, &h, sizeof h)) return fail("Не пишется память ESP");
  slots[s] = h;
  return true;
}

/* ========================= задания ========================= */
static uint32_t *wb;                          /* страница чипа */
static uint8_t  *fb;                          /* страница файла */

/* Прошивка может отключить себе SWD (DLO-138). Тогда ловим чип по кнопке RESET: пока она нажата,
   программа не работает и SWD жив. Просим ядро остановиться на первой команде и ждём отпускания */
static bool catch_(void)
{
  uint32_t id, v, t0 = millis();
  bool armed = false;
  say(3, "DSO не отвечает. Зажми на DSO кнопку RESET на секунду и отпусти");
  while (millis() - t0 < 30000) {
    for (int k = 0; k < 60; k++) {
      half = 60; mIO = 1u << (k & 1 ? PIN_B : PIN_A); mCK = 1u << (k & 1 ? PIN_A : PIN_B);
      if (wake(&id) && dpw(0, 0x1E) && dpw(8, 0) && dpw(4, 0x50000000)) {
        bool up = false;
        for (int i = 0; i < 50 && !up; i++) up = dpr(4, &v) && (v & 0xA0000000) == 0xA0000000;
        if (up && w32(DEMCR, 1) && w32(DHCSR, 0xA05F0003)) {
          if (!armed) say(4, "Вижу DSO, отпусти RESET");
          armed = true;
          if (r32(DHCSR, &v) && v >> 17 & 1 && !(r32(DHCSR, &v) && v >> 25 & 1)) {
            /* программа могла успеть испортить настройку ножек: сбрасываем чип ещё раз, уже сами */
            chip.id = id; chip.swapped = k & 1; chip.khz = 2000;
            return reset_halt();
          }
        }
      }
      pins_off();
    }
    delay(1);
  }
  half = 60; mIO = 1u << PIN_A; mCK = 1u << PIN_B;
  return fail("DSO не отвечает. Проверь: DSO включён, земля соединена, DIO на D21, CLK на D22, ST-Link отключён. Если всё верно, нажми ещё раз и по просьбе страницы зажми RESET на DSO");
}
static bool begin_chip(void)
{
  say(2, "Подключаюсь к DSO");
  if (attach()) return info();
  result = 0; msg_[0] = 0;
  return catch_() && info();
}
/* md5 начала флеша: узнать, какая прошивка стоит */
static bool chip_md5(uint32_t len, char *out)
{
  MD5Builder m; m.begin();
  for (uint32_t o = 0; o < len; o += 1024) {
    if (!rd(FBASE + o, wb, 256)) return false;
    m.add((uint8_t *)wb, len - o < 1024 ? len - o : 1024);
  }
  m.calculate(); snprintf(out, 36, "%s", m.toString().c_str());
  return true;
}
static void which(void)
{
  char t[36] = ""; uint32_t was = 0;
  chip.same = 0; chip.ver[0] = 0;
  if (!chip.ok || chip.rdp) return;
  for (int i = 0; i < nfw; i++) {
    if (fw[i].size > chip.kb * 1024u) continue;
    if (fw[i].size != was) { if (!chip_md5(fw[i].size, t)) return; was = fw[i].size; }
    if (!strcmp(t, fw[i].md5)) { chip.same = 1; strcpy(chip.ver, fw[i].ver); return; }
    chip.same = 2;
  }
}
/* 0 совпадает, иначе число отличий и адрес первого */
static bool compare(int s, uint32_t *cnt, uint32_t *first, int p0, int p1)
{
  const slot_t *h = &slots[s];
  *cnt = 0; *first = 0;
  for (uint32_t o = 0; o < h->len; o += 1024) {
    uint32_t n = h->len - o < 1024 ? h->len - o : 1024;
    say(p0 + (p1 - p0) * o / h->len, "Сверяю с файлом");
    if (!rd(h->addr + o, wb, 256)) return fail("Не читается память DSO на 0x%08X", (unsigned)(h->addr + o));
    if (!sget(s, o, fb, n)) return fail("Не читается память ESP");
    for (uint32_t i = 0; i < n; i++) if (((uint8_t *)wb)[i] != fb[i]) { if (!*cnt) *first = h->addr + o + i; ++*cnt; }
  }
  return true;
}
static bool check_file(int s)
{
  const slot_t *h = &slots[s];
  if (!h->len) return fail("Файл не загружен");
  if (h->addr < FBASE || h->addr & 3 || h->addr + h->len > FBASE + chip.kb * 1024u)
    return fail("Файл не помещается: адрес 0x%08X, размер %u, а у чипа %u КБ", (unsigned)h->addr, (unsigned)h->len, chip.kb);
  return true;
}
static bool do_flash(int s)
{
  uint32_t cnt, first;
  if (!begin_chip() || !f103() || !check_file(s)) return false;
  if (chip.rdp) return fail("На чипе включена защита от чтения. Сначала её надо снять, при этом всё сотрётся");
  if (!reset_halt()) return false;
  if (!compare(s, &cnt, &first, 2, 5)) return false;
  if (!cnt) { reset_run(); which(); return good("Эта прошивка уже стоит, ничего не менял"); }
  prefs.putBool("dirty", true);
  if (!funlock()) return false;
  const slot_t *h = &slots[s];
  uint32_t a0 = h->addr & ~(chip.page - 1u), a1 = h->addr + h->len, done = 0;
  for (uint32_t a = a0; a < a1; a += chip.page) {
    say(25 + 55 * (a - a0) / (a1 - a0), "Пишу прошивку, адрес 0x%08X", (unsigned)a);
    if (!rd(a, wb, chip.page / 4)) return fail("Связь оборвалась на 0x%08X. Просто запусти прошивку ещё раз", (unsigned)a);
    memcpy(fb, wb, chip.page);                /* вокруг файла оставляем как было */
    uint32_t f = a > h->addr ? a : h->addr, t = a + chip.page < a1 ? a + chip.page : a1;
    if (!sget(s, f - h->addr, fb + (f - a), t - f)) return fail("Не читается память ESP");
    if (!memcmp(fb, wb, chip.page)) continue;
    if (!ferase(a) || !fprog(a, fb, chip.page)) return false;
    if (!rd(a, wb, chip.page / 4) || memcmp(fb, wb, chip.page)) return fail("Страница 0x%08X записалась с ошибкой. Запусти прошивку ещё раз", (unsigned)a);
    done++;
  }
  w32(F_CR, 0x80);
  if (!compare(s, &cnt, &first, 80, 98)) return false;
  if (cnt) return fail("После записи не совпало %u байт, первый на 0x%08X. Запусти прошивку ещё раз", (unsigned)cnt, (unsigned)first);
  prefs.putBool("dirty", false);
  say(99, "Перезапускаю DSO");
  which();
  reset_run();
  return good("Готово: записано и сверено %u байт, страниц переписано %u. DSO перезапущен", (unsigned)h->len, (unsigned)done);
}
static bool do_verify(void)
{
  uint32_t cnt, first;
  if (!begin_chip() || !check_file(S_WORK)) return false;
  if (chip.rdp) return fail("На чипе включена защита от чтения, сверить нельзя");
  if (!compare(S_WORK, &cnt, &first, 5, 98)) return false;
  return cnt ? good("Отличается: %u байт из %u, первый на 0x%08X", (unsigned)cnt, (unsigned)slots[S_WORK].len, (unsigned)first)
             : good("Совпадает полностью, %u байт", (unsigned)slots[S_WORK].len);
}
static bool do_erase(void)
{
  if (!begin_chip() || !f103()) return false;
  if (chip.rdp) return fail("На чипе включена защита от чтения. Сначала её надо снять");
  if (!reset_halt()) return false;
  prefs.putBool("dirty", true);
  if (!funlock()) return false;
  if (!eraseTo) {
    say(50, "Стираю весь чип");
    if (!w32(F_CR, 4) || !w32(F_CR, 0x44) || !fwait(3000)) return false;
  } else {
    uint32_t a = eraseFrom & ~(chip.page - 1u);
    if (a < FBASE || eraseTo > FBASE + chip.kb * 1024u || a >= eraseTo) return fail("Неправильные адреса");
    for (; a < eraseTo; a += chip.page) { say(100 * (a - (eraseFrom & ~(chip.page - 1u))) / (eraseTo - eraseFrom), "Стираю 0x%08X", (unsigned)a); if (!ferase(a)) return false; }
  }
  w32(F_CR, 0x80);
  prefs.putBool("dirty", false);
  chip.same = 0;
  return good(!eraseTo ? "Чип стёрт полностью. Теперь поставь прошивку" : eraseFrom == FBASE && eraseTo == FBASE + 0xE000 ? "Прошивка стёрта, калибровка и настройки остались. Теперь поставь прошивку" : "Страницы стёрты");
}
static bool do_unlock(void)
{
  if (!begin_chip() || !f103()) return false;
  if (!chip.rdp) return good("Защиты от чтения нет, снимать нечего");
  if (!reset_halt() || !funlock()) return false;
  say(30, "Снимаю защиту, чип стирается");
  w32(F_OPTK, 0x45670123); w32(F_OPTK, 0xCDEF89AB);
  if (!w32(F_CR, 0x220) || !w32(F_CR, 0x260) || !fwait(3000)) return false;
  if (!w32(F_CR, 0x210) || !sz(CSW16) || !apw(4, 0x1FFFF800) || !apw(12, 0x00A5)) return fail("Не записались настройки защиты");
  delay(50);
  if (!fwait(5000)) return false;
  w32(F_CR, 0x80);
  reset_run();
  return good("Защита снята, чип пустой. Выключи и включи DSO, потом прошей его");
}

/* ---------- GitHub ---------- */
static bool fetch(const char *path, sink_t f, uint32_t *got)
{
  if (WiFi.status() != WL_CONNECTED) return fail("ESP не в домашней сети. Подключи её на вкладке «Связь»");
  char url[200]; snprintf(url, sizeof url, GH "%s", path);
  esp_http_client_config_t c;
  memset(&c, 0, sizeof c);
  c.url = url; c.crt_bundle_attach = esp_crt_bundle_attach; c.timeout_ms = 15000; c.buffer_size = 2048;
  esp_http_client_handle_t h = NULL;
  bool ok = false; *got = 0;
  esp_err_t e = ESP_FAIL;
  for (int k = 0; k < 3 && e; k++) {           /* сразу после входа в сеть первая попытка бывает неудачной */
    if (h) { esp_http_client_cleanup(h); delay(1500); }
    h = esp_http_client_init(&c);
    if (!h) return fail("Не хватило памяти для связи с GitHub");
    e = esp_http_client_open(h, 0);
  }
  if (e) fail("Нет связи с GitHub: %s. Свободно памяти %u КБ, кусок %u КБ", esp_err_to_name(e), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_8BIT) / 1024), (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024));
  else {
    esp_http_client_fetch_headers(h);
    int st = esp_http_client_get_status_code(h);
    if (st != 200) fail(st == 404 ? "На GitHub этого файла пока нет" : "GitHub ответил ошибкой %d", st);
    else {
      uint8_t *b = (uint8_t *)malloc(2048);
      int n = 0;
      ok = b || fail("Не хватило памяти для загрузки");
      while (ok && (n = esp_http_client_read(h, (char *)b, 2048)) > 0) { ok = f(*got, b, n); *got += n; }
      free(b);
      if (ok && (n < 0 || !esp_http_client_is_complete_data_received(h))) ok = fail("Загрузка оборвалась, попробуй ещё раз");
    }
  }
  esp_http_client_close(h); esp_http_client_cleanup(h);
  return ok;
}
#define gtxt (wmem->txt)
static bool to_txt(uint32_t o, const uint8_t *b, uint32_t n)
{
  if (o + n >= sizeof gtxt) return fail("Непонятный ответ GitHub");
  memcpy(gtxt + o, b, n); gtxt[o + n] = 0; return true;
}
static bool ghver(const char *path, gh_t *g)
{
  uint32_t got; gh_t t; memset(&t, 0, sizeof t);
  unsigned z = 0;                              /* версия md5 размер дата время */
  char d[12] = "", c[8] = "";
  gtxt[0] = 0;
  if (!fetch(path, to_txt, &got)) return false;
  if (sscanf(gtxt, "%15s %35s %u %11s %7s", t.ver, t.md5, &z, d, c) < 3 || strlen(t.md5) != 32 || !z) return fail("Непонятный ответ GitHub");
  t.size = z; snprintf(t.date, sizeof t.date, "%s %s", d, c);
  *g = t;
  return true;
}
/* список прошивок DSO: в строке версия md5 размер дата описание */
static bool ghlist(void)
{
  uint32_t got; int k = 0;
  gtxt[0] = 0;
  if (!fetch("dso/list2.txt", to_txt, &got)) return false;
  static gh_t t[NFW];
  memset(t, 0, sizeof t);
  char *sv = NULL;
  for (char *l = strtok_r(gtxt, "\n", &sv); l && k < NFW; l = strtok_r(NULL, "\n", &sv)) {
    unsigned z = 0; int o = 0;
    if (sscanf(l, "%15s %35s %u %19s %n", t[k].ver, t[k].md5, &z, t[k].date, &o) < 4 || strlen(t[k].md5) != 32 || !z || z > SLOT_MAX) { memset(&t[k], 0, sizeof t[k]); continue; }
    t[k].size = z;
    if (o) { snprintf(t[k].about, sizeof t[k].about, "%s", l + o); int c = strlen(t[k].about); if (c == sizeof t[k].about - 1) { while (c && (t[k].about[c - 1] & 0xC0) == 0x80) c--; if (c) t[k].about[c - 1] = 0; } }
    k++;
  }
  if (!k) return fail("Непонятный ответ GitHub");
  nfw = 0; memcpy(fw, t, sizeof fw); nfw = k;
  return true;
}
static uint32_t want; static int pa, pb; static MD5Builder *dm;
static bool to_slot(uint32_t o, const uint8_t *b, uint32_t n)
{
  /* сектора 4 КБ, куски приходят любой длины: sput это умеет */
  if (o + n > want) return fail("Файл на GitHub больше, чем должен быть");
  dm->add(b, n); say(pa + (pb - pa) * (o + n) / want, "Скачиваю прошивку DSO с GitHub");
  return sput(S_WORK, o, b, n);
}
static bool do_check(void)
{
  say(20, "Смотрю, что лежит на GitHub");
  if (!ghver("esp/version.txt", &ghEsp)) return false;
  say(60, "Смотрю, что лежит на GitHub");
  if (!ghlist()) return false;
  return good(strcmp(ghEsp.md5, myMd5) ? "Для ESP есть новая сборка" : "На ESP стоит последняя сборка");
}
static bool do_dso(void)                       /* поставить выбранную в списке прошивку */
{
  char p[60]; uint32_t got; gh_t g; int i = 0;
  say(1, "Проверяю GitHub");
  if (!ghlist()) return false;
  while (i < nfw && strcmp(fw[i].md5, pickMd5)) i++;
  if (i == nfw) return fail("Этой сборки на GitHub уже нет, список обновлён. Выбери прошивку ещё раз");
  g = fw[i];
  if (strcmp(slots[S_WORK].md5, g.md5) || slots[S_WORK].addr != FBASE) {
    if (!sbegin(S_WORK)) return false;
    MD5Builder m; m.begin(); dm = &m; want = g.size; pa = 1; pb = 2;
    snprintf(p, sizeof p, "dso/%s.bin", g.md5);
    if (!fetch(p, to_slot, &got)) return false;
    m.calculate();
    if (got != g.size || strcmp(m.toString().c_str(), g.md5)) return fail("Файл скачался с ошибкой, попробуй ещё раз. DSO не тронут");
    char nm[48]; snprintf(nm, sizeof nm, "DSO %s с GitHub", g.ver);
    if (!send_(S_WORK, got, FBASE, nm)) return false;
  }
  say(2, "Записываю в DSO. Экран погаснет или замрёт на несколько секунд, это нормально");
  delay(500);                                  /* меню успеет это нарисовать */
  xSemaphoreTake(swdLock, portMAX_DELAY);
  bool ok = do_flash(S_WORK);
  pins_off(); xSemaphoreGive(swdLock);
  return ok;
}
static bool to_ota(uint32_t o, const uint8_t *b, uint32_t n)
{
  if (o + n > want) return fail("Файл на GitHub больше, чем должен быть");
  say(5 + 90 * (o + n) / want, "Скачиваю и записываю новую прошивку ESP");
  return Update.write((uint8_t *)b, n) == n || fail("Не записалась прошивка ESP: %s", Update.errorString());
}
static bool do_ota(void)
{
  char p[60]; uint32_t got;
  say(1, "Проверяю GitHub");
  if (!ghver("esp/version.txt", &ghEsp)) return false;
  if (!strcmp(ghEsp.md5, myMd5)) return good("На ESP уже стоит последняя сборка");
  if (!Update.begin(ghEsp.size)) return fail("Прошивка не помещается: %s", Update.errorString());
  Update.setMD5(ghEsp.md5);
  want = ghEsp.size;
  snprintf(p, sizeof p, "esp/%s.bin", ghEsp.md5);
  if (!fetch(p, to_ota, &got)) { Update.abort(); return false; }
  if (got != want) { Update.abort(); return fail("Файл скачался не полностью, осталась старая прошивка"); }
  if (!Update.end(true)) return fail("Файл повреждён, осталась старая прошивка");
  say(100, "Перезапускаюсь");
  good("ESP обновлена, перезапускается");
  delay(1500);
  ESP.restart();
  return true;
}

static volatile bool wifiWant = false, wifiOn = false, syncing = false;   /* включает и выключает loop(); syncing: идёт получение времени */
#include "most.h"
#include "most_bin.h"
#include "link.h"
#include "card.h"
#include "test.h"
static void worker(void *)
{
  for (;;) {
    while (!job) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    int j = job; job = J_NONE;
    result = 0; msg_[0] = 0; say(0, "Начинаю");
    bool chipjob = j != J_CHECK && j != J_OTA && j != J_LIST && j != J_DSO;
    if (chipjob) xSemaphoreTake(swdLock, portMAX_DELAY);
    switch (j) {
      case J_CONNECT: if (begin_chip()) { which(); if (chip.halted) good("DSO поймана и остановлена. Теперь поставь прошивку или нажми «Сброс»"); else good("DSO на связи"); } break;
      case J_FLASH:   do_flash(S_WORK); break;
      case J_VERIFY:  do_verify(); break;
      case J_ERASE:   do_erase(); break;
      case J_UNLOCK:  do_unlock(); break;
      case J_RESET:   if (begin_chip()) { reset_run(); good("DSO перезапущен"); } break;
      case J_HALT:    if (begin_chip()) { chip.halted = w32(DHCSR, 0xA05F0003); good("Процессор DSO остановлен"); } break;
      case J_RUN:     if (begin_chip()) { w32(DHCSR, 0xA05F0001); w32(DHCSR, 0xA05F0000); chip.halted = 0; good("Процессор DSO работает"); } break;
      case J_CHECK:   do_check(); break;
      case J_DSO:     do_dso(); break;
      case J_OTA:     do_ota(); break;
      case J_LIST:    say(30, "Смотрю список прошивок на GitHub"); if (ghlist()) good("Список прошивок получен"); break;
    }
    if (chipjob) { pins_off(); xSemaphoreGive(swdLock); }
    step_[0] = 0; busy = 0;
  }
}
static bool start(int j)
{
  if (busy || T.run || !work || !wb || !fb) return false;
  busy = 1; result = 0; pct = 0; job = j;
  xTaskNotifyGive(work);
  return true;
}

/* ========================= Wi-Fi ========================= */
#define NNET 3
static char ns_[NNET][33], np_[NNET][65];
static char addS[33], addP[65];
static volatile uint8_t addSt;                /* 0 нет, 1 пробую, 2 подключилась, 3 не вышло */
static volatile bool addReq, scanReq, rejoin;
static int nnet, wi = -1;
static uint32_t wt, wnext;

static void nets_load(void)
{
  nnet = 0;
  for (int i = 0; i < NNET; i++) {
    char k[4] = { 's', (char)('0' + i), 0, 0 }, q[4] = { 'p', (char)('0' + i), 0, 0 };
    if (prefs.getString(k, ns_[nnet], 33) && ns_[nnet][0]) { np_[nnet][0] = 0; prefs.getString(q, np_[nnet], 65); nnet++; }
  }
}
static void nets_save(void)
{
  for (int i = 0; i < NNET; i++) {
    char k[4] = { 's', (char)('0' + i), 0, 0 }, q[4] = { 'p', (char)('0' + i), 0, 0 };
    if (i < nnet) { prefs.putString(k, ns_[i]); prefs.putString(q, np_[i]); } else { prefs.remove(k); prefs.remove(q); }
  }
}
static void wifi_loop(void)
{
  static bool was = false;
  bool on = WiFi.status() == WL_CONNECTED;
  if (on && !was) { configTzTime("EET-2EEST,M3.5.0/3,M10.5.0/4", "pool.ntp.org", "time.google.com"); MDNS.begin("dso"); MDNS.addService("http", "tcp", 80); }
  if (was && !on) { MDNS.end(); wnext = millis() + 5000; }
  was = on;
  if (scanReq && addSt != 1) { scanReq = false; if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) { WiFi.scanDelete(); WiFi.scanNetworks(true); } }
  if (addReq) {                               /* новая сеть со страницы: сначала проверить, потом запомнить */
    addReq = false; addSt = 1; wi = -1;
    WiFi.disconnect(false); delay(100);
    WiFi.begin(addS, addP); wt = millis();
    return;
  }
  if (addSt == 1) {
    if (on && WiFi.SSID() == addS) {
      int i = 0;
      while (i < nnet && strcmp(ns_[i], addS)) i++;
      if (i == NNET) { for (i = 0; i < NNET - 1; i++) { strcpy(ns_[i], ns_[i + 1]); strcpy(np_[i], np_[i + 1]); } }
      strcpy(ns_[i], addS); strcpy(np_[i], addP);
      if (i >= nnet) nnet = i + 1;
      nets_save(); addSt = 2;
    } else if (millis() - wt > 15000) { WiFi.disconnect(false); addSt = 3; wnext = millis() + 3000; }
    return;
  }
  if (rejoin) { rejoin = false; WiFi.disconnect(false); wi = -1; wnext = millis() + 1000; return; }
  if (on || !nnet || busy || WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
  if (wi >= 0 && millis() - wt < 10000) return;
  if ((int32_t)(millis() - wnext) < 0) return;
  wi++;
  if (wi >= nnet) {                           /* все сети перебрали: пауза, чтобы не мешать телефону на своей точке */
    wi = -1; WiFi.disconnect(false); wnext = millis() + (WiFi.softAPgetStationNum() ? 120000 : 30000); return;
  }
  WiFi.begin(ns_[wi], np_[wi]); wt = millis();
}

/* ========================= страница ========================= */
static const char index_html[] =
  "<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>DSO138</title><style>\n"
  "*{box-sizing:border-box}body{margin:0;background:#10151b;color:#e8edf2;font:16px/1.4 system-ui,sans-serif;padding:12px;max-width:640px;margin:auto}\n"
  "h1{font-size:21px;margin:4px 0 10px}h2{font-size:17px;margin:0 0 8px}.b{background:#1a222b;border-radius:12px;padding:14px;margin-bottom:12px}.g{color:#4cd07d}.r{color:#ff6b6b}.y{color:#ffc24d}.m{color:#93a1ae;font-size:14px}\n"
  "button{font:inherit;font-weight:600;border:0;border-radius:10px;padding:12px;width:100%;background:#2f7df6;color:#fff;margin-top:8px;cursor:pointer}button:hover{filter:brightness(1.12)}button.q{background:#2b3641}button.x{background:#8e2f2f}button:disabled{opacity:.4;cursor:default}\n"
  ".w2{display:grid;grid-template-columns:1fr 1fr;gap:8px}.w3{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:8px}.w3 button{padding:12px 2px;font-size:15px}\n"
  "input,select{font:inherit;background:#10151b;color:inherit;border:1px solid #3a4753;border-radius:8px;padding:9px;width:100%}label{display:block;margin:9px 0 4px;color:#b9c4ce}\n"
  ".p{height:16px;background:#10151b;border-radius:8px;overflow:hidden;margin:6px 0 4px}.p i{display:block;height:100%;width:0;background:#2f7df6;transition:width .3s}\n"
  "#tabs{display:flex;gap:6px;margin-bottom:12px}#tabs button{margin:0;background:#1a222b;padding:10px 4px}#tabs button.n{background:#2f7df6}\n"
  ".kv{display:grid;grid-template-columns:auto 1fr;gap:4px 12px;font-size:15px}.kv span{color:#93a1ae}pre{background:#10151b;border-radius:8px;padding:10px;overflow:auto;font:13px/1.45 ui-monospace,Consolas,monospace;margin:10px 0 0;max-height:62vh}\n"
  ".t{display:flex;gap:8px;align-items:center;padding:8px 10px;background:#10151b;border-radius:9px;margin:6px 0}.t span{flex:1}.t button{width:auto;margin:0;padding:3px 11px;background:#2b3641}#net{display:none;background:#5a4210;border-radius:10px;padding:11px;margin-bottom:12px}\n"
  "details summary{cursor:pointer;color:#b9c4ce}@media(min-width:900px){body{max-width:1100px;padding:22px}.two{display:grid;grid-template-columns:1fr 1fr;gap:14px;align-items:start}}\n"
  "</style></head><body><h1>DSO138: прошивальщик</h1><div id=\"net\"></div>\n"
  "<div id=\"tabs\"><button data-t=\"a\">Прошивка</button><button data-t=\"b\">Память</button><button data-t=\"c\">Связь</button></div>\n"
  "<div class=\"b\" id=\"job\" style=\"display:none\"><div id=\"js\"></div><div class=\"p\" id=\"jp\"><i id=\"jb\"></i></div></div>\n"
  "<div id=\"ta\" class=\"two\"><div>\n"
  "<div class=\"b\"><h2>DSO</h2><div id=\"chip\" class=\"m\">Ещё не подключались</div><button id=\"con\">Подключиться</button><div class=\"w3\"><button class=\"q\" data-j=\"7\">Сброс</button><button class=\"q\" data-j=\"8\">Стоп</button><button class=\"q\" data-j=\"9\">Пуск</button></div></div>\n"
  "<div class=\"b\"><h2>Прошивки DSO на GitHub</h2><div id=\"gd\"></div><button class=\"q\" id=\"dl\">Обновить список</button></div></div><div>\n"
  "<div class=\"b\"><h2>Прошить свой файл</h2><input type=\"file\" id=\"f\" accept=\".bin,.hex\"><div id=\"ab\"><label>Адрес для .bin</label><input id=\"fa\" value=\"0x08000000\"></div><div id=\"fi\" class=\"m\" style=\"margin-top:8px\"></div>\n"
  "<button id=\"fl\">Прошить</button><button class=\"q\" id=\"ve\">Только сравнить с чипом</button></div>\n"
  "<div class=\"b\"><h2>Сохранить то, что в чипе</h2><button class=\"q\" id=\"cd\">Скачать файлом .bin</button></div>\n"
  "<div class=\"b\"><details><summary>Стирание и защита</summary><button class=\"x\" id=\"er\">Стереть чип</button><div id=\"eq\" style=\"display:none\"><div style=\"margin-top:10px\">Что стираем?</div><div class=\"w2\"><button id=\"e1\">Оставить калибровку</button><button class=\"x\" id=\"e2\">Стереть полностью</button></div><div class=\"m\" style=\"margin-top:6px\">Вместе с калибровкой остаются настройки и сохранённая волна.</div></div><div class=\"w2\"><div><label>С адреса</label><input id=\"ea\" value=\"0x08000000\"></div><div><label>До адреса</label><input id=\"eb\" value=\"0x08000400\"></div></div><button class=\"x\" id=\"ep\">Стереть эти страницы</button><button class=\"x\" id=\"ul\">Снять защиту от чтения</button></details></div></div></div>\n"
  "<div id=\"tb\" style=\"display:none\"><div class=\"b\"><h2>Память чипа</h2><div class=\"m\">DSO при этом продолжает работать.</div><div class=\"w2\"><div><label>Адрес</label><input id=\"ma\" value=\"0x08000000\"></div><div><label>Байт</label><input id=\"mn\" value=\"256\"></div></div>\n"
  "<div class=\"w3\"><button class=\"q\" data-m=\"0x08000000\">Программа</button><button class=\"q\" data-m=\"0x0800F000\">Настройки</button><button class=\"q\" data-m=\"0x20000000\">Оперативная</button></div><div class=\"w2\"><button id=\"mr\">Прочитать</button><button class=\"q\" id=\"ml\">Обновлять вживую</button></div><pre id=\"mx\" style=\"display:none\"></pre></div>\n"
  "<div class=\"b\"><h2>Переменные вживую</h2><div id=\"vl\"></div><div class=\"w3\"><input id=\"va\" placeholder=\"0x20000000\"><select id=\"vt\"><option value=\"u32\">u32</option><option value=\"i32\">i32</option><option value=\"u16\">u16</option><option value=\"i16\">i16</option><option value=\"u8\">u8</option><option value=\"f32\">float</option></select><input id=\"vn\" placeholder=\"имя\"></div><button class=\"q\" id=\"vb\">Добавить</button></div></div>\n"
  "<div id=\"tc\" class=\"two\" style=\"display:none\"><div class=\"b\"><h2>Домашний Wi-Fi</h2><div id=\"ws\"></div><div id=\"wl\"></div><button class=\"q\" id=\"sc\">Найти сети</button><div id=\"sl\"></div>\n"
  "<div id=\"wp\" style=\"display:none\"><label id=\"wn\"></label><input id=\"pw\" type=\"text\" autocomplete=\"off\" autocapitalize=\"off\" placeholder=\"Пароль сети\"><button id=\"wc\">Подключить</button></div><div id=\"wa\" style=\"margin-top:8px\"></div></div>\n"
  "<div class=\"b\"><h2>Прошивка ESP</h2><div id=\"ge\" class=\"m\"></div><button class=\"q\" id=\"ck\">Проверить обновление</button><button id=\"ot\">Обновить ESP</button></div><div class=\"b\"><h2>Отчёт тестов</h2><div class=\"m\">Файл OTCHET.TXT с карты памяти</div><button onclick=\"location.href='/otchet?f=1'\">Скачать отчёт</button></div></div>\n"
  "<script>\n"
  "const $=i=>document.getElementById(i),J={con:1,flash:2,ver:4,erase:5,unl:6,check:10,dso:11,ota:12,list:13};let S=null,tab='a',fail=0,F=null,pick=null,live=0,lock=0,build='',wasB=0,V=[];\n"
  "try{V=JSON.parse(localStorage.v||'[]')}catch(e){}\n"
  "const esc=t=>String(t).replace(/[<>&\"]/g,c=>'&#'+c.charCodeAt(0)+';'),hx=(v,n)=>(v>>>0).toString(16).toUpperCase().padStart(n,'0'),kb=n=>n<1024?n+' байт':(n/1024).toFixed(1)+' КБ',wh=t=>t?new Date(t*1000).toLocaleString('ru-RU',{day:'2-digit',month:'2-digit',year:'numeric',hour:'2-digit',minute:'2-digit'}):'время неизвестно';\n"
  "const DEV={0x410:'STM32F103 (средний)',0x412:'STM32F103 (малый)',0x414:'STM32F103 (большой)',0x418:'STM32F105/107',0x420:'STM32F100',0x428:'STM32F100 (большой)'};\n"
  "async function post(u,b){let r=await fetch(u,{method:'POST',body:b===undefined?'':b,headers:{'X-DSO':'1'}});return r.text()}\n"
  "async function run(j,x){try{let t=await post('/do?j='+j+'&t='+Math.floor(Date.now()/1000)+(x||''));if(t!='ok')alert(t)}catch(e){alert('Нет связи с ESP')}poll()}\n"
  "function show(t){tab=t;['a','b','c'].forEach(i=>$('t'+i).style.display=i==t?'':'none');document.querySelectorAll('#tabs button').forEach(b=>b.className=b.dataset.t==t?'n':'')}\n"
  "document.querySelectorAll('#tabs button').forEach(b=>b.onclick=()=>show(b.dataset.t));show('a');\n"
  "$('con').onclick=()=>run(J.con);document.querySelectorAll('[data-j]').forEach(b=>b.onclick=()=>run(b.dataset.j));\n"
  "let gt='',asked=0;$('dl').onclick=()=>run(J.list);function put(i){run(J.dso,'&m='+S.fw[i].md5)}\n"
  "$('cd').onclick=()=>{if(!S.chip.ok){alert('Сначала нажми «Подключиться»');return}location='/mem?f=1&a=0x08000000&n='+S.chip.kb*1024};\n"
  "$('er').onclick=()=>{$('eq').style.display=$('eq').style.display?'':'none'};$('e1').onclick=()=>{$('eq').style.display='none';run(J.erase,'&a=0x08000000&b=0x0800E000')};$('e2').onclick=()=>{$('eq').style.display='none';run(J.erase,'&a=0&b=0')};\n"
  "$('ep').onclick=()=>{let a=+$('ea').value,b=+$('eb').value;if(!(a>=0x08000000&&b>a)){alert('Неправильные адреса');return}run(J.erase,'&a='+a+'&b='+b)};\n"
  "$('ul').onclick=()=>{if(confirm('Снять защиту от чтения?\\n\\nЧип при этом полностью сотрётся, вместе с калибровкой.'))run(J.unl)};\n"
  "/* файлы */\n"
  "function hex(t){let base=0,seg=[],lo=1/0,hi=0;for(let[l,s]of t.split(/\\r?\\n/).entries()){s=s.trim();if(!s)continue;let bad=()=>{throw'Ошибка в .hex, строка '+(l+1)};if(s[0]!=':'||s.length%2==0||s.length<11||/[^0-9a-f]/i.test(s.slice(1)))bad();let b=s.slice(1).match(/../g).map(x=>parseInt(x,16));if(b.reduce((a,x)=>a+x,0)&255||b.length!=b[0]+5)bad();let a=b[1]<<8|b[2],d=b.slice(4,-1);if(b[3]==0){let p=base+a;seg.push([p,d]);lo=Math.min(lo,p);hi=Math.max(hi,p+d.length)}else if(b[3]==4)base=(d[0]<<8|d[1])*65536;else if(b[3]==2)base=(d[0]<<8|d[1])*16;else if(b[3]==1)break}\n"
  "if(!seg.length)throw'В файле нет данных';lo&=~3;if(hi-lo>131072)throw'В .hex данные разбросаны больше чем на 128 КБ';let o=new Uint8Array(hi-lo).fill(255);seg.forEach(([p,d])=>o.set(d,p-lo));return{a:lo,d:o}}\n"
  "async function load(){let f=$('f').files[0];F=null;$('ab').style.display=f&&/\\.hex$/i.test(f.name)?'none':'';if(!f){$('fi').textContent='';return}try{let b=await f.arrayBuffer();if(/\\.hex$/i.test(f.name))F=hex(new TextDecoder().decode(b));else F={a:+$('fa').value,d:new Uint8Array(b)};F.n=f.name;let v=new DataView(F.d.buffer),w='';\n"
  "if(F.a==0x08000000&&F.d.length>8){let sp=v.getUint32(0,true),pc=v.getUint32(4,true);if(sp<0x20000000||sp>0x20020000||pc<0x08000000||pc>0x08100000||!(pc&1))w='<br><b class=\"r\">Не похоже на прошивку STM32. Проверь, тот ли это файл.</b>';F.w=w}\n"
  "if(!(F.a>=0x08000000)||F.d.length>131072)throw F.d.length>131072?'Файл больше 128 КБ':'Неправильный адрес';$('fi').innerHTML='Размер '+kb(F.d.length)+', адрес 0x'+hx(F.a,8)+w}catch(e){F=null;$('fi').innerHTML='<b class=\"r\">'+esc(e.message||e)+'</b>'}}\n"
  "$('f').onchange=load;$('fa').onchange=load;\n"
  "async function file(j,q){if(!F){alert('Сначала выбери файл');return}if(q&&F.w&&!confirm('Файл не похож на прошивку STM32. Всё равно прошить?'))return;try{let t=await post('/up?a='+F.a+'&n='+encodeURIComponent(F.n.slice(-40)),F.d);if(t!='ok'){alert(t);return}}catch(e){alert('Файл не загрузился, нет связи с ESP');return}run(j)}\n"
  "$('fl').onclick=()=>file(J.flash,1);$('ve').onclick=()=>file(J.ver);\n"
  "/* память */\n"
  "async function mem(a,n){let r=await fetch('/mem?a='+a+'&n='+n);if(!r.ok)throw await r.text();return new DataView(await r.arrayBuffer())}\n"
  "let last=null;async function dump(){let a=(+$('ma').value)>>>0&~3,n=Math.min(+$('mn').value||256,4096);$('mx').style.display='';try{let v=await mem(a>>>0,n),o='';for(let i=0;i<v.byteLength;i+=16){let h='',c='';for(let k=0;k<16;k++){if(i+k>=v.byteLength){h+='   ';continue}let b=v.getUint8(i+k),ch=last&&last.a==a&&i+k<last.v.byteLength&&last.v.getUint8(i+k)!=b;h+=(ch?'<b class=\"y\">'+hx(b,2)+'</b>':hx(b,2))+(k==7?'  ':' ');c+=b>31&&b<127?esc(String.fromCharCode(b)):'.'}o+='<span class=\"m\">'+hx(a+i,8)+'</span>  '+h+' '+c+'\\n'}last={a:a,v:v};$('mx').innerHTML=o}catch(e){$('mx').innerHTML='<b class=\"r\">'+esc(e.message?'Нет связи с ESP':e)+'</b>';live=0;lb()}}\n"
  "function lb(){$('ml').textContent=live?'Остановить':'Обновлять вживую'}$('mr').onclick=dump;$('ml').onclick=()=>{live=!live;lb()};document.querySelectorAll('[data-m]').forEach(b=>b.onclick=()=>{$('ma').value=b.dataset.m;dump()});\n"
  "function sv(){try{localStorage.v=JSON.stringify(V)}catch(e){}}\n"
  "function vars(){$('vl').innerHTML=V.map((x,i)=>'<div class=\"t\"><span>'+esc(x.n||'0x'+hx(x.a,8))+' <span class=\"m\">'+x.t+'</span></span><b id=\"v'+i+'\">?</b><button onclick=\"V.splice('+i+',1);sv();vars()\">×</button></div>').join('')||'<div class=\"m\">Добавь адрес, и значение будет обновляться, пока открыта эта вкладка.</div>'}vars();\n"
  "$('vb').onclick=()=>{let a=+$('va').value;if(!(a>=0x20000000)){alert('Введи адрес, например 0x20000100');return}V.push({a:a,t:$('vt').value,n:$('vn').value});sv();vars()};\n"
  "async function watch(){for(let i=0;i<V.length;i++){let x=V[i],e=$('v'+i);if(!e)return;try{let v=await mem(x.a-x.a%4,8),o=x.a%4,z=v.byteLength,g={u32:()=>v.getUint32(o,true),i32:()=>v.getInt32(o,true),u16:()=>v.getUint16(o,true),i16:()=>v.getInt16(o,true),u8:()=>v.getUint8(o),f32:()=>+v.getFloat32(o,true).toPrecision(7)}[x.t]();e.textContent=x.t[0]=='u'?g+'  (0x'+g.toString(16).toUpperCase()+')':g}catch(z){e.textContent=z.message?'нет связи':'не читается'}}}\n"
  "/* связь */\n"
  "$('ck').onclick=()=>run(J.check);$('ot').onclick=()=>{if(confirm('Обновить прошивку ESP с GitHub?'))run(J.ota)};\n"
  "let scan=0;async function nets(n){try{let q=await(await fetch('/scan'+(n?'?new=1':''))).json();if(q.run){$('sl').innerHTML='<div class=\"m\" style=\"margin-top:8px\">Ищу сети</div>';scan=1;return}scan=0;let by={};q.l.forEach(x=>{if(!by[x[0]]||by[x[0]][1]<x[1])by[x[0]]=x});let a=Object.values(by).sort((x,y)=>y[1]-x[1]);$('sl').innerHTML=a.map(x=>'<div class=\"t\" style=\"cursor:pointer\"><span>'+esc(x[0])+'</span><span class=\"m\" style=\"flex:none\">'+x[1]+' дБм'+(x[2]?'':', открытая')+'</span></div>').join('')||'<div class=\"m\" style=\"margin-top:8px\">Сетей не видно</div>';[...$('sl').children].forEach((d,i)=>d.onclick=()=>{if(!a[i])return;pick=a[i][0];$('wp').style.display='';$('wn').textContent='Сеть '+pick;$('pw').value='';$('pw').focus()})}catch(e){}}\n"
  "$('sc').onclick=()=>nets(1);$('wc').onclick=async()=>{try{let t=await post('/wifi',pick+'\\n'+$('pw').value);if(t!='ok'){alert(t);return}$('wp').style.display='none';$('sl').innerHTML=''}catch(e){alert('Нет связи с ESP')}poll()};\n"
  "async function wdel(i){if(!confirm('Забыть сеть '+S.wifi.nets[i]+'?'))return;let t=await post('/wifi?del='+i).catch(()=>'Нет связи с ESP');if(t!='ok')alert(t);poll()}\n"
  "let wt='';function draw(){let c=S.chip,b=S.busy,w=S.wifi;\n"
  "$('job').style.display=b||S.res?'':'none';$('jp').style.display=b?'':'none';$('jb').style.width=S.pct+'%';$('js').innerHTML=b?esc(S.step)+' <span class=\"m\">'+S.pct+' %</span>':'<b class=\"'+(S.res==1?'g':'r')+'\">'+esc(S.msg)+'</b>';\n"
  "$('chip').innerHTML=c.ok?'<div class=\"kv\"><span>Чип</span><b>'+(DEV[c.dev]||'код 0x'+hx(c.dev,3))+'</b><span>Память</span><b>'+c.kb+' КБ, страница '+c.page/1024+' КБ</b><span>Прошивка</span><b>'+(c.same==1?'<span class=\"g\">версия '+esc(c.ver)+'</span>':c.same==2?'<span class=\"y\">нет в списке GitHub</span>':'не сверялась')+'</b><span>Процессор</span><b>'+(c.halt?'<span class=\"y\">остановлен</span>':'работает')+'</b><span>Защита чтения</span><b>'+(c.rdp?'<span class=\"r\">включена</span>':'нет')+'</b><span>Номер</span><b style=\"overflow-wrap:anywhere;font-weight:400\">'+c.uid+'</b><span>Связь</span><b>'+c.khz+' кГц'+(c.swap?', <span class=\"y\">DIO и CLK перепутаны, работаю и так</span>':'')+'</b></div>':'Нажми «Подключиться». Провода: DIO на D21, CLK на D22, земля на землю.';\n"
  "let q=S.fw.map((f,i)=>'<div class=\"t\"><span><b>'+esc(f.v)+'</b> <span class=\"m\">'+esc(f.d)+', '+f.kb+' КБ</span>'+(f.t?'<br><span class=\"m\">'+esc(f.t)+'</span>':'')+(c.same==1&&c.ver==f.v?'<br><b class=\"g\">Стоит сейчас</b>':'')+'</span><button style=\"background:#2f7df6;padding:9px 13px\"'+(b||!w.on?' disabled':'')+' onclick=\"put('+i+')\">Поставить</button></div>').join('')||'<div class=\"m\">'+(w.on?'Список ещё не загружен.':'')+'</div>';if(!w.on)q+='<div class=\"y\" style=\"margin-top:6px\">ESP не в домашней сети. Подключи её на вкладке «Связь».</div>';if(q!=gt)$('gd').innerHTML=gt=q;\n"
  "if(w.on&&!b&&!S.fw.length&&!asked&&!S.res){asked=1;setTimeout(()=>run(J.list),0)}\n"
  "if(S.dirty&&!b)$('chip').innerHTML+='<div class=\"y\" style=\"margin-top:8px\">Прошлая прошивка оборвалась. Поставь её ещё раз.</div>';\n"
  "$('ws').innerHTML=w.on?'<b class=\"g\">Подключена к '+esc(w.ssid)+'</b>, '+w.rssi+' дБм<br>Адрес в этой сети: <b>http://'+w.ip+'</b> или <b>http://dso.local</b>':'<span class=\"y\">ESP не в домашней сети</span>';\n"
  "let h=w.nets.map((n,i)=>'<div class=\"t\"><span>'+esc(n)+'</span><button onclick=\"wdel('+i+')\">×</button></div>').join('');if(h!=wt)$('wl').innerHTML=wt=h;\n"
  "$('wa').innerHTML=w.add==1?'Подключаюсь. Страница может на несколько секунд пропасть.':w.add==3?'<b class=\"r\">Не подключилась. Проверь пароль и что сеть 2,4 ГГц.</b>':w.add==2?'<b class=\"g\">Сеть сохранена</b>':'';\n"
  "let g=S.gesp;$('ge').innerHTML='Стоит '+S.esp.ver+', сборка '+esc(S.esp.date)+(g.md5?'<br>На GitHub '+esc(g.ver)+', '+esc(g.date)+'<br>'+(g.md5==S.esp.md5?'<b class=\"g\">Стоит последняя сборка</b>':'<b class=\"y\">Есть новая сборка</b>'):'')+(S.part?'':'<br><b class=\"y\">Разметка памяти старая, места под новые функции мало. Прошей один раз по USB из папки, где рядом лежит partitions.csv.</b>');\n"
  "['con','dl','fl','ve','cd','er','e1','e2','ep','ul','ck','ot'].forEach(i=>$(i).disabled=!!b);document.querySelectorAll('[data-j]').forEach(x=>x.disabled=!!b);if(!w.on)$('dl').disabled=$('ck').disabled=$('ot').disabled=true;\n"
  "if(!S.store)$('gd').innerHTML=gt='<b class=\"r\">В ESP нет места под файлы. Прошей её по USB из папки, где лежит partitions.csv.</b>'}\n"
  "async function poll(){if(lock)return;lock=1;try{let a=new AbortController(),t=setTimeout(()=>a.abort(),4000);S=await(await fetch('/s',{signal:a.signal})).json();clearTimeout(t);if(build&&build!=S.esp.md5){location.reload();return}build=S.esp.md5;fail=0;$('net').style.display='none';draw();if(!S.busy&&tab=='b'){if(live)await dump();if(V.length)await watch()}if(scan&&tab=='c')await nets(0)}catch(e){if(++fail>2){$('net').style.display='block';$('net').textContent='Нет связи с ESP. Проверь, что ты в сети DSO-ESP или в домашней сети вместе с ней.'}}lock=0}\n"
  "setInterval(poll,700);poll();\n"
  "</script></body></html>\n";

#define wout (wmem->out)
#define SEND(...) do { int n_ = snprintf(wout, sizeof wout, __VA_ARGS__); \
    if (httpd_resp_send_chunk(r, wout, n_ < (int)sizeof wout ? n_ : sizeof wout - 1)) return ESP_FAIL; } while (0)
#define U(x) (unsigned)(x)
static const char *js(const char *s, char *o, int n)   /* строка внутрь JSON */
{
  int k = 0;
  for (; *s && k < n - 7; s++) {
    uint8_t c = *s;
    if (c == '"' || c == '\\') { o[k++] = '\\'; o[k++] = c; }
    else if (c < 32) k += snprintf(o + k, 7, "\\u%04x", c);
    else o[k++] = c;
  }
  o[k] = 0; return o;
}
static void json(httpd_req_t *r) { httpd_resp_set_type(r, "application/json"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); }
static esp_err_t text(httpd_req_t *r, const char *s)
{
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(r, s);
}
static bool query(httpd_req_t *r, const char *k, char *v, int n)
{
  char q[300], e[200];
  if (httpd_req_get_url_query_str(r, q, sizeof q) || httpd_query_key_value(q, k, e, sizeof e)) return false;
  int j = 0;                                  /* %XX и + */
  for (int i = 0; e[i] && j < n - 1; i++) {
    if (e[i] == '%' && isxdigit((uint8_t)e[i + 1]) && isxdigit((uint8_t)e[i + 2])) { char h[3] = { e[i + 1], e[i + 2], 0 }; v[j++] = strtol(h, NULL, 16); i += 2; }
    else v[j++] = e[i] == '+' ? ' ' : e[i];
  }
  v[j] = 0; return true;
}
static uint32_t num(httpd_req_t *r, const char *k, uint32_t d) { char v[24]; return query(r, k, v, sizeof v) ? strtoul(v, NULL, 0) : d; }
/* команды принимаются только от своей страницы: чужой сайт в браузере такой заголовок послать не может */
static bool own(httpd_req_t *r) { char v[4]; return !httpd_req_get_hdr_value_str(r, "X-DSO", v, sizeof v) && v[0] == '1'; }

static esp_err_t h_root(httpd_req_t *r)
{
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, index_html, HTTPD_RESP_USE_STRLEN);
}
static esp_err_t h_stat(httpd_req_t *r)
{
  char a[260], b[460];
  json(r);
  SEND("{\"busy\":%u,\"pct\":%u,\"step\":\"%s\",\"res\":%u,\"msg\":\"%s\",\"up\":%u,\"heap\":%u,\"dirty\":%u,\"store\":%d,\"part\":%d,",
       busy, pct, js(step_, a, sizeof a), result, js(msg_, b, sizeof b), U(millis() / 1000), U(ESP.getFreeHeap()), prefs.getBool("dirty", false), sp != NULL, esp_ota_get_running_partition()->size >= 0x1C0000);
  SEND("\"chip\":{\"ok\":%u,\"id\":%u,\"dev\":%u,\"rev\":%u,\"kb\":%u,\"page\":%u,\"rdp\":%u,\"wrp\":%u,\"halt\":%u,\"swap\":%u,\"khz\":%u,\"same\":%u,\"ver\":\"%s\",\"uid\":\"%08X%08X%08X\"},",
       chip.ok, U(chip.id), chip.dev, chip.rev, chip.kb, chip.page, chip.rdp, U(chip.wrp), chip.halted, chip.swapped, U(chip.khz), chip.same, js(chip.ver, a, sizeof a), U(chip.uid[2]), U(chip.uid[1]), U(chip.uid[0]));
  SEND("\"slot\":[");
  for (int i = 0; i < S_N; i++) SEND("%s{\"len\":%u,\"addr\":%u,\"when\":%u,\"name\":\"%s\",\"md5\":\"%s\"}", i ? "," : "", U(slots[i].len), U(slots[i].addr), U(slots[i].when), js(slots[i].name, a, sizeof a), slots[i].md5);
  SEND("],\"esp\":{\"ver\":\"" FW_VER "\",\"date\":\"" __DATE__ " " __TIME__ "\",\"md5\":\"%s\"},\"gesp\":{\"ver\":\"%s\",\"md5\":\"%s\",\"date\":\"%s\"},\"fw\":[",
       myMd5, js(ghEsp.ver, a, 80), ghEsp.size ? ghEsp.md5 : "", js(ghEsp.date, b, 80));
  for (int i = 0; i < nfw; i++) { char d[40], v[40]; SEND("%s{\"v\":\"%s\",\"md5\":\"%s\",\"d\":\"%s\",\"kb\":%u,\"t\":\"%s\"}", i ? "," : "", js(fw[i].ver, v, sizeof v), fw[i].md5, js(fw[i].date, d, sizeof d), U((fw[i].size + 1023) / 1024), js(fw[i].about, a, sizeof a)); }
  SEND("],");
  bool on = WiFi.status() == WL_CONNECTED;
  SEND("\"wifi\":{\"on\":%d,\"ssid\":\"%s\",\"ip\":\"%s\",\"rssi\":%d,\"add\":%u,\"nets\":[", on, on ? js(WiFi.SSID().c_str(), a, sizeof a) : "", on ? WiFi.localIP().toString().c_str() : "", on ? (int)WiFi.RSSI() : 0, addSt);
  for (int i = 0; i < nnet; i++) SEND("%s\"%s\"", i ? "," : "", js(ns_[i], a, sizeof a));
  SEND("]}}");
  return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t h_scan(httpd_req_t *r)
{
  char a[260];
  if (num(r, "new", 0)) scanReq = true;
  int n = scanReq ? WIFI_SCAN_RUNNING : WiFi.scanComplete();
  json(r);
  SEND("{\"run\":%d,\"l\":[", n == WIFI_SCAN_RUNNING);
  for (int i = 0, k = 0; i < n && i < 30; i++) if (WiFi.SSID(i).length()) SEND("%s[\"%s\",%d,%d]", k++ ? "," : "", js(WiFi.SSID(i).c_str(), a, sizeof a), (int)WiFi.RSSI(i), WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
  SEND("]}");
  return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t h_wifi(httpd_req_t *r)
{
  if (!own(r)) return text(r, "Открой страницу ESP заново");
  if (busy) return text(r, "Дождись конца работы");
  uint32_t d = num(r, "del", 99);
  if (d < (uint32_t)nnet) {
    bool cur = WiFi.status() == WL_CONNECTED && WiFi.SSID() == ns_[d];
    for (int i = d; i < nnet - 1; i++) { strcpy(ns_[i], ns_[i + 1]); strcpy(np_[i], np_[i + 1]); }
    nnet--; nets_save(); if (cur) rejoin = true;
    return text(r, "ok");
  }
  if (addSt == 1) return text(r, "Уже подключаюсь, подожди");
  /* имя и пароль в теле запроса: первая строка имя, вторая пароль */
  char b[120]; int n = 0, k;
  while (n < (int)sizeof b - 1 && n < (int)r->content_len && (k = httpd_req_recv(r, b + n, sizeof b - 1 - n)) > 0) n += k;
  b[n] = 0;
  char *p = strchr(b, '\n');
  if (!p) return text(r, "Выбери сеть");
  *p++ = 0;
  if (!b[0] || strlen(b) > 32 || strlen(p) > 64) return text(r, "Имя или пароль слишком длинные");
  strcpy(addS, b); strcpy(addP, p);
  addSt = 1; addReq = true;
  return text(r, "ok");
}
static esp_err_t h_do(httpd_req_t *r)
{
  if (!own(r)) return text(r, "Открой страницу ESP заново");
  uint32_t t = num(r, "t", 0);
  if (t > 1700000000 && time(NULL) < 1700000000) { struct timeval v; v.tv_sec = t; v.tv_usec = 0; settimeofday(&v, NULL); }
  uint32_t j = num(r, "j", 0);
  if (j < J_CONNECT || j > J_LIST) return text(r, "ok");
  if (busy) return text(r, "Уже идёт работа, подожди");
  if (T.run) return text(r, "На экране DSO идёт тест. Дождись конца или останови его");
  if (j == J_DSO && !query(r, "m", pickMd5, sizeof pickMd5)) return text(r, "Выбери прошивку");
  if (j == J_ERASE) { eraseFrom = num(r, "a", 0); eraseTo = num(r, "b", 0); }
  return text(r, start(j) ? "ok" : "Уже идёт работа, подожди");
}
/* файл со страницы: уже разобранный .bin, адрес и имя в запросе */
static esp_err_t h_up(httpd_req_t *r)
{
  uint8_t (&b)[2048] = wmem->b2;
  char nm[140] = "";
  if (!own(r)) return text(r, "Открой страницу ESP заново");
  if (busy || T.run) return text(r, "Уже идёт работа, подожди");
  uint32_t len = r->content_len, addr = num(r, "a", FBASE), o = 0;
  if (!len || len > SLOT_MAX) return text(r, len ? "Файл больше 128 КБ" : "Файл пустой");
  busy = 1; pct = 0; result = 0; msg_[0] = 0; strcpy(step_, "Загружаю файл в ESP");
  query(r, "n", nm, sizeof nm);
  int c = strlen(nm); if (c > 46) { c = 46; while (c && (nm[c] & 0xC0) == 0x80) c--; nm[c] = 0; }
  bool ok = sbegin(S_WORK);
  int miss = 0;
  while (ok && o < len) {
    int n = httpd_req_recv(r, (char *)b, len - o < sizeof b ? len - o : sizeof b);
    if (n == HTTPD_SOCK_ERR_TIMEOUT && ++miss < 5) continue;
    if (n <= 0) { busy = 0; step_[0] = 0; fail("Загрузка файла оборвалась"); return ESP_FAIL; }
    ok = sput(S_WORK, o, b, n); o += n; pct = 100 * o / len;
  }
  ok = ok && send_(S_WORK, len, addr, nm[0] ? nm : "файл");
  step_[0] = 0; busy = 0;
  return text(r, ok ? "ok" : msg_);
}
static esp_err_t raw_(httpd_req_t *r, const char *nm)
{
  static char d[80]; snprintf(d, sizeof d, "attachment; filename=\"%s\"", nm);
  httpd_resp_set_type(r, "application/octet-stream");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_set_hdr(r, "Content-Disposition", d);
}
/* память чипа, процессор DSO при этом не останавливается. f=1 отдать файлом */
static esp_err_t h_mem(httpd_req_t *r)
{
  uint32_t (&b)[256] = wmem->b3;
  uint32_t a = num(r, "a", FBASE) & ~3u, n = (num(r, "n", 256) + 3) & ~3u;
  bool file = num(r, "f", 0);
  if (!n || n > 0x100000) return text(r, "Неправильная длина");
  if (busy || T.run || xSemaphoreTake(swdLock, pdMS_TO_TICKS(500)) != pdTRUE) { httpd_resp_set_status(r, "503 Busy"); return text(r, "ESP занята"); }
  esp_err_t e = ESP_OK;
  uint8_t keep = result; char km[420]; memcpy(km, msg_, sizeof km);
  bool ok = attach();
  uint32_t k = n < 1024 ? n / 4 : 256;
  ok = ok && rd(a, b, k);
  if (!ok) {
    char t[420]; snprintf(t, sizeof t, "%s", chip.id ? "Эта память не читается (нет такого адреса или стоит защита)" : msg_);
    httpd_resp_set_status(r, "409 No chip"); e = text(r, t);
  } else {
    if (file) raw_(r, "dso138_chip.bin"); else { httpd_resp_set_type(r, "application/octet-stream"); httpd_resp_set_hdr(r, "Cache-Control", "no-store"); }
    for (;;) {
      if (httpd_resp_send_chunk(r, (char *)b, k * 4)) { e = ESP_FAIL; break; }
      a += k * 4; n -= k * 4;
      if (!n) { e = httpd_resp_send_chunk(r, NULL, 0); break; }
      k = n < 1024 ? n / 4 : 256;
      if (!rd(a, b, k)) { e = ESP_FAIL; break; }   /* обрыв соединения: браузер не примет неполный файл */
    }
  }
  pins_off();
  result = keep; memcpy(msg_, km, sizeof km);
  xSemaphoreGive(swdLock);
  return e;
}

/* отчёт тестов, что сейчас в памяти ESP; полный лежит на карте в OTCHET.TXT */
static esp_err_t h_rep(httpd_req_t *r)
{
  if (!num(r, "f", 0)) return text(r, rpn ? rp : "Отчётов пока нет");
  if (T.run || busy) { httpd_resp_set_status(r, "503 Busy"); return text(r, "Идёт тест, подожди"); }
  T.run = 1;                                   /* карту на это время больше никто не тронет */
  esp_err_t e = ESP_OK; uint8_t *b = (uint8_t *)malloc(2048);
  if (b && card_ready() && !f_open(&fil, FREP, FA_READ)) {
    raw_(r, "otchet.txt"); httpd_resp_set_type(r, "text/plain; charset=utf-8");
    UINT n;
    while (!e && !f_read(&fil, b, 2048, &n) && n) e = httpd_resp_send_chunk(r, (char *)b, n);
    f_close(&fil);
    if (!e) e = httpd_resp_send_chunk(r, NULL, 0);
  } else e = text(r, rpn ? rp : "На карте отчёта нет");
  free(b); umnt(); T.run = 0;                  /* память нужна Wi-Fi */
  return e;
}
static httpd_handle_t web;
static void web_start(void)
{
  httpd_config_t h = HTTPD_DEFAULT_CONFIG();
  h.stack_size = 8192; h.max_open_sockets = 6; h.lru_purge_enable = true; h.max_uri_handlers = 10;
  httpd_handle_t s = NULL;
  if (httpd_start(&s, &h)) return;
  web = s;
  static const struct { const char *p; httpd_method_t m; esp_err_t (*h)(httpd_req_t *); } u[] = {
    { "/", HTTP_GET, h_root }, { "/s", HTTP_GET, h_stat }, { "/scan", HTTP_GET, h_scan }, { "/wifi", HTTP_POST, h_wifi },
    { "/do", HTTP_POST, h_do }, { "/up", HTTP_POST, h_up }, { "/mem", HTTP_GET, h_mem }, { "/otchet", HTTP_GET, h_rep },
  };
  for (int i = 0; i < 8; i++) { httpd_uri_t x; memset(&x, 0, sizeof x); x.uri = u[i].p; x.method = u[i].m; x.handler = u[i].h; httpd_register_uri_handler(s, &x); }
}

#include "ui.h"
static void wifi_on(void)
{
  pool_free(); umnt();                         /* память нужна Wi-Fi и связи с GitHub */
  /* прошивальщик работает только вместе с Wi-Fi, без него память отдаём записи */
  if (!wmem) wmem = (struct wm_t *)malloc(sizeof *wmem);
  if (!wb) wb = (uint32_t *)malloc(2048);
  if (!fb) fb = (uint8_t *)malloc(2048);
  if (!work) xTaskCreatePinnedToCore(worker, "work", 10240, NULL, 3, &work, 1);
  WiFi.persistent(false);
  WiFi.setAutoReconnect(false);
  WiFi.mode(WIFI_AP_STA);
  WiFi.setSleep(false);
  WiFi.softAP(AP_NAME, AP_PASS);
  web_start();
  wi = -1; wnext = millis(); wifiOn = true;
}
static void wifi_off(void)
{
  if (web) { httpd_stop(web); web = NULL; }
  MDNS.end();
  WiFi.disconnect(false); delay(50);
  WiFi.mode(WIFI_OFF);
  addSt = 0;
  if (work) { vTaskDelete(work); work = NULL; delay(20); }
  free(wb); free(fb); free(wmem); wb = NULL; fb = NULL; wmem = NULL;
  pool_alloc(false);
  wifiOn = false;
}
void setup()
{
  pinMode(PIN_LED, OUTPUT);
  pinMode(PIN_SDCS, INPUT_PULLUP);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  pinMode(PIN_A, INPUT_PULLUP); pinMode(PIN_B, INPUT_PULLUP);
  prefs.begin("dsoesp", false);
  slots_init(); nets_load();
  snprintf(myMd5, sizeof myMd5, "%s", ESP.getSketchMD5().c_str());
  swdLock = xSemaphoreCreateMutex();
  setenv("TZ", "EET-2EEST,M3.5.0/3,M10.5.0/4", 1); tzset();
#ifndef SIM
  /* каналы DMA закреплены: 1 карта, 2 поток с DSO. Программный перезапуск старую привязку не стирает,
     и тогда оба устройства попадали на один канал: такты шли, а данные в память не приходили */
  DPORT_SET_PERI_REG_BITS(DPORT_SPI_DMA_CHAN_SEL_REG, 3, 0, 2);
  DPORT_SET_PERI_REG_BITS(DPORT_SPI_DMA_CHAN_SEL_REG, 3, 0, 4);
#endif
  pool_alloc(true);                            /* пока память не раздроблена */
  tst_init();
  xTaskCreatePinnedToCore(ui_loop, "ui", 8192, NULL, 2, NULL, 0);
}
void loop()
{
  static bool valid = false; static uint32_t boot = 0;
  if (digitalRead(PIN_BOOT)) boot = 0; else if (!boot) boot = millis(); else if (millis() - boot > 3000) wifiWant = true;
  if (syncing) { delay(20); return; }          /* берём время, Wi-Fi занят */
  if (wifiWant && !wifiOn) { if (!T.run) wifi_on(); } else if (!wifiWant && wifiOn && !busy) wifi_off();
  if (wifiOn) wifi_loop();
  if (!valid && millis() > 15000) { valid = true; esp_ota_mark_app_valid_cancel_rollback(); }
  digitalWrite(PIN_LED, busy || T.run ? millis() / 100 % 2 : WiFi.status() == WL_CONNECTED ? millis() % 2000 < 60 : wifiOn ? millis() % 1000 < 500 : millis() % 3000 < 60);
  delay(20);
}
