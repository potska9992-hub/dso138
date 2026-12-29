/* Тесты и работа с картой. Идут отдельной задачей, экран только показывает строки T.ln */
#pragma once
enum { TJ_NONE, TJ_WIRES, TJ_REC, TJ_VER, TJ_AUTO, TJ_CARD, TJ_SPEED, TJ_FORMAT, TJ_DIR, TJ_DEL, TJ_DSO, TJ_LIST, TJ_OPEN, TJ_NEW };
#define TLN 10
#define RATE 857143u                          /* поток DSO, байт/с */
#define FPC (CH / FR_DATA)                    /* посылок в куске */
static struct {
  volatile uint8_t job, run, stop, kind;      /* run: работа идёт, kind: какая */
  volatile uint8_t ok;                        /* 1 прошло, 2 не прошло, 3 остановлено */
  volatile int pct;                           /* -1: полосы нет */
  char title[60];
  char ln[TLN][160];                          /* первый байт строки может быть цветом: 1 зелёный, 2 красный, 3 жёлтый */
} T;
static TaskHandle_t tstTask;
static uint32_t recSec = 600;                 /* сколько писать */
#define NOW() esp_timer_get_time()
#define UU(x) ((unsigned)(x))

/* переживает перезапуск ESP: какую работу продолжить, когда память освободится */
RTC_NOINIT_ATTR static struct {
  uint32_t magic, job, sec_, wifi, chk;       /* sec_: время записи */
  uint32_t mask, reps, rep, step, hdr, sec, boots, good[4], bad[4], lost, fmax, buf, pmax;   /* автотест */
} KEEP;
#define RTMAGIC 0x52454331u
static uint8_t curJob;
static char tpre[12];                         /* номер повтора перед заголовком */
static bool fresh, wifiBack;                  /* только что перезапустились ради памяти; вернуть Wi-Fi после работы */
static void tl(int i, const char *f, ...)
{
  char t[160]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
  if (i >= 0 && i < TLN) memcpy(T.ln[i], t, sizeof t);
}
static void tclr(const char *title) { T.pct = -1; for (int i = 0; i < TLN; i++) T.ln[i][0] = 0; snprintf(T.title, sizeof T.title, "%s%s", tpre, title); }

/* ---------- отчёт: в памяти и на карте ---------- */
#define RPN 6000
static char rp[RPN + 1]; static int rpn, rps; /* rps: откуда ещё не записано на карту */
static void rep(const char *f, ...)
{
  char t[300]; va_list a; va_start(a, f); int n = vsnprintf(t, sizeof t - 1, f, a); va_end(a);
  if (n > (int)sizeof t - 2) n = sizeof t - 2;
  t[n++] = '\n'; t[n] = 0;
  if (rpn + n > RPN) {                        /* выбросить самые старые строки */
    int c = rpn + n - RPN + 1000; if (c > rpn) c = rpn;
    while (c < rpn && rp[c - 1] != '\n') c++;
    memmove(rp, rp + c, rpn - c); rpn -= c; rps = rps > c ? rps - c : 0;
  }
  memcpy(rp + rpn, t, n + 1); rpn += n;
}
static void rep_head(const char *what)
{
  char d[40] = "время неизвестно"; time_t t = time(NULL);
  if (t > 1700000000) { struct tm m; localtime_r(&t, &m); strftime(d, sizeof d, "%d.%m.%Y %H:%M", &m); }
  rep("%s", ""); rep("=== %s, %s ===", what, d);
}
#define FREP "0:/OTCHET.TXT"
static void rep_save(void)
{
  if (rps >= rpn || !card) return;
  FIL *f = (FIL *)malloc(sizeof(FIL)); UINT w;
  if (!f) return;
  if (!f_open(f, FREP, FA_WRITE | FA_OPEN_ALWAYS)) {
    if (!f_size(f)) f_write(f, "\xEF\xBB\xBF", 3, &w);
    f_lseek(f, f_size(f));
    if (!f_write(f, rp + rps, rpn - rps, &w)) rps += w;
    f_close(f);
  }
  free(f);
}
/* после включения ESP показать конец отчёта, который уже лежит на карте */
static void rep_load(void)
{
  if (rpn || !card) return;
  FIL *f = (FIL *)malloc(sizeof(FIL)); UINT n = 0;
  if (!f) return;
  if (!f_open(f, FREP, FA_READ)) {
    uint32_t z = f_size(f), o = z > RPN - 1500 ? z - (RPN - 1500) : 0;
    f_lseek(f, o);
    if (!f_read(f, rp, RPN - 1500, &n)) {
      UINT c = 0;
      if (o) { while (c < n && rp[c] != '\n') c++; if (c < n) c++; }
      else if (n >= 3 && !memcmp(rp, "\xEF\xBB\xBF", 3)) c = 3;
      memmove(rp, rp + c, n - c); rpn = rps = n - c; rp[rpn] = 0;
    }
    f_close(f);
  }
  free(f);
}

/* ---------- приём потока: DSO поднимает «готово», ESP забирает посылку ---------- */
static const uint32_t SPD[] = { 4000000, 8000000, 10000000, 13333333, 16000000 };
#define NSPD 5
#ifndef SIM
#define RDY_TMO 400                           /* мкс: DSO опускает «готово» через единицы мкс */
#else
#define RDY_TMO 30000
#endif
static uint8_t tpin[3] = { 5, 18, 19 };       /* куда на самом деле пришли TP11, TP12, TP13 */
static int8_t  spd = -1, spha = 0;            /* рабочая скорость и фаза, найденные проверкой проводов */
static struct {
  volatile uint32_t up, down;                 /* сколько раз «готово» поднялось и упало */
  volatile uint8_t  lv, quit, dead, gone, fin;
  spi_device_handle_t dev; bool bus;
  uint32_t *fr;
  uint32_t seed;
  volatile uint32_t n, good, bad, gaps, slips, first[3];
  uint32_t next, miss;
  bool real; uint8_t hold;                    /* настоящие замеры, проверить их не с чем; на сколько мс можно придержать DSO */
  /* запись в кольцо */
  bool sink, open, drop_; uint32_t cur, part, total;
  volatile uint32_t dropb, fmax, fnow, half, held, pk;
} X;
static uint32_t cno[MAXN];                    /* какой это кусок файла */
static uint8_t cms[MAXN], rxDec;              /* каких посылок в куске нет, по битам; сжатие в DSO */
static volatile uint32_t head, tail;
static TaskHandle_t rxTask, writer;
static portMUX_TYPE xm = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR rdy_isr(void *)
{
  uint8_t l = gpio_get_level((gpio_num_t)tpin[0]);
  if (l == X.lv) return;
  X.lv = l;
  if (l) { X.up = X.up + 1; BaseType_t w = 0; if (rxTask) vTaskNotifyGiveFromISR(rxTask, &w); if (w) portYIELD_FROM_ISR(); }
  else X.down = X.down + 1;
}
static bool rx_xfer(int bytes)
{
  spi_transaction_t t;
  memset(&t, 0, sizeof t);
  t.length = t.rxlength = bytes * 8; t.rx_buffer = X.fr;
  return spi_device_transmit(X.dev, &t) == ESP_OK;
}
static void ring_close(void)                  /* кусок собран: отдать на запись, чего не хватает заполнить нулями */
{
  if (!X.open) return;
  X.open = false;
  if (X.drop_) return;
  while (X.part < FPC) { cms[head % cN] |= 1 << X.part; zr4(cq[head % cN] + FR_DATA * X.part++, FR_DATA); }
  cno[head % cN] = X.cur;
  head = head + 1;
  uint32_t f = (head - tail) * CH;   uint32_t h = (cN - 1) * CH / 2; if (f > h && X.fnow <= h) X.half = X.half + 1;
  X.fnow = f; if (f > X.fmax) X.fmax = f; if (f > X.pk) X.pk = f;
  xTaskNotifyGive(writer);
}
static void ring_put(uint32_t no, const uint32_t *d)
{
  uint32_t c = no / FPC, p = no % FPC;
  if (X.open && c != X.cur) ring_close();
  if (c >= X.total) { X.fin = 1; xTaskNotifyGive(writer); return; }
  if (!X.open) {
    /* буфер полон: чуть придержать приём, у самого DSO тоже есть небольшой запас */
    if (head - tail >= (uint32_t)cN - 1) X.held = X.held + 1;
    for (int i = 0; i < X.hold && head - tail >= (uint32_t)cN - 1; i++) delay(1);
    X.open = true; X.cur = c; X.part = 0; X.drop_ = head - tail >= (uint32_t)cN - 1;
    if (!X.drop_) cms[head % cN] = 0;
  }
  if (X.drop_) X.dropb = X.dropb + 1;
  else {
    while (X.part < p) { cms[head % cN] |= 1 << X.part; zr4(cq[head % cN] + FR_DATA * X.part++, FR_DATA); }
    cp4(cq[head % cN] + FR_DATA * p, d, FR_DATA); X.part = p + 1;
  }
  if (p == FPC - 1) { ring_close(); if (c + 1 >= X.total) { X.fin = 1; xTaskNotifyGive(writer); } }
}
static void rx_frame(void)
{
  const uint32_t *w = X.fr;
  if (!X.n) { X.first[0] = w[0]; X.first[1] = w[1]; X.first[2] = w[2]; }
  /* заголовок испорчен: номер неизвестен, место этой посылки в файле заполнится нулями, когда придёт следующая */
  if (w[0] != FR_MAGIC || w[1] - X.next > 1000000u) { X.bad = X.bad + 1; X.miss++; return; }
  uint32_t no = w[1], skip = no - X.next;
  X.gaps = X.gaps + (skip > X.miss ? skip - X.miss : 0); X.miss = 0;
  uint32_t v = fr_first(no, X.seed), e = 0;
  if (!X.real) for (int i = 2; i < FR_SIZE / 4; i++) { e |= w[i] ^ v; v = FR_NEXT(v); }
  if (e) X.bad = X.bad + 1; else X.good = X.good + 1;
  X.next = no + 1;
  if (X.sink) ring_put(no, w + 2);
}
static void rx_loop(void *)
{
  int64_t seen = NOW();
  while (!X.quit) {
    if ((int32_t)(X.up - X.n) <= 0) {
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
      if ((int32_t)(X.up - X.n) <= 0 && NOW() - seen > 1000000) { X.dead = 1; if (X.sink) xTaskNotifyGive(writer); }
      continue;
    }
    seen = NOW();
    if (!rx_xfer(FR_SIZE)) { X.dead = 1; break; }
    bool head_ok = X.fr[0] == FR_MAGIC;
    rx_frame();
    /* DSO опускает «готово», когда у неё ушёл последний байт. Если не опустила, такты потерялись: добавить */
    int64_t t = NOW(); int extra = 0;
    while ((int32_t)(X.down - X.n) <= 0 && !X.quit) {
      if (NOW() - t < RDY_TMO) continue;
      if (head_ok) break;                     /* посылка целая, значит просто прозевали короткую паузу */
      if (++extra > 8) { delay(2); extra = 0; }
      X.slips = X.slips + 1;
      rx_xfer(4); t = NOW();
      if (t - seen > 1000000) { X.dead = 1; break; }
    }
    portENTER_CRITICAL(&xm);
    X.n = X.n + 1;
    if ((int32_t)(X.down - X.n) < 0) { X.down = X.n; X.lv = gpio_get_level((gpio_num_t)tpin[0]); X.up = X.n + X.lv; }
    portEXIT_CRITICAL(&xm);
  }
  X.gone = 1;
  vTaskDelete(NULL);
}
static void tp_free(void)
{
  for (int i = 0; i < 3; i++) { gpio_reset_pin((gpio_num_t)tpin[i]); gpio_set_direction((gpio_num_t)tpin[i], GPIO_MODE_INPUT); gpio_set_pull_mode((gpio_num_t)tpin[i], GPIO_FLOATING); }
}
static void rx_close(void)
{
  X.quit = 1;
  if (rxTask) { xTaskNotifyGive(rxTask); for (int i = 0; i < 300 && !X.gone; i++) delay(1); }
  lk_stream(0, 0, 0);
  gpio_isr_handler_remove((gpio_num_t)tpin[0]);
  rxTask = NULL;
  if (X.dev) { spi_bus_remove_device(X.dev); X.dev = NULL; }
  if (X.bus) {
    spi_bus_free(SPI3_HOST); X.bus = false;
#ifndef SIM
    DPORT_SET_PERI_REG_MASK(DPORT_PERIP_CLK_EN_REG, DPORT_SPI_DMA_CLK_EN);   /* DMA у карты и у DSO общий, а драйвер, закрывая одного, выключил его обоим */
#else
    dma_on = true;
#endif
  }
  if (X.fr) { heap_caps_free(X.fr); X.fr = NULL; }
  tp_free();
}
/* mode: 1 темп записи, 2 как можно быстрее. total > 0: складывать в кольцо */
static bool rx_open(uint32_t hz, int phase, int mode, uint32_t total)
{
  memset((void *)&X, 0, sizeof X);
  if (!lk_stream(0, 0, 0)) return false;
  spi_bus_config_t b; memset(&b, 0, sizeof b);
  b.mosi_io_num = -1; b.miso_io_num = tpin[2]; b.sclk_io_num = tpin[1]; b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 4092;
  if (spi_bus_initialize(SPI3_HOST, &b, SPI_DMA_CH2)) return false;
  X.bus = true;
  spi_device_interface_config_t d; memset(&d, 0, sizeof d);
  d.mode = phase; d.clock_speed_hz = hz; d.spics_io_num = -1; d.queue_size = 1; d.input_delay_ns = 25;
  if (spi_bus_add_device(SPI3_HOST, &d, &X.dev)) { d.input_delay_ns = 0; d.flags = SPI_DEVICE_NO_DUMMY; if (spi_bus_add_device(SPI3_HOST, &d, &X.dev)) { X.dev = NULL; return false; } }
  X.fr = (uint32_t *)heap_caps_malloc(FR_SIZE + 8, MALLOC_CAP_DMA);
  if (!X.fr) return false;
  memset(X.fr, 0xEE, FR_SIZE + 8);            /* если в отчёте останется EE, данные не дошли до памяти */
  rx_xfer(4);                    /* холостая передача ставит такт в исходное положение */
  X.seed = esp_random(); X.sink = total > 0; X.total = total; X.real = mode == 3; X.hold = (M.ver & 255) > 1 ? 7 : 11;
  gpio_num_t r = (gpio_num_t)tpin[0];
  gpio_set_direction(r, GPIO_MODE_INPUT); gpio_set_pull_mode(r, GPIO_PULLDOWN_ONLY);
  gpio_set_intr_type(r, GPIO_INTR_ANYEDGE);
  gpio_install_isr_service(0);                /* если уже стоит, просто вернёт ошибку */
  X.lv = 0;
  if (xTaskCreatePinnedToCore(rx_loop, "rx", 3072, NULL, 19, &rxTask, 1) != pdPASS) { rxTask = NULL; return false; }
  gpio_isr_handler_add(r, rdy_isr, NULL); gpio_intr_enable(r);
  return lk_stream(mode, phase | rxDec << 8, X.seed);
}

/* ---------- 1. провода ---------- */
static bool find_wires(int l)
{
  static const uint8_t esp[3] = { 5, 18, 19 }; static const char *nm[3] = { "TP11", "TP12", "TP13" };
  static const int8_t pat[5] = { 0, 1, 2, 4, 7 };
  uint8_t r[5] = { 0 };
  tpin[0] = 5; tpin[1] = 18; tpin[2] = 19; tp_free();
  for (int k = 0; k < 5; k++) {
    if (!lk_pins(pat[k])) { lk_pins(-1); tl(l, "\2DSO не выполняет команды"); return false; }
    delay(2);
    for (int j = 0; j < 3; j++) r[k] |= gpio_get_level((gpio_num_t)esp[j]) << j;
  }
  lk_pins(-1);
  rep("Уровни D5 D18 D19 при 0,1,2,4,7: %X %X %X %X %X", r[0], r[1], r[2], r[3], r[4]);
  uint8_t m[3]; bool ok = true, same = true;
  for (int i = 0; i < 3; i++) {
    int g = -1, cnt = 0;
    for (int j = 0; j < 3; j++) if (r[1 + i] >> j & 1 && !(r[0] >> j & 1)) { g = j; cnt++; }
    if (cnt == 1) { m[i] = esp[g]; if (g != i) same = false; tl(l + i, "\1%s -> D%d", nm[i], esp[g]); rep("%s -> D%d", nm[i], esp[g]); }
    else { ok = false; tl(l + i, cnt ? "\2%s замкнут с соседним проводом" : "\2%s: сигнал не доходит до ESP", nm[i]); rep("%s: %s", nm[i], cnt ? "замыкание" : "нет сигнала"); }
  }
  if (r[0]) rep("При нулях на всех ножках ESP видит единицу");
  if (!ok || (m[0] == m[1] || m[1] == m[2] || m[0] == m[2])) return false;
  if (!same) { tl(l + 3, "\3Провода перепутаны, учёл это сам"); rep("Провода перепутаны местами, ESP учла это"); }
  memcpy(tpin, m, 3);
  return true;
}
/* гонять поток заданное время. Возвращает число плохих посылок, -1 нет потока */
static int spin(uint32_t hz, int ph, int ms, uint32_t *kbs)
{
  int r = -1; *kbs = 0;
  if (rx_open(hz, ph, 2, 0)) {
    int64_t t = NOW();
    while (NOW() - t < ms * 1000LL && !T.stop && !X.dead) delay(10);
    uint32_t n = X.good, us = NOW() - t;
    if (X.n > 3) { r = X.bad + X.slips + X.gaps; *kbs = (uint64_t)n * FR_DATA * 1000 / us; }
  }
  uint32_t a = X.first[0], b = X.first[1], c = X.first[2], n = X.n, up = X.up, sl = X.slips;
  rx_close();
  if (r) rep("  %u кГц фаза %d: посылок %u, плохих %d, готово %u раз, добавок %u, начало %08X %08X %08X", UU(hz / 1000), ph, UU(n), r, UU(up), UU(sl), UU(a), UU(b), UU(c));
  return r;
}
static bool wires(void)
{
  uint32_t k;
  tclr("Провода TP11-TP13"); rep_head("ПРОВОДА");
  spd = -1;
  tl(0, "Проверяю каждый провод"); 
  if (!find_wires(0)) { tl(5, "\2Поправь провода и повтори"); rep("Итог: провода не в порядке"); return false; }
  T.pct = 5;
  int best = -1, bb = 0x7FFFFFFF;
  for (int p = 0; p < 2 && !T.stop; p++) { int e = spin(SPD[0], p, 400, &k); if (e >= 0 && e < bb) { bb = e; best = p; } }
  if (T.stop) return false;
  if (best < 0) { tl(5, "\2Провода целы, но поток не идёт"); rep("Итог: поток не идёт"); return false; }
  spha = best;
  rep("Фаза SPI %d", spha);
  int top = -1;
  for (int i = 0; i < NSPD && !T.stop; i++) {
    tl(4 + i, "%2u МГц: проверяю", UU((SPD[i] + 500000) / 1000000));
    int e = spin(SPD[i], spha, 6000, &k);
    T.pct = 10 + 90 * (i + 1) / NSPD;
    if (T.stop) break;
    if (e < 0) tl(4 + i, "\2%2u МГц: поток не идёт", UU((SPD[i] + 500000) / 1000000));
    else tl(4 + i, "%c%2u МГц: %4u КБ/с, ошибок %d", e ? 2 : 1, UU((SPD[i] + 500000) / 1000000), UU(k), e);
    rep("%2u МГц: %u КБ/с, ошибок %d", UU((SPD[i] + 500000) / 1000000), UU(k), e);
    if (!e && (i == 0 || top == i - 1)) top = i;
  }
  if (T.stop) return false;
  if (top < 1) { tl(9, "\2Для записи не хватает: укороти провода"); rep("Итог: чистой скорости для записи нет"); return false; }
  spd = top > 1 ? top - 1 : top;              /* работаем на ступень ниже предела */
  prefs.putInt("spd", spd); prefs.putInt("pha", spha); prefs.putBytes("tpin", tpin, 3);
  tl(9, "\1Связь есть, запись на %u МГц", UU((SPD[spd] + 500000) / 1000000));
  rep("Итог: хорошо, предел %u МГц, для записи %u МГц", UU((SPD[top] + 500000) / 1000000), UU((SPD[spd] + 500000) / 1000000));
  return true;
}
/* эталон: карта SD32G в режиме SD, измерено 29.12.2026. Скорость с допуском 10 %, у пауз свой предел: они случайные */
#define ET_W 4582u                            /* запись, КБ/с */
#define ET_R 4777u                            /* чтение, КБ/с */
#define ET_P 54u                              /* самая долгая запись, мс */
#define ET_B 56u                              /* занято буфера, КБ */
static struct { uint32_t w, r, p, b, lost; } bench;
/* ---------- 2. запись ---------- */
typedef struct { uint32_t seed, total, sn; } last_t;   /* что лежит в DSOTEST.BIN */
static bool recf(const char *f, ...)
{
  char t[150]; va_list a; va_start(a, f); vsnprintf(t, sizeof t, f, a); va_end(a);
  tl(8, "\2%s", t); rep("Итог: не прошло. %s", t); return false;
}
/* освободить память под буфер: выключить Wi-Fi, а если память раздроблена, перезапустить ESP и продолжить */
static void keep_set(int j)
{
  KEEP.job = j; KEEP.sec_ = recSec; KEEP.wifi = wifiBack; KEEP.chk = KEEP.job ^ KEEP.sec_ ^ KEEP.rep << 8 ^ KEEP.step << 16 ^ 0x5A17C0DEu; KEEP.magic = RTMAGIC;
}
static bool mem_ready(void)
{
  if (wifiOn) {
    wifiBack = true; wifiWant = false; tl(0, "Выключаю Wi-Fi: нужна память");
    for (int i = 0; i < 500 && wifiOn; i++) delay(10);
  }
  if (!cN) pool_alloc(false);
  if (cN < POOLOK && cN + 1 < bootN && !fresh) {   /* после перезапуска будет больше */
    tl(0, "Освобождаю память, пара секунд");
    if (card_ready()) rep_save();
    keep_set(curJob);
    esp_ota_mark_app_valid_cancel_rollback();  /* иначе перезапуск вернёт прежнюю прошивку ESP */
    umnt(); delay(400); ESP.restart();
  }
  return cN >= 5;
}
static bool record(void)
{
  uint32_t s0 = 0, sec = recSec, pmax = 0, p50 = 0, wbad = 0, done = 0, row = 0;
  uint64_t bt = 0;
  uint32_t hist[5] = { 0 }, mi = 0; uint8_t mpk[60] = { 0 };   /* сколько длились записи; пик буфера по минутам */
  tclr("Запись с DSO на карту");
  bool mem = spd < 0 || mem_ready();
  rep_head("ЗАПИСЬ С DSO НА КАРТУ");
  if (spd < 0) return recf("Сначала пройди тест «Провода»");
  if (!mem) return recf("Мало памяти под буфер: свободно %u КБ, кусок %u КБ", UU(ram_free()), UU(ram_big()));
  tl(0, "Проверяю карту");
  if (!card_ready()) return recf("%s", card_why());
  uint32_t total = (uint64_t)RATE * sec / CH;
  tl(0, "Готовлю место: %u МБ", UU((uint64_t)total * CH / 1000000));
  const char *e = make_file(FN, (uint64_t)total * CH, &s0);
  if (e) return recf("%s", e);
  if (T.stop) return false;
  uint32_t buf = (cN - 1) * CH;
  werr = 0; cerr[0] = 0; head = 0; tail = 0;
  writer = xTaskGetCurrentTaskHandle();
  ulTaskNotifyTake(pdTRUE, 0);
  if (!rx_open(SPD[spd], spha, 1, total)) { rx_close(); return recf("Не запустился приём с DSO"); }
  int64_t t0 = NOW(), tm = 0;
  char *why = NULL;
  for (;;) {
    uint32_t a = head - tail;
    if (NOW() - tm > 500000) {
      tm = NOW();
      uint32_t s = (tm - t0) / 1000000, left = sec > s ? sec - s : 0, lost = X.gaps * FR_DATA / 1000 + X.dropb * FR_DATA / 1000;
      tl(0, "Прошло %u:%02u, осталось %u:%02u", UU(s / 60), UU(s % 60), UU(left / 60), UU(left % 60));
      tl(1, "Записано %u из %u МБ", UU((uint64_t)done * CH / 1000000), UU((uint64_t)total * CH / 1000000));
      tl(2, "Скорость %u КБ/с", s ? UU((uint64_t)X.n * FR_DATA * 1000 / (tm - t0)) : 0);
      tl(3, "Буфер %u, максимум %u из %u КБ", UU(X.fnow / 1024), UU(X.fmax / 1024), UU(buf / 1024));
      tl(4, "Самая долгая запись %u мс", UU(pmax / 1000));
      tl(5, "%cПотеряно %u КБ", lost ? 2 : 1, UU(lost));
      tl(6, "%cОшибок: связь %u, карта %u", X.bad || werr ? 2 : 1, UU(X.bad + X.slips), UU(werr));
      T.pct = 100ull * done / total;
      uint32_t p = X.pk / 1024; if (p > mpk[mi]) mpk[mi] = p;
      if (s / 60 != mi && s / 60 < 60) { mi = s / 60; X.pk = 0; }
    }
    if (T.stop || why) break;
    if (!a) { if (X.fin) break; if (X.dead) { why = (char *)"DSO перестал слать данные"; break; } ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)); continue; }
    if (a < 2 && !X.fin) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20)); a = head - tail; }
    uint32_t k = tail % cN, n = 1;
    bool ir = cir[k]; uint8_t *src = cq[k];
    while (n < (ir ? (uint32_t)bncN : 4) && n < a && k + n < (uint32_t)cN && cir[k + n] == ir && (ir || cq[k + n] == cq[k] + n * CH) && cno[k + n] == cno[k] + n) n++;
    if (ir) { for (uint32_t i = 0; i < n; i++) cp4(bnc + i * CH, cq[k + i], CH); src = bnc; }
    int64_t t = NOW();
    bool ok = put(s0 + cno[k] * SPC, src, n * SPC);
    uint32_t us = NOW() - t; bt += us; if (us > pmax) pmax = us; if (us > 50000) p50++; hist[us < 20000 ? 0 : us < 30000 ? 1 : us < 50000 ? 2 : us < 100000 ? 3 : 4]++;
    if (!ok) { wbad += n; if (++row > 5) why = (char *)"Карта не принимает запись"; } else row = 0;
    tail = tail + n; done += n; X.fnow = (head - tail) * CH;
  }
  uint32_t ms = (NOW() - t0) / 1000, gaps = X.gaps, bad = X.bad, slips = X.slips, drop = X.dropb, fmax = X.fmax, n = X.n, seed = X.seed, half = X.half, held = X.held;
  uint32_t made = 0, lost = 0; lk_get(MOFF(made), &made); lk_get(MOFF(lost), &lost);
  rx_close();
  last_t L = { seed, total, C.sn }; prefs.putBytes("last", &L, sizeof L);
  rep("Карта %s %u МБ, связь %u МГц, Wi-Fi %s", C.name, UU(C.mb), UU((SPD[spd] + 500000) / 1000000), wifiOn ? "включён" : "выключен");
  rep("Задано %u с, прошло %u.%u с, записано %u из %u кусков по 8 КБ", UU(sec), UU(ms / 1000), UU(ms % 1000 / 100), UU(done), UU(total));
  rep("Посылок %u, испорчено %u, добавок тактов %u", UU(n), UU(bad), UU(slips));
  rep("Потеряно посылок: в DSO %u (сам насчитал %u), в ESP %u", UU(gaps), UU(lost), UU(drop));
  rep("Буфер: максимум %u из %u КБ, больше половины %u раз, до отказа %u раз", UU(fmax / 1024), UU(buf / 1024), UU(half), UU(held));
  rep("Карта: скорость %u КБ/с, самая долгая запись %u мс, дольше 50 мс %u раз, ошибок %u, не записано %u", bt ? UU((uint64_t)done * CH * 1000 / bt) : 0, UU(pmax / 1000), UU(p50), UU(werr), UU(wbad));
  rep("Записи по длительности: до 20 мс %u, до 30 %u, до 50 %u, до 100 %u, дольше %u", UU(hist[0]), UU(hist[1]), UU(hist[2]), UU(hist[3]), UU(hist[4]));
  { char q[250]; int k = 0; for (uint32_t i = 0; i <= mi && k < 240; i++) k += snprintf(q + k, sizeof q - k, " %u", mpk[i]); rep("Буфер по минутам, КБ:%s", q); }
  if (cerr[0]) rep("%s", cerr);
  bench.p = pmax / 1000; bench.b = fmax / 1024; bench.lost = (gaps + drop) * FR_DATA / 1000;
  if (curJob == TJ_AUTO) { KEEP.lost += (gaps + drop) * FR_DATA / 1000; KEEP.buf = buf / 1024; if (fmax / 1024 > KEEP.fmax) KEEP.fmax = fmax / 1024; if (pmax / 1000 > KEEP.pmax) KEEP.pmax = pmax / 1000; }
  tl(3, "Буфер: максимум %u из %u КБ", UU(fmax / 1024), UU(buf / 1024));
  tl(1, "Записано %u из %u МБ", UU((uint64_t)done * CH / 1000000), UU((uint64_t)total * CH / 1000000));
  tl(4, "Самая долгая запись %u мс", UU(pmax / 1000));
  if (T.stop) { rep("Остановлено вручную"); return false; }
  if (why) return recf("%s", why);
  T.pct = 100;
  uint32_t kb = (gaps + drop) * FR_DATA / 1000;
  tl(5, "%cПотеряно %u КБ", kb ? 2 : 1, UU(kb));
  tl(6, "%cОшибок: связь %u, карта %u", bad || slips || werr ? 2 : 1, UU(bad + slips), UU(werr));
  if (gaps || drop || bad || wbad) return recf("Есть потери или ошибки");
  tl(8, "\1Записано без потерь"); rep("Итог: хорошо, без потерь");
  return true;
}
/* ---------- 3. проверка файла ---------- */
static bool verify(void)
{
  last_t L; uint32_t s0, bad = 0, err = 0, row = 0, first = 0;
  tclr("Проверка файла на карте"); rep_head("ПРОВЕРКА ФАЙЛА");
  tl(0, "Проверяю карту");
  if (!card_ready()) return recf("%s", card_why());
  if (prefs.getBytes("last", &L, sizeof L) != sizeof L || L.sn != C.sn) return recf("На этой карте нет моей записи");
  if (f_open(&fil, FN, FA_READ)) return recf("Файла DSOTEST.BIN на карте нет");
  s0 = file_sec(); uint64_t z = f_size(&fil); f_close(&fil);
  if (z != (uint64_t)L.total * CH) return recf("Файл другого размера, запиши заново");
  int n0; uint8_t *b = big_get(&n0);
  if (!b) return recf("Мало памяти");
  int64_t t0 = NOW(), tm = 0;
  uint32_t i = 0;
  while (i < L.total && !T.stop) {
    uint32_t n = L.total - i < (uint32_t)n0 ? L.total - i : n0;
    esp_err_t e = sdmmc_read_sectors(card, b, s0 + i * SPC, n * SPC);
    if (e) {
      err++;
      if (++row <= 3) { delay(10); if (row > 1) { sdmmc_host_t h = card->host; sdmmc_card_init(&h, card); } continue; }
      bad += n * FPC;
      if (err > 40) { big_free(); return recf("Карта не читается"); }
    } else for (uint32_t k = 0; k < n * FPC; k++) {
      const uint32_t *w = (const uint32_t *)(b + k * FR_DATA); uint32_t v = fr_first(i * FPC + k, L.seed), d = 0;
      for (int j = 0; j < FR_DATA / 4; j++) { d |= w[j] ^ v; v = FR_NEXT(v); }
      if (d) { if (!bad) first = i * FPC + k; bad++; }
    }
    row = 0; i += n;
    if ((i & 63) < 4) delay(1);
    if (NOW() - tm > 500000 || i >= L.total) {
      tm = NOW(); uint32_t s = (tm - t0) / 1000000, left = i ? (uint64_t)s * (L.total - i) / i : 0;
      tl(0, "Проверено %u из %u МБ", UU((uint64_t)i * CH / 1000000), UU((uint64_t)L.total * CH / 1000000));
      tl(1, "Осталось %u:%02u", UU(left / 60), UU(left % 60));
      tl(2, "Скорость чтения %u КБ/с", UU((uint64_t)i * CH * 1000 / (tm - t0 + 1)));
      tl(4, "%cНе совпало кусков по 2 КБ: %u", bad ? 2 : 1, UU(bad));
      tl(5, "%cОшибок чтения: %u", err ? 2 : 1, UU(err));
      T.pct = 100ull * i / L.total;
    }
  }
  big_free();
  rep("Проверено %u из %u МБ, не совпало кусков по 2 КБ %u (первый %u), ошибок чтения %u", UU((uint64_t)i * CH / 1000000), UU((uint64_t)L.total * CH / 1000000), UU(bad), UU(first), UU(err));
  if (T.stop) { rep("Остановлено вручную"); return false; }
  if (bad) return recf("Файл не совпал с тем, что послал DSO");
  tl(1, ""); tl(8, "\1Каждый байт совпал"); rep("Итог: хорошо, каждый байт совпал");
  return true;
}
/* ---------- карта ---------- */
#define NFILES 60
typedef struct { char name[64]; uint32_t kb; bool dir; } file_t;
static file_t *fl; static volatile int nfl; static char delName[70];
static void card_lines(void)
{
  uint32_t fr = card_free(), s = (uint64_t)fr * 1000000 / RATE;
  tl(0, "\1%s, %u.%u ГБ, %s", C.name[0] ? C.name : "Карта", UU(C.mb / 1000), UU(C.mb % 1000 / 100), C.fs);
  tl(1, "Свободно %u МБ", UU(fr));
  tl(3, "%cРежим %s, %u МГц", sdm ? 1 : 3, sdm ? "SD" : "SPI", UU(cKhz / 1000));
  if (s >= 3600) tl(2, "Хватит на %u ч %u мин записи", UU(s / 3600), UU(s / 60 % 60)); else tl(2, "Хватит на %u мин записи", UU(s / 60));
}
static bool job_card(bool again)
{
  tclr("Карта памяти"); tl(0, "Проверяю карту");
  bool ok = again ? card_check(SD_KHZ) : card_ready();
  if (ok) { card_lines(); rep_load(); return true; }
  tl(0, "\2%s", card_why());
  return false;
}
static bool job_speed(void)
{
  int n; uint32_t s0, total, pmax = 0; const char *e; uint8_t *b;
  tclr("Скорость карты"); rep_head("СКОРОСТЬ КАРТЫ");
  tl(0, "Проверяю карту");
  if (!card_ready()) return recf("%s", card_why());
  if (!(b = big_get(&n))) return recf("Мало памяти");
  total = 96 * 1048576 / (n * CH);
  if ((e = make_file("0:/SPEED.BIN", (uint64_t)total * n * CH, &s0))) { big_free(); return recf("%s", e); }
  for (uint32_t i = 0; i < n * CH; i++) b[i] = i * 7 + (i >> 8);
  werr = 0; cerr[0] = 0; bool ok = true; uint32_t kw = 0, kr = 0;
  for (int p = 0; p < 2 && ok && !T.stop; p++) {
    int64_t t0 = NOW();
    for (uint32_t i = 0; i < total && ok && !T.stop; i++) {
      int64_t t = NOW();
      ok = p ? !sdmmc_read_sectors(card, b, s0 + i * n * SPC, n * SPC) : put(s0 + i * n * SPC, b, n * SPC);
      uint32_t us = NOW() - t; if (!p && us > pmax) pmax = us;
      if (!(i & 31)) { uint32_t k = (uint64_t)(i + 1) * n * CH * 1000 / (NOW() - t0 + 1); (p ? kr : kw) = k; tl(p, p ? "Чтение: %u КБ/с" : "Запись: %u КБ/с", UU(k)); T.pct = (i + p * total) * 50 / total; delay(1); }
    }
  }
  big_free(); f_unlink("0:/SPEED.BIN");
  if (T.stop) return false;
  if (!ok) return recf("%s", cerr[0] ? cerr : "Карта не читается");
  T.pct = 100;
  tl(2, "Самая долгая запись %u мс", UU(pmax / 1000));
  bench.w = kw; bench.r = kr;
  bool good = kw > 1000;
  tl(4, good ? "\1Для записи с DSO подходит" : "\2Мало: нужно больше 1000 КБ/с");
  rep("Карта %s %u МБ: запись %u КБ/с, чтение %u КБ/с, самая долгая запись %u мс, ошибок %u", C.name, UU(C.mb), UU(kw), UU(kr), UU(pmax / 1000), UU(werr));
  return good;
}
static bool job_format(void)
{
  tclr("Форматирование"); tl(0, "Стираю карту. Не выключай питание"); tl(1, "Обычно меньше минуты");
  rep_head("ФОРМАТИРОВАНИЕ");
  umnt(); fmt_msg[0] = 0; pool_free();
  bool ok = fmt_do(SD_KHZ);
  if (!wifiOn) pool_alloc(false);
  rep("%s", fmt_msg); tclr("Форматирование");
  if (card_check(SD_KHZ) && ok) { card_lines(); tl(4, "\1Карта отформатирована"); rps = 0; return true; }
  tl(4, "\2%s", ok ? card_why() : fmt_msg);
  return false;
}
static bool job_dir(void)
{
  tclr("Файлы на карте"); tl(0, "Читаю список"); nfl = 0;
  if (!card_ready()) return recf("%s", card_why());
  if (!fl) fl = (file_t *)malloc(sizeof(file_t) * NFILES);
  FF_DIR *d = (FF_DIR *)malloc(sizeof(FF_DIR)); FILINFO *f = (FILINFO *)malloc(sizeof(FILINFO));
  bool ok = fl && d && f && !f_opendir(d, "0:/");
  int n = 0;
  while (ok && n < NFILES && !f_readdir(d, f) && f->fname[0]) {
    if (f->fattrib & (AM_HID | AM_SYS)) continue;
    const char *s = f->fname;
#if FF_USE_LFN
    if (strlen(s) >= sizeof fl[n].name) s = f->altname;   /* длинное имя: берём короткое */
#endif
    snprintf(fl[n].name, sizeof fl[n].name, "%s", s); fl[n].kb = (f->fsize + 1023) / 1024; fl[n].dir = f->fattrib & AM_DIR; n++;
  }
  if (ok) f_closedir(d);
  free(d); free(f); nfl = n;
  return ok || recf("Список файлов не читается");
}
static bool job_del(void)
{
  char p[80]; snprintf(p, sizeof p, "0:/%s", delName);
  tclr("Удаление"); tl(0, "Удаляю %s", delName);
  if (!card_ready()) return recf("%s", card_why());
  FRESULT x = f_unlink(p);
  if (x) return recf(x == FR_DENIED ? "Папка не пустая или файл защищён" : "Не удаляется (код %d)", x);
  return true;
}
/* ---------- автотест: выбранные тесты подряд, без кнопок ---------- */
enum { AT_WIRES, AT_SPEED, AT_REC, AT_VER, AT_N };
static const char *const atName[AT_N] = { "Провода", "Скорость карты", "Запись", "Проверка файла" };
static uint8_t atMask = 15, atReps = 1;
static bool resume;                           /* продолжаем после перезапуска ESP */
static uint32_t at_est(void)                  /* сколько примерно займёт, секунд */
{
  uint32_t t = 0;
  if (atMask & 1 << AT_WIRES) t += 35;
  if (atMask & 1 << AT_SPEED) t += 50;
  if (atMask & 1 << AT_REC) t += recSec + 8;
  if (atMask & 1 << AT_VER) t += recSec / 5 + 5;
  return t * atReps;
}
static bool autotest(void)
{
  uint32_t t0 = millis(); bool all_ok = true;
  if (!resume) { memset((void *)&KEEP, 0, sizeof KEEP); KEEP.mask = atMask; KEEP.reps = atReps; }
  esp_ota_mark_app_valid_cancel_rollback();
  tclr("Автотест"); keep_set(TJ_AUTO); mem_ready(); keep_set(TJ_AUTO);
  if (!KEEP.hdr) {
    KEEP.hdr = 1; rep_head("АВТОТЕСТ");
    rep("ESP " FW_VER ", сборка %.8s, мост DSO %u", myMd5, UU(M.ver));
    rep("План: %s%s%s%sповторов %u, запись %u мин", KEEP.mask & 1 ? "провода, " : "", KEEP.mask & 2 ? "скорость карты, " : "", KEEP.mask & 4 ? "запись, " : "", KEEP.mask & 8 ? "проверка файла, " : "", UU(KEEP.reps), UU(recSec / 60));
  }
  rep("Память: свободно %u КБ, цельный кусок %u КБ, буфер %u КБ (%u + %u)", UU(ram_free()), UU(ram_big()), UU(cN * CH / 1024), UU(cD * CH / 1024), UU((cN - cD) * CH / 1024));
  if (resume && esp_reset_reason() != ESP_RST_SW) {
    KEEP.boots++;
    int r = esp_reset_reason();
    rep("ВНИМАНИЕ: ESP перезапустилась сама, причина %s. Этот тест начинаю заново", r == ESP_RST_BROWNOUT ? "просадка питания" : r == ESP_RST_PANIC ? "сбой программы" : "зависание");
  }
  while (KEEP.rep < KEEP.reps && !T.stop && KEEP.boots < 5) {
    int k = KEEP.step;
    if (KEEP.mask >> k & 1) {
      if (KEEP.reps > 1) { snprintf(tpre, sizeof tpre, "%u/%u ", UU(KEEP.rep + 1), UU(KEEP.reps)); if (!(KEEP.mask & ((1u << k) - 1))) { rep("%s", ""); rep("--- Повтор %u из %u ---", UU(KEEP.rep + 1), UU(KEEP.reps)); } }
      bool ok = k == AT_WIRES ? wires() : k == AT_SPEED ? job_speed() : k == AT_REC ? record() : verify();
      if (T.stop) break;
      if (ok) KEEP.good[k]++; else KEEP.bad[k]++;
      if (!card) card_ready();
      rep_save();
      for (int i = 0; i < 30 && !T.stop; i++) delay(100);      /* успеть увидеть итог на экране */
    }
    KEEP.sec += (millis() - t0) / 1000; t0 = millis();
    if (++KEEP.step >= AT_N) { KEEP.step = 0; KEEP.rep++; }
    keep_set(TJ_AUTO);
  }
  tpre[0] = 0; KEEP.magic = 0;
  uint32_t done = KEEP.rep, m = (KEEP.sec + (millis() - t0) / 1000 + 30) / 60; int l = 0;
  tclr("Автотест: итог"); rep_head("АВТОТЕСТ, ИТОГ");
  tl(l++, "Повторов %u из %u, прошло %u мин", UU(done), UU(KEEP.reps), UU(m)); rep("Повторов %u из %u, прошло %u мин", UU(done), UU(KEEP.reps), UU(m));
  for (int k = 0; k < AT_N; k++) if (KEEP.mask >> k & 1) {
    uint32_t g = KEEP.good[k], n = g + KEEP.bad[k];
    if (KEEP.bad[k] || !n) all_ok = false;
    tl(l++, "%c%s: прошло %u из %u", KEEP.bad[k] || !n ? 2 : 1, atName[k], UU(g), UU(n)); rep("%s: прошло %u из %u", atName[k], UU(g), UU(n));
  }
  if (KEEP.buf) {
    tl(l++, "%cПотеряно всего %u КБ", KEEP.lost ? 2 : 1, UU(KEEP.lost)); rep("Потеряно всего %u КБ", UU(KEEP.lost));
    tl(l++, "Буфер: максимум %u из %u КБ", UU(KEEP.fmax), UU(KEEP.buf)); rep("Буфер: максимум %u из %u КБ", UU(KEEP.fmax), UU(KEEP.buf));
    tl(l++, "Самая долгая запись %u мс", UU(KEEP.pmax)); rep("Самая долгая запись %u мс", UU(KEEP.pmax));
  }
  if (KEEP.boots) { all_ok = false; rep("ESP перезапускалась сама %u раз", UU(KEEP.boots)); }
  if (T.stop) { rep("Остановлено вручную"); return false; }
  tl(8, KEEP.boots ? "\2ESP сама перезапускалась, смотри отчёт" : all_ok ? "\1Всё прошло" : "\2Есть ошибки, смотри отчёт");
  rep("Итог: %s", all_ok ? "хорошо, всё прошло" : "не прошло");
  return all_ok;
}
/* новая карта: скорость, запись 10 минут, проверка каждого байта, потом сравнение с эталоном */
static bool et_line(int l, const char *nm, uint32_t v, uint32_t et, bool more, const char *u)
{
  bool ok = more ? v * 10 >= et * 9 : v <= 75;
  tl(l, "%c%s %u %s, эталон %u", ok ? 1 : 2, nm, UU(v), u, UU(et)); rep("%s %u %s, эталон %u: %s", nm, UU(v), u, UU(et), ok ? "хорошо" : "хуже");
  return ok;
}
static bool job_new(void)
{
  uint32_t was = recSec; bool a, b = false, c = false;
  tclr("Проверка новой карты"); mem_ready();
  memset(&bench, 0, sizeof bench); recSec = 600;
  snprintf(tpre, sizeof tpre, "1/3 "); a = job_speed();
  if (!T.stop && bench.w) { snprintf(tpre, sizeof tpre, "2/3 "); b = record(); }
  if (!T.stop && b) { snprintf(tpre, sizeof tpre, "3/3 "); c = verify(); }
  recSec = was; tpre[0] = 0; f_unlink(FN);
  if (T.stop) return false;
  char why[160]; snprintf(why, sizeof why, "%s", T.ln[8]);     /* на чём остановились */
  tclr("Новая карта: итог"); rep_head("НОВАЯ КАРТА, ИТОГ");
  bool ok = a && b && c;
  if (bench.w) { ok &= et_line(0, "Запись", bench.w, ET_W, true, "КБ/с"); ok &= et_line(1, "Чтение", bench.r, ET_R, true, "КБ/с"); }
  if (bench.b) {
    ok &= et_line(2, "Долгая запись", bench.p, ET_P, false, "мс"); ok &= et_line(3, "Буфер", bench.b, ET_B, false, "КБ");
    tl(4, "%cПотеряно %u КБ, эталон 0", bench.lost ? 2 : 1, UU(bench.lost)); rep("Потеряно %u КБ", UU(bench.lost));
  }
  if (!c) tl(5, "%s", why);
  tl(8, ok ? "\1Карта подходит" : "\2Карта не подходит"); rep("Итог: %s", ok ? "хорошо, карта подходит" : "карта не подходит");
  return ok;
}
#include "rec.h"
static void au_save(void) { prefs.putInt("ak", aKind); prefs.putInt("ap", aPau); prefs.putInt("at", aTmo); prefs.putInt("ah", aHi); prefs.putInt("al", aLo); }
static void tst_loop(void *)
{
  for (;;) {
    while (!T.job) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    int j = T.job; T.job = TJ_NONE; curJob = j;
    bool ok = false;
    if (fresh) {                              /* после перезапуска дождаться, пока DSO ответит */
      uint32_t v = 0;
      for (int i = 0; i < 150 && !(lk_get(MOFF(magic), &v) && v == MOST_MAGIC && lk_get(MOFF(ver), &v) && !(v & MV_SCOPE)); i++) delay(100);
      delay(300); lk_poll();
    }
    switch (j) {
      case TJ_WIRES:  ok = wires(); break;
      case TJ_REC:    ok = record(); break;
      case TJ_VER:    ok = verify(); break;
      case TJ_AUTO:   ok = autotest(); break;
      case TJ_CARD:   ok = job_card(false); break;
      case TJ_SPEED:  ok = job_speed(); break;
      case TJ_FORMAT: ok = job_format(); break;
      case TJ_DIR:    ok = job_dir(); break;
      case TJ_DEL:    ok = job_del(); break;
      case TJ_DSO:    ok = rec_real(); break;
      case TJ_LIST:   ok = job_list(); break;
      case TJ_OPEN:   ok = job_open(); break;
      case TJ_NEW:    ok = job_new(); break;
    }
    if (T.stop) tl(8, "\3Остановлено");
    rep_save();
    fresh = resume = false; KEEP.magic = 0; tpre[0] = 0; if (wifiBack) { wifiBack = false; wifiWant = true; }
    T.ok = T.stop ? 3 : ok ? 1 : 2;
    if (auDirty) { auDirty = false; au_save(); }       /* во время записи память программ трогать нельзя: замеры потеряются */
    T.run = 0;
  }
}
static bool tst_start(int j)
{
  if (T.run || busy) return false;
  T.stop = 0; T.ok = 0; T.kind = j; T.run = 1; tclr(""); T.job = j;
  xTaskNotifyGive(tstTask);
  return true;
}
static void tst_init(void)
{
  spd = prefs.getInt("spd", -1); spha = prefs.getInt("pha", 0);
  if (spd >= NSPD) spd = -1;
  if (prefs.getBytes("tpin", tpin, 3) != 3) { tpin[0] = 5; tpin[1] = 18; tpin[2] = 19; spd = -1; }
  recSec = prefs.getInt("sec", 600);
  recMode = prefs.getInt("rmode", 0) % 3; recDur = prefs.getInt("rdur", 0) & 3;
  aKind = prefs.getInt("ak", 0) % 5; aPau = prefs.getInt("ap", 1) % 5; aTmo = prefs.getInt("at", 2) % 7;
  aHi = prefs.getInt("ah", 15000); aLo = prefs.getInt("al", 9000);
  if (prefs.getBytes("cal", &K, sizeof K) != sizeof K) memset(&K, 0, sizeof K);
  atMask = prefs.getInt("am", 15); atReps = prefs.getInt("ar", 1);
  int r = esp_reset_reason();
  bool live = KEEP.magic == RTMAGIC && KEEP.chk == (KEEP.job ^ KEEP.sec_ ^ KEEP.rep << 8 ^ KEEP.step << 16 ^ 0x5A17C0DEu);
  bool self = r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
  if (live && ((r == ESP_RST_SW && (KEEP.job == TJ_REC || KEEP.job == TJ_DSO || KEEP.job == TJ_NEW || KEEP.job == TJ_AUTO)) || (self && KEEP.job == TJ_AUTO))) {
    recSec = KEEP.sec_; wifiBack = KEEP.wifi; fresh = true; resume = KEEP.job == TJ_AUTO; tclr("Продолжаю"); T.kind = KEEP.job; T.run = 1; T.job = KEEP.job;
  } else KEEP.magic = 0;
  xTaskCreatePinnedToCore(tst_loop, "test", 8192, NULL, 4, &tstTask, 1);
}
