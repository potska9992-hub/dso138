/*
  Тест карты памяти для самописца DSO138. ESP32 DevKit (30 ножек).
  Arduino IDE: плата "ESP32 Dev Module" (или "DOIT ESP32 DEVKIT V1"), остальное по умолчанию.
  После прошивки: сеть DSO-KARTA, пароль 12345678, страница http://192.168.4.1

  Контакты карты: 1-D26  2-D13  3-GND  4-3V3  5-D14  6-GND  7-D27
  Тест пишет один файл DSOTEST.BIN и потом удаляет его. Остальные файлы не трогает.
  Форматирование стирает всю карту, только по кнопке и после подтверждения.
*/
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ff.h"
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define G(n) ((gpio_num_t)(n))
#define PIN_CS   26   /* контакт 1 */
#define PIN_MOSI 13   /* контакт 2 */
#define PIN_CLK  14   /* контакт 5 */
#define PIN_MISO 27   /* контакт 7 */
#define PIN_LED  2
#define PIN_BTN  0
#define RATE     857143u      /* поток от DSO138, байт/с */
#define CH       8192u        /* кусок буфера */
#define NH       300          /* точек на графике */
#define MAGIC    0x4B415233u

enum { PH_IDLE, PH_PROBE, PH_PREP, PH_WRITE, PH_VERIFY, PH_CLEAN, PH_FORMAT };
enum { RS_NONE, RS_RUN, RS_DONE, RS_STOP, RS_FAIL, RS_RESET };
enum { SL_WIFI, SL_NOWIFI, SL_MAX, SL_N };

typedef struct {                /* итог одного теста */
    uint8_t  state, wifi, verify, rst;
    uint32_t khz, dur, bin_ms;  /* частота, длительность с, шаг графика */
    uint32_t ms;                /* прошло */
    uint32_t total, done;       /* куски */
    uint32_t avg, vmin, now;    /* скорость карты, КБ/с */
    uint32_t pmax, p50, p100, p200;   /* запись одного блока, мс*10 и счётчики */
    uint32_t buf, fnow, fmax;   /* буфер, байт */
    uint32_t lost, nlost;       /* потеряно байт, раз */
    uint32_t werr, wbad;        /* ошибок записи, не записано блоков */
    uint32_t vdone, vbad, verr, rspd;
    uint32_t nh;
    char     err[160];
    char     name[8];           /* какая карта была */
    uint32_t mb;
    uint16_t hf[NH], hp[NH], hs[NH];  /* буфер %*10, пауза мс, скорость КБ/с */
} res_t;

typedef struct { uint8_t slot, wifi, verify, fmt; uint32_t khz, dur; } req_t;

typedef struct {
    uint32_t magic;
    uint8_t  pending;           /* тест без Wi-Fi после перезапуска */
    req_t    req;
    res_t    r[SL_N];
} keep_t;
__NOINIT_ATTR keep_t K;

#define NSTEP 6
typedef struct { uint8_t st; char t[150]; } step_t;   /* 0 не дошли, 1 ок, 2 ошибка, 3 замечание */
typedef struct {
    step_t   s[NSTEP];
    bool     ok;
    char     name[8], fs[8];
    uint8_t  mid;
    uint32_t mb, freemb, clk;   /* clk: размер кластера, КБ */
} card_t;
card_t C;
volatile uint8_t phase, cur;
volatile bool stop_req;

bool probe_lines(void);                 /* проверка проводов и ответа карты */
bool card_check(uint32_t khz);          /* полная проверка: провода, карта, FAT */
void run_test(const req_t *q);
#define STEP(i, st_, ...) do { C.s[i].st = st_; snprintf(C.s[i].t, sizeof C.s[i].t, __VA_ARGS__); } while (0)
/* Проверка проводов и карты по шагам: медленно, ножками, без драйвера.
   Нужна, чтобы было видно, на чём именно всё остановилось. */

static const gpio_num_t pin[4] = { G(PIN_CS), G(PIN_MOSI), G(PIN_CLK), G(PIN_MISO) };
static const char *nm[4] = { "1 (D26)", "2 (D13)", "5 (D14)", "7 (D27)" };
#define HALF 3   /* мкс на полтакта */

static uint8_t xfer(uint8_t v)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        gpio_set_level(G(PIN_MOSI), v >> 7); v <<= 1;
        esp_rom_delay_us(HALF); gpio_set_level(G(PIN_CLK), 1);
        r = r << 1 | gpio_get_level(G(PIN_MISO));
        esp_rom_delay_us(HALF); gpio_set_level(G(PIN_CLK), 0);
    }
    return r;
}
static uint8_t crc7(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) { uint8_t d = *p++; for (int i = 0; i < 8; i++) { c <<= 1; if ((d ^ c) & 0x80) c ^= 9; d <<= 1; } }
    return c << 1 | 1;
}
static uint8_t cmd(uint8_t c, uint32_t a, uint8_t *ex, int n)
{
    uint8_t b[6] = { (uint8_t)(0x40 | c), (uint8_t)(a >> 24), (uint8_t)(a >> 16), (uint8_t)(a >> 8), (uint8_t)a, 0 }, r = 0xFF;
    b[5] = crc7(b, 5);
    xfer(0xFF); gpio_set_level(G(PIN_CS), 0); xfer(0xFF);
    for (int i = 0; i < 6; i++) xfer(b[i]);
    for (int i = 0; i < 10 && ((r = xfer(0xFF)) & 0x80); i++) ;
    for (int i = 0; i < n; i++) ex[i] = xfer(0xFF);
    gpio_set_level(G(PIN_CS), 1); xfer(0xFF);
    return r;
}
static void in_up(gpio_num_t p)
{
    gpio_reset_pin(p); gpio_set_direction(p, GPIO_MODE_INPUT); gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);
}

bool probe_lines(void)
{
    uint8_t ex[4], r = 0xFF;
    /* 0: замыкания */
    for (int i = 0; i < 4; i++) in_up(pin[i]);
    vTaskDelay(pdMS_TO_TICKS(3));
    STEP(0, 1, "Замыканий не видно");
    int low = -1;
    for (int i = 0; i < 4; i++) if (!gpio_get_level(pin[i])) low = i;
    if (low >= 0) STEP(0, 3, "Контакт %s прижат к земле: проверь замыкание", nm[low]);
    else for (int i = 0; i < 3; i++) {
        gpio_set_level(pin[i], 0); gpio_set_direction(pin[i], GPIO_MODE_OUTPUT);
        esp_rom_delay_us(50);
        for (int j = i + 1; j < 4; j++)
            if (!(i == 0 && j == 3) && !gpio_get_level(pin[j]))
                STEP(0, 3, "Похоже, контакты %s и %s замкнуты между собой", nm[i], nm[j]);
        in_up(pin[i]); esp_rom_delay_us(50);
    }
    /* рабочие направления */
    gpio_set_level(G(PIN_CS), 1); gpio_set_direction(G(PIN_CS), GPIO_MODE_OUTPUT);
    gpio_set_level(G(PIN_MOSI), 1); gpio_set_direction(G(PIN_MOSI), GPIO_MODE_OUTPUT);
    gpio_set_level(G(PIN_CLK), 0); gpio_set_direction(G(PIN_CLK), GPIO_MODE_OUTPUT);
    vTaskDelay(pdMS_TO_TICKS(5));
    /* 1: такты вхолостую и сброс */
    int zeros = 0;
    for (int k = 0; k < 10 && r != 1; k++) {
        for (int i = 0; i < 20; i++) xfer(0xFF);
        r = cmd(0, 0, NULL, 0);
        if (r == 0) zeros++;
        if (r != 1) vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (r != 1) {
        if (r == 0xFF) STEP(1, 2, "Карта молчит. Проверь: вставлена ли, 3.3 В на контакте 4, землю на 3, провода 1, 2, 5, 7");
        else if (zeros) STEP(1, 2, "На контакте 7 всё время 0: замыкание на землю или карта зависла. Выдерни USB на 3 секунды");
        else STEP(1, 2, "Ответ с мусором (0x%02X): плохой контакт или помехи, проверь землю и провод 5", r);
        return false;
    }
    STEP(1, 1, "Сброс принят, карта в режиме SPI");
    /* 2: питание */
    bool v2 = false;
    r = cmd(8, 0x1AA, ex, 4);
    if (r == 1) {
        v2 = true;
        if (ex[3] != 0xAA || (ex[2] & 15) != 1) {
            STEP(2, 2, "Карта вернула не то, что послали (%02X %02X): помехи на проводах", ex[2], ex[3]);
            return false;
        }
        STEP(2, 1, "Питание 3.3 В подходит, связь без искажений");
    } else if (r & 4) STEP(2, 1, "Карта старого образца (до 2 ГБ)");
    else { STEP(2, 2, "Непонятный ответ 0x%02X: плохой контакт", r); return false; }
    /* 3: запуск */
    int64_t t0 = esp_timer_get_time();
    do { cmd(55, 0, NULL, 0); r = cmd(41, v2 ? 0x40000000 : 0, NULL, 0); if (r) vTaskDelay(pdMS_TO_TICKS(10)); }
    while (r && esp_timer_get_time() - t0 < 2000000);
    int ms = (esp_timer_get_time() - t0) / 1000;
    if (r) { STEP(3, 2, "Карта не готова за 2 секунды (0x%02X): похоже на слабое питание, добавь 10 мкФ между 4 и 3", r); return false; }
    STEP(3, 1, "Карта готова через %d мс", ms);
    return true;
}
/* Тест карты: поток как от DSO138 через кольцевой буфер прямо на сектора
   заранее подготовленного непрерывного файла. */

#define FN "0:/DSOTEST.BIN"
#define SPC (CH / 512)
#define MAXN 48
#define now() esp_timer_get_time()

static sdmmc_card_t *card;
static bool bus;


static void umnt(void)
{
    if (card) { esp_vfs_fat_sdcard_unmount("/sd", card); card = NULL; }
    if (bus) { spi_bus_free(SPI2_HOST); bus = false; }
}
static esp_err_t mnt(uint32_t khz)
{
    spi_bus_config_t b;
    memset(&b, 0, sizeof b);
    b.mosi_io_num = PIN_MOSI; b.miso_io_num = PIN_MISO; b.sclk_io_num = PIN_CLK;
    b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 4096;
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO);
    if (e) return e;
    bus = true;
    sdmmc_host_t h = SDSPI_HOST_DEFAULT();
    h.slot = SPI2_HOST; h.max_freq_khz = khz;
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
    d.host_id = SPI2_HOST; d.gpio_cs = G(PIN_CS);
    esp_vfs_fat_mount_config_t m;
    memset(&m, 0, sizeof m);              /* сама карта никогда не форматируется */
    m.max_files = 2;
    gpio_pullup_en(G(PIN_MISO)); gpio_pullup_en(G(PIN_CS)); gpio_pullup_en(G(PIN_MOSI));
    e = esp_vfs_fat_sdspi_mount("/sd", &h, &d, &m, &card);
    if (e) { card = NULL; umnt(); }
    gpio_pullup_en(G(PIN_MISO));
    return e;
}
bool card_check(uint32_t khz)
{
    uint8_t old = phase;
    phase = PH_PROBE;
    umnt();
    memset(&C, 0, sizeof C);
    bool ok = false;
    if (probe_lines()) {
        esp_err_t e = mnt(khz);
        if (e == ESP_FAIL) {
            STEP(4, 1, "Карта отвечает на %u МГц", (unsigned)(khz / 1000));
            STEP(5, 2, "Файловая система не читается: нужна FAT32 (не exFAT и не NTFS)");
        } else if (e) {
            STEP(4, 2, "На %u МГц связь срывается (%s). Попробуй частоту ниже или короче провода",
                 (unsigned)(khz / 1000), esp_err_to_name(e));
        } else {
            memcpy(C.name, card->cid.name, 7); C.name[7] = 0;
            for (char *p = C.name; *p; p++) if (*p < 32 || *p > 126 || *p == '"' || *p == '\\') *p = '?';
            C.mid = card->cid.mfg_id;
            C.mb = (uint64_t)card->csd.capacity * card->csd.sector_size / 1000000;
            STEP(4, 1, "Карта работает на %u МГц", (unsigned)(khz / 1000));
            FATFS *fs; DWORD fr;
            FRESULT x = f_getfree("0:", &fr, &fs);
            if (x) STEP(5, 2, "Не читается таблица файлов (код %d)", x);
            else {
                snprintf(C.fs, sizeof C.fs, "%s", fs->fs_type == FS_FAT32 ? "FAT32" : fs->fs_type == FS_FAT16 ? "FAT16" : "FAT12");
                C.clk = fs->csize / 2;
                C.freemb = (uint64_t)fr * fs->csize * 512 / 1000000;
                STEP(5, 1, "%s, свободно %u МБ", C.fs, (unsigned)C.freemb);
                ok = C.ok = true;
            }
        }
    }
    phase = old;
    return ok;
}

/* ---------- форматирование в FAT32, данные выровнены по 4 МБ ---------- */
static uint8_t fmt_st;             /* 0 не было, 1 готово, 2 ошибка */
static char fmt_msg[160];
static bool fmt_do(uint32_t khz)
{
    static sdmmc_card_t fc;
    sdspi_dev_handle_t dev;
    BYTE drv = 0xFF;
    bool good = false;
    spi_bus_config_t b;
    memset(&b, 0, sizeof b);
    b.mosi_io_num = PIN_MOSI; b.miso_io_num = PIN_MISO; b.sclk_io_num = PIN_CLK;
    b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 4096;
    if (spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO)) { snprintf(fmt_msg, sizeof fmt_msg, "Не запустилась связь с картой"); return false; }
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
    d.host_id = SPI2_HOST; d.gpio_cs = G(PIN_CS);
    sdmmc_host_t h = SDSPI_HOST_DEFAULT();
    h.max_freq_khz = khz;
    sdspi_host_init();
    esp_err_t e = sdspi_host_init_device(&d, &dev);
    if (!e) {
        h.slot = dev;
        gpio_pullup_en(G(PIN_MISO)); gpio_pullup_en(G(PIN_CS)); gpio_pullup_en(G(PIN_MOSI));
        e = sdmmc_card_init(&h, &fc);
        if (!e) e = ff_diskio_get_drive(&drv);
        const UINT wn = 16384;
        void *w = e ? NULL : heap_caps_malloc(wn, MALLOC_CAP_DMA);
        if (e) snprintf(fmt_msg, sizeof fmt_msg, "Карта не отвечает (%s), ничего не стёрто", esp_err_to_name(e));
        else if (!w) snprintf(fmt_msg, sizeof fmt_msg, "Не хватило памяти, ничего не стёрто");
        else {
            ff_diskio_register_sdmmc(drv, &fc);
            char path[4] = { (char)('0' + drv), ':', 0, 0 };
            uint32_t mb = (uint64_t)fc.csd.capacity * fc.csd.sector_size / 1000000;
            uint32_t au = mb > 3000 ? 32768 : mb > 1500 ? 16384 : mb > 700 ? 8192 : mb > 300 ? 4096 : 512;
#if FF_DEFINED == 86604                 /* старая библиотека (Arduino ESP32 2.x) */
            FRESULT x = f_mkfs(path, FM_FAT32, au, w, wn);
#else
            MKFS_PARM m;
            memset(&m, 0, sizeof m);
            m.fmt = FM_FAT32; m.n_fat = 2; m.align = 8192; m.au_size = au;
            FRESULT x = f_mkfs(path, &m, w, wn);
#endif
            good = x == FR_OK;
            if (good) snprintf(fmt_msg, sizeof fmt_msg, "Карта отформатирована: FAT32, кластер %u КБ", (unsigned)(au / 1024));
            else snprintf(fmt_msg, sizeof fmt_msg, "Форматирование не удалось (код %d). Попробуй ещё раз или частоту ниже", x);
            ff_diskio_unregister(drv);
        }
        if (w) free(w);
        sdspi_host_remove_device(dev);
    } else snprintf(fmt_msg, sizeof fmt_msg, "Не запустилась связь с картой (%s)", esp_err_to_name(e));
    sdspi_host_deinit();
    spi_bus_free(SPI2_HOST);
    return good;
}
static void run_format(uint32_t khz)
{
    fmt_st = 0;
    umnt();
    phase = PH_FORMAT;
    bool good = fmt_do(khz);
    fmt_st = good ? 1 : 2;
    card_check(khz);
    phase = PH_IDLE;
}

/* ---------- буфер ---------- */
static uint8_t *q[MAXN], *base[MAXN];
static int N, nbase;
static void pool_free(void) { while (nbase) free(base[--nbase]); N = 0; }
static void pool_alloc(uint32_t reserve)
{
    pool_free();
    for (uint32_t sz = CH * 4; sz >= CH; sz /= 2)
        while (N + sz / CH <= MAXN && heap_caps_get_free_size(MALLOC_CAP_DMA) > reserve + sz) {
            uint8_t *p = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_DMA);
            if (!p) break;
            base[nbase++] = p;
            for (uint32_t o = 0; o < sz; o += CH) q[N++] = p + o;
        }
}

static uint32_t seed;
static inline uint32_t pat(uint32_t n) { return (n + 1) * 2654435761u ^ seed; }
static IRAM_ATTR void fillb(uint8_t *b, uint32_t n)
{
    uint32_t v = pat(n), *w = (uint32_t *)b;
    for (uint32_t i = 0; i < CH / 4; i++) { w[i] = v; v = v * 1664525u + 1013904223u; }
}
static IRAM_ATTR bool same(const uint8_t *b, uint32_t n)
{
    uint32_t v = pat(n); const uint32_t *w = (const uint32_t *)b;
    for (uint32_t i = 0; i < CH / 4; i++) { if (w[i] != v) return false; v = v * 1664525u + 1013904223u; }
    return true;
}

/* ---------- источник: ведёт себя как DSO, никого не ждёт ---------- */
static volatile uint32_t head, tail, binfill;
static volatile bool prun;
static TaskHandle_t writer;
static res_t *R;
static int64_t t0;

static void producer(void *a)
{
    uint64_t made = 0, end = (uint64_t)R->total * CH;
    bool gap = false;
    while (made < end && !stop_req) {
        vTaskDelay(1);
        uint64_t due = (uint64_t)(now() - t0) * RATE / 1000000;
        if (due > end) due = end;
        while (made + CH <= due) {
            if (head - tail < (uint32_t)N - 1) { fillb(q[head % N], head); head = head + 1; gap = false; xTaskNotifyGive(writer); }
            else { R->lost += CH; if (!gap) R->nlost++; gap = true; }
            made += CH;
            uint32_t f = (head - tail) * CH;
            R->fnow = f;
            if (f > R->fmax) R->fmax = f;
            if (f > binfill) binfill = f;
        }
    }
    prun = false;
    xTaskNotifyGive(writer);
    vTaskDelete(NULL);
}

/* ---------- запись одного куска, с повтором ---------- */
static bool put(uint32_t sec, uint8_t *b, uint32_t n)
{
    for (int k = 0; k < 4; k++) {
        esp_err_t e = sdmmc_write_sectors(card, b, sec, n);
        if (!e) return true;
        R->werr++;
        if (!R->err[0]) snprintf(R->err, sizeof R->err, "Ошибка записи: %s",
            e == ESP_ERR_INVALID_CRC ? "данные исказились на проводах" :
            e == ESP_ERR_TIMEOUT ? "карта не ответила вовремя" : esp_err_to_name(e));
        vTaskDelay(pdMS_TO_TICKS(5));
        if (k) { sdmmc_host_t h = card->host; sdmmc_card_init(&h, card); }
    }
    return false;
}

static uint64_t bb, bt, tb, tt;   /* байты и время: за шаг графика и всего */
static uint32_t bp;
static void bin_close(bool last)
{
    uint32_t ms = (now() - t0) / 1000;
    R->ms = ms;
    uint32_t want = last ? ms / R->bin_ms + 1 : ms / R->bin_ms;
    if (want > NH) want = NH;
    if (R->nh >= want) return;
    uint32_t sp = bt ? bb * 1000 / bt : 0;                 /* КБ/с */
    if (sp > 65535) sp = 65535;
    if (sp && !last) { R->now = sp; if (!R->vmin || sp < R->vmin) R->vmin = sp; }
    uint32_t f = R->buf ? (uint64_t)binfill * 1000 / R->buf : 0, p = bp / 10;
    while (R->nh < want) {
        int i = R->nh;
        R->hf[i] = f; R->hp[i] = p > 65535 ? 65535 : p; R->hs[i] = sp;
        R->nh = i + 1;
    }
    binfill = 0; bb = bt = 0; bp = 0;
}
static void account(uint32_t bytes, int64_t us)
{
    uint32_t p = us / 100;
    if (p > R->pmax) R->pmax = p;
    if (p > bp) bp = p;
    if (p > 500) R->p50++;
    if (p > 1000) R->p100++;
    if (p > 2000) R->p200++;
    bb += bytes; bt += us; tb += bytes; tt += us;
    if (tt) R->avg = tb * 1000 / tt;
}
#define FAILK(...) do { if (!R->err[0]) snprintf(R->err, sizeof R->err, __VA_ARGS__); return false; } while (0)
#define FAIL(...) do { snprintf(R->err, sizeof R->err, __VA_ARGS__); return false; } while (0)

static FIL fil;
static bool made;
/* непрерывный файл нужного размера */
static FRESULT reserve_file(uint64_t need)
{
#if FF_USE_EXPAND
    return f_expand(&fil, need, 1);
#else
    FRESULT x = f_lseek(&fil, need);
    if (x) return x;
    if (f_tell(&fil) != need) return FR_DENIED;
    x = f_sync(&fil);
    if (x) return x;
    FATFS *fs = fil.obj.fs;
    if (fs->fs_type != FS_FAT32) return FR_NO_FILESYSTEM;
    uint32_t *b = (uint32_t *)heap_caps_malloc(512, MALLOC_CAP_DMA), c = fil.obj.sclust, have = 0xFFFFFFFF;
    if (!b) return FR_NOT_ENOUGH_CORE;
    for (uint32_t n = (need + fs->csize * 512 - 1) / (fs->csize * 512); n > 1 && !x; n--, c++) {
        uint32_t s = fs->fatbase + c / 128;
        if (s != have) { if (sdmmc_read_sectors(card, b, s, 1)) x = FR_DISK_ERR; have = s; }
        if (!x && (b[c % 128] & 0x0FFFFFFF) != c + 1) x = FR_DENIED;
    }
    free(b);
    return x;
#endif
}

/* true: дошли до конца или нажали стоп, false: сбой, причина в R->err */
static bool body(const req_t *rq)
{
        cur = rq->slot;
    R = &K.r[cur];
    memset(R, 0, sizeof *R);
    R->state = RS_RUN; R->wifi = rq->wifi; R->verify = rq->verify; R->khz = rq->khz; R->dur = rq->dur;
    R->bin_ms = rq->dur * 1000 / NH; if (R->bin_ms < 1000) R->bin_ms = 1000;
    bool maxm = cur == SL_MAX;
    made = false;
    stop_req = false; bb = bt = tb = tt = 0; bp = 0; binfill = 0;

    if (!card_check(rq->khz)) FAIL("Карта не готова, смотри шаги проверки");
    memcpy(R->name, C.name, 8); R->mb = C.mb;
    phase = PH_PREP;
    f_unlink(FN);                                          /* остаток прошлого теста */
    FATFS *fs; DWORD fr;
    FRESULT x = f_getfree("0:", &fr, &fs);
    if (x) FAIL("Таблица файлов не читается (код %d)", x);
    /* максимум скорости заранее не известен: место берём с запасом 2.4 МБ/с */
    uint64_t need = (uint64_t)rq->dur * (maxm ? 2400000u : RATE);
    R->total = need / CH;
    need = (uint64_t)R->total * CH;
    uint64_t fre = (uint64_t)fr * fs->csize * 512;
    if (fre < need + 4000000) FAIL("Мало места: нужно %u МБ, свободно %u МБ", (unsigned)(need / 1000000), (unsigned)(fre / 1000000));
    x = f_open(&fil, FN, FA_WRITE | FA_CREATE_ALWAYS);
    if (x) FAIL("Файл не создаётся (код %d)", x);
    made = true;
    x = reserve_file(need);
    uint32_t s0 = 0;
    if (!x) { fs = fil.obj.fs; s0 = fs->database + (fil.obj.sclust - 2) * fs->csize; }
    FRESULT y = f_close(&fil);
    if (x == FR_DENIED) FAIL("Нет сплошного свободного куска %u МБ: удали с карты лишние файлы", (unsigned)(need / 1000000));
    if (x || y) FAIL("Место под файл не выделилось (код %d)", x ? x : y);
    if (stop_req) return true;

    pool_alloc(rq->wifi ? 40000 : 20000);
    if (N < 4 || q[3] != q[0] + 3 * CH) FAIL("Не хватило памяти под буфер");
    R->buf = (N - 1) * CH;
    seed = esp_random();
    head = 0; tail = 0;
    writer = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0);
    phase = PH_WRITE;
    t0 = now();
    uint32_t badrow = 0;
    if (maxm) {
        while (R->done + 4 <= R->total && !stop_req && now() - t0 < rq->dur * 1000000LL) {
            for (int i = 0; i < 4; i++) fillb(q[i], R->done + i);
            int64_t t = now();
            bool ok = put(s0 + R->done * SPC, q[0], 4 * SPC);
            account(4 * CH, now() - t);
            if (!ok) { R->wbad += 4; if (++badrow > 5) FAILK("Запись не идёт: %u ошибок подряд", (unsigned)badrow); } else badrow = 0;
            R->done += 4;
            bin_close(false);
            if ((R->done & 63) == 0) vTaskDelay(1);
        }
        R->total = R->done;
    } else {
        prun = true;
        if (xTaskCreatePinnedToCore(producer, "src", 3072, NULL, 18, NULL, 1) != pdPASS) { prun = false; FAIL("Не хватило памяти под задачу"); }
        for (;;) {
            uint32_t a = head - tail;
            if (a < 2 && prun) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)); bin_close(false); continue; }
            a = head - tail;
            if (!a) break;
            uint32_t k = tail % N, n = 1;
            while (n < 4 && n < a && k + n < (uint32_t)N && q[k + n] == q[k] + n * CH) n++;
            int64_t t = now();
            bool ok = put(s0 + tail * SPC, q[k], n * SPC);
            account(n * CH, now() - t);
            if (!ok) R->wbad += n;
            badrow = ok ? 0 : badrow + 1;
            tail = tail + n; R->done = tail;
            bin_close(false);
            if (badrow > 5) { stop_req = true; while (prun) vTaskDelay(2); FAILK("Запись не идёт: %u ошибок подряд", (unsigned)badrow); }
        }
        R->fnow = 0;
    }
    R->ms = (now() - t0) / 1000;
    if (bt) bin_close(true);
    bool halted = stop_req;

    if (rq->verify && R->done && !halted) {
        phase = PH_VERIFY;
        uint64_t rt = 0;
        uint32_t row = 0;
        for (uint32_t i = 0; i < R->done && !stop_req; ) {
            uint32_t n = 1;
            while (n < 4 && i + n < R->done && n < (uint32_t)N && q[n] == q[0] + n * CH) n++;
            int64_t t = now();
            esp_err_t e = sdmmc_read_sectors(card, q[0], s0 + i * SPC, n * SPC);
            rt += now() - t;
            if (e) {
                R->verr++; row++;
                if (!R->err[0]) snprintf(R->err, sizeof R->err, "Ошибка чтения: %s", esp_err_to_name(e));
                if (row <= 3) { vTaskDelay(pdMS_TO_TICKS(10)); if (row > 1) { sdmmc_host_t h = card->host; sdmmc_card_init(&h, card); } continue; }
                R->vbad += n;
                if (R->verr > 40) FAILK("Чтение не идёт: %u ошибок", (unsigned)R->verr);
            } else for (uint32_t j = 0; j < n; j++) if (!same(q[j], i + j)) R->vbad++;
            row = 0;
            i += n; R->vdone = i;
            if (rt) R->rspd = (uint64_t)i * CH * 1000 / rt;
            if ((i & 63) < 4) vTaskDelay(1);
        }
    }
    return true;
}
void run_test(const req_t *rq)
{
    bool good = body(rq);
    pool_free();
    phase = PH_CLEAN;
    if (made && card) f_unlink(FN);
    umnt();
    R->state = !good ? RS_FAIL : stop_req ? RS_STOP : RS_DONE;
    phase = PH_IDLE;
}

static const char index_html[] =
  "<!DOCTYPE html><html lang=\"ru\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">\n"
  "<title>Тест карты</title><style>\n"
  "*{box-sizing:border-box}body{margin:0;background:#10151b;color:#e8edf2;font:16px/1.4 system-ui,sans-serif;padding:12px;max-width:640px;margin:auto}\n"
  "\n"
  "h1{font-size:21px;margin:4px 0 12px}h2{font-size:17px;margin:0 0 8px}.b{background:#1a222b;border-radius:12px;padding:14px;margin-bottom:12px}\n"
  ".s{display:flex;gap:8px;margin:5px 0;color:#b9c4ce}.s b{width:20px;flex:none;text-align:center}.g{color:#4cd07d}.r{color:#ff6b6b}.y{color:#ffc24d}.m{color:#93a1ae;font-size:14px}\n"
  "button{font:inherit;font-weight:600;border:0;border-radius:10px;padding:13px;width:100%;background:#2f7df6;color:#fff;margin-top:8px}\n"
  "button.q{background:#2b3641}button.x{background:#c93c3c}button:disabled{opacity:.4}\n"
  "select{font:inherit;background:#10151b;color:inherit;border:1px solid #3a4753;border-radius:8px;padding:9px;width:100%}\n"
  "label{display:block;margin:9px 0 4px;color:#b9c4ce}.c{display:flex;gap:9px;align-items:center}.c input{width:22px;height:22px}\n"
  ".k{display:grid;grid-template-columns:1fr 1fr;gap:8px}.k div{background:#10151b;border-radius:9px;padding:9px}.k span{display:block;color:#93a1ae;font-size:13px}.k b{font-size:19px}\n"
  ".p{height:14px;background:#10151b;border-radius:7px;overflow:hidden;margin:8px 0}.p i{display:block;height:100%;background:#2f7df6}\n"
  "canvas{width:100%;height:110px;display:block;background:#10151b;border-radius:8px;margin:4px 0 10px}\n"
  "table{width:100%;border-collapse:collapse;font-size:14px}td,th{padding:6px 4px;border-bottom:1px solid #2b3641;text-align:right}td:first-child{text-align:left;color:#b9c4ce}\n"
  "#empty{color:#93a1ae}.cp{display:flex;justify-content:space-between}#net{display:none;background:#5a4210;border-radius:10px;padding:11px;margin-bottom:12px}@media(min-width:900px){body{max-width:1240px;padding:22px}#w{display:grid;grid-template-columns:400px 1fr;gap:16px;align-items:start}h1{font-size:25px}.k{grid-template-columns:repeat(4,1fr)}canvas{height:150px}#empty{display:block}table{font-size:16px}button{cursor:pointer}button:hover{filter:brightness(1.12)}}</style></head><body>\n"
  "<h1>Тест карты для DSO138</h1><div id=\"net\"></div>\n"
  "<div id=\"w\"><div>\n"
  "<div class=\"b\"><h2>Карта</h2><div id=\"ci\"></div><div id=\"st\"></div><button class=\"q\" id=\"bc\">Проверить карту снова</button><button class=\"q\" id=\"fm\">Форматировать карту</button><div id=\"fr\" style=\"margin-top:8px\"></div></div>\n"
  "<div class=\"b\" id=\"set\"><h2>Тест</h2>\n"
  "<label>Что проверяем</label><select id=\"slot\"><option value=\"0\">Поток 0,86 МБ/с, Wi-Fi включён</option><option value=\"1\">Поток 0,86 МБ/с, без Wi-Fi</option><option value=\"2\">Предел скорости карты</option></select>\n"
  "<label>Время записи</label><select id=\"dur\"><option value=\"60\">1 минута (51 МБ)</option><option value=\"180\">3 минуты (154 МБ)</option><option value=\"600\">10 минут (514 МБ)</option></select>\n"
  "<label>Частота связи с картой</label><select id=\"mhz\"><option value=\"20\">20 МГц</option><option value=\"10\">10 МГц</option><option value=\"4\">4 МГц</option></select>\n"
  "<label class=\"c\"><input type=\"checkbox\" id=\"ver\" checked>Потом прочитать и сверить всё записанное</label>\n"
  "<div class=\"m\" id=\"hint\"></div><button id=\"go\">Старт</button></div>\n"
  "<div class=\"b\" id=\"run\" style=\"display:none\"><h2 id=\"ph\"></h2><div class=\"p\"><i id=\"bar\"></i></div><div id=\"tm\" class=\"m\"></div><button class=\"x\" id=\"stop\">Стоп</button></div>\n"
  "</div><div>\n"
  "<div class=\"b\" id=\"empty\" style=\"display:none\">Здесь появятся результаты теста и графики</div>\n"
  "<div class=\"b\" id=\"res\" style=\"display:none\"><h2 id=\"rt\"></h2><div id=\"vd\"></div><div class=\"k\" id=\"kv\"></div>\n"
  "<div class=\"m cp\" style=\"margin-top:12px\"><span>Заполнение буфера, %</span><span id=\"m0\"></span></div><canvas id=\"c0\"></canvas>\n"
  "<div class=\"m cp\"><span>Самая долгая запись блока, мс</span><span id=\"m1\"></span></div><canvas id=\"c1\"></canvas>\n"
  "<div class=\"m cp\"><span>Скорость карты, КБ/с (нужно больше 857)</span><span id=\"m2\"></span></div><canvas id=\"c2\"></canvas></div>\n"
  "<div class=\"b\" id=\"cmp\" style=\"display:none\"><h2>Сравнение</h2><table id=\"tb\"></table></div>\n"
  "<div class=\"b\" id=\"rep\" style=\"display:none\"><h2>Отчёт</h2><div class=\"m\">Все результаты и графики одним текстовым файлом</div><button class=\"q\" id=\"dl\">Скачать отчёт</button></div>\n"
  "</div></div>\n"
  "<script>\n"
  "const $=i=>document.getElementById(i),PH=['','Проверяю карту','Готовлю место под файл','Идёт запись','Читаю и сверяю','Убираю за собой','Форматирую карту'],\n"
  "NM=['С Wi-Fi','Без Wi-Fi','Предел скорости'],RST={4:'сбой программы',5:'сбой программы',6:'сбой программы',7:'сбой программы',9:'просадка питания'};\n"
  "let view=-1,S=null,fail=0,off=0,lastPh=0;\n"
  "const mb=b=>(b/1e6).toFixed(b<1e7?1:0),ts=s=>{s=Math.max(0,Math.round(s));return Math.floor(s/60)+':'+String(s%60).padStart(2,'0')},\n"
  "CH=8192,esc=t=>String(t).replace(/[<>&]/g,c=>'&#'+c.charCodeAt(0)+';');\n"
  "function hint(){let s=+$('slot').value;$('dur').disabled=s==2;$('hint').textContent=s==1?'Сеть пропадёт на время теста, ESP перезапустится. Быстро мигает светодиод: идёт запись, медленно: сверка. Кнопка BOOT прерывает. Потом сеть вернётся, подключись снова.':s==2?'20 секунд пишет так быстро, как может карта.':''}\n"
  "$('slot').onchange=hint;hint();\n"
  "async function post(u,b){let r=await fetch(u,{method:'POST',body:b||''});return r.text()}\n"
  "async function go(chk){let s=+$('slot').value,d=s==2?20:+$('dur').value;try{let t=await post('/go?slot='+s+'&dur='+d+'&mhz='+$('mhz').value+'&ver='+($('ver').checked?1:0)+(chk?'&check=1':''));\n"
  "if(t!='ok'){alert(t);return}if(!chk){view=s;if(s==1){off=Date.now()+(d+25)*1000}}}catch(e){alert('Нет связи с ESP')}poll()}\n"
  "$('go').onclick=()=>go(0);$('bc').onclick=()=>go(1);$('fm').onclick=async()=>{let c=S&&S.card,n=c&&c.ok?(c.name||'')+' '+(c.mb/1000).toFixed(1)+' ГБ, занято '+Math.max(0,Math.round(c.mb-c.free))+' МБ':'которая сейчас вставлена';if(!confirm('Стереть карту: '+n+'?\\n\\nВсе файлы на ней пропадут, вернуть их будет нельзя.'))return;try{let t=await post('/go?fmt=1&mhz='+$('mhz').value);if(t!='ok')alert(t)}catch(e){alert('Нет связи с ESP')}poll()};\n"
  "$('dl').onclick=report;$('stop').onclick=()=>post('/stop').catch(()=>{});\n"
  "function verdict(r,i){let o=[],bad=0;\n"
  "if(r.st==5){return'<p class=\"r\"><b>Тест прервался: '+(RST[r.rst]||'ESP перезапустилась')+'.</b> '+(r.rst==9?'Поставь 10 мкФ между контактами 4 и 3.':'')+'</p>'}\n"
  "if(r.st==1)return r.lost||r.werr?'<p class=\"r\"><b>Уже есть потери или ошибки</b></p>':'';\n"
  "if(r.st==4)return'<p class=\"r\"><b>Тест не прошёл.</b> '+esc(r.err)+'</p>';\n"
  "if(r.st==3)o.push('<b class=\"y\">Остановлен вручную.</b>');\n"
  "if(i<2){if(r.lost){bad=1;o.push('<b class=\"r\">Поток терялся: '+Math.ceil(r.lost/1e3)+' КБ, разрывов '+r.nlost+'.</b>')}else if(r.st==2)o.push('<b class=\"g\">Поток записан без потерь.</b> Запас буфера '+Math.round(100-100*r.fmax/r.buf)+' %.')}\n"
  "if(r.werr||r.wbad){bad=1;o.push('<b class=\"r\">Ошибок записи: '+r.werr+', не записано блоков: '+r.wbad+'.</b>')}\n"
  "if(r.ver&&r.vdone){if(r.vbad||r.verr){bad=1;o.push('<b class=\"r\">Сверка: плохих блоков '+r.vbad+', ошибок чтения '+r.verr+'.</b>')}else o.push('Сверено '+mb(r.vdone*CH)+' МБ, <b class=\"g\">все данные совпали.</b>')}\n"
  "if(r.err&&bad)o.push(esc(r.err)+'. Попробуй частоту ниже: если пройдёт, дело в проводах или питании.');\n"
  "return'<p>'+o.join(' ')+'</p>'}\n"
  "function kv(r,i){let a=[['Записано',mb(r.done*CH)+' МБ'],['Скорость карты',r.avg+' КБ/с'],['Самая низкая',r.vmin+' КБ/с'],['Долгая запись',(r.pmax/10).toFixed(0)+' мс'],['Дольше 100 мс',r.p100+' раз'],['Дольше 200 мс',r.p200+' раз']];\n"
  "if(i<2)a.push(['Буфер сейчас',Math.round(r.fnow/1024)+' КБ'],['Буфер максимум',Math.round(r.fmax/1024)+' из '+Math.round(r.buf/1024)+' КБ'],['Потеряно',Math.ceil(r.lost/1e3)+' КБ'],['Ошибок записи',r.werr]);\n"
  "if(r.vdone)a.push(['Скорость чтения',r.rspd+' КБ/с'],['Плохих блоков',r.vbad]);\n"
  "return a.map(x=>'<div><span>'+x[0]+'</span><b>'+x[1]+'</b></div>').join('')}\n"
  "function plot(id,d,c,line,min){let v=$(id),w=v.clientWidth*2,h=v.clientHeight*2,g=v.getContext('2d');v.width=w;v.height=h;let m=Math.max(min,line||0,...d)*1.08;\n"
  "g.strokeStyle='#2b3641';g.beginPath();g.moveTo(0,h/2);g.lineTo(w,h/2);g.stroke();\n"
  "let n=Math.max(d.length,20),bw=w/n;g.fillStyle=c;d.forEach((y,i)=>{let q=h*y/m;g.fillRect(i*bw,h-q,Math.max(1,bw-1),q)});\n"
  "if(line){g.strokeStyle='#ff6b6b';g.setLineDash([10,8]);g.beginPath();g.moveTo(0,h-h*line/m);g.lineTo(w,h-h*line/m);g.stroke();g.setLineDash([])}\n"
  "$('m'+id[1]).textContent=d.length?'максимум '+Math.round(Math.max(...d)):''}\n"
  "async function hist(){if(view<0||!S||!S.r[view].st)return;try{let d=await(await fetch('/h?r='+view)).json();plot('c0',d[0].map(x=>x/10),'#2f7df6',0,100);plot('c1',d[1],'#ffc24d',0,50);plot('c2',d[2],'#4cd07d',view<2?857:0,1000)}catch(e){}}\n"
  "function draw(){let c=S.card;$('ci').innerHTML=c.ok?'<b class=\"g\">'+esc(c.name||'Карта')+'</b>, '+(c.mb/1000).toFixed(2)+' ГБ, '+c.fs+', кластер '+c.clk+' КБ<br>Свободно '+c.free+' МБ, хватит на '+ts(c.free/.857143)+' записи (мин:с)':S.busy&&S.ph==1?'Проверяю':'<b class=\"r\">Карта не готова</b>';\n"
  "$('st').innerHTML=c.s.map(x=>x[0]?'<div class=\"s\"><b class=\"'+['','g','r','y'][x[0]]+'\">'+['','✓','✕','!'][x[0]]+'</b><span>'+esc(x[1])+'</span></div>':'').join('');\n"
  "let bz=S.busy;$('bc').disabled=bz;$('fm').disabled=bz;$('fr').innerHTML=S.fmt?'<span class=\"'+(S.fmt==1?'g':'r')+'\">'+esc(S.fmsg)+'</span>':'';$('set').style.display=bz?'none':'';let run=bz&&S.ph>1;$('stop').style.display=S.ph==6?'none':'';$('run').style.display=run?'':'none';\n"
  "if(view<0){for(let i=0;i<3;i++)if(S.r[i].st)view=i;if(S.r[S.cur].st)view=S.cur}if(run&&S.ph!=6)view=S.cur;\n"
  "if(run){let r=S.r[S.cur],p=0,t='';if(S.ph==6)t='Обычно меньше минуты. Не выключай питание.';if(S.ph==3){p=S.cur==2?r.ms/r.dur/10:100*r.done/r.total;t='Прошло '+ts(r.ms/1000)+', осталось '+ts(r.dur-r.ms/1000)+'. Записано '+mb(r.done*CH)+(S.cur==2?'':' из '+mb(r.total*CH))+' МБ. Сейчас '+r.now+' КБ/с'}\n"
  "if(S.ph==4){p=100*r.vdone/r.done;t='Сверено '+mb(r.vdone*CH)+' из '+mb(r.done*CH)+' МБ, '+r.rspd+' КБ/с, плохих блоков '+r.vbad}if(S.ph==2)t='Для большого файла это может занять до минуты';\n"
  "$('ph').textContent=PH[S.ph];$('bar').style.width=Math.min(100,p)+'%';$('tm').textContent=t}\n"
  "let r=view>=0?S.r[view]:0,sh=r&&r.st;$('res').style.display=sh?'':'none';$('empty').style.display=sh?'none':'';$('rep').style.display=S.r.some(r=>r.st>1)?'':'none';\n"
  "if(sh){$('rt').textContent=(r.name?r.name+' '+(r.mb/1000).toFixed(0)+' ГБ, ':'')+NM[view]+', '+r.khz/1000+' МГц, '+(r.st==1?'идёт':ts(r.ms/1000));$('vd').innerHTML=verdict(r,view);$('kv').innerHTML=kv(r,view)}\n"
  "let a=S.r.map((r,i)=>[r,i]).filter(x=>x[0].st>1);$('cmp').style.display=a.length>1?'':'none';\n"
  "if(a.length>1){let R=(n,f)=>'<tr><td>'+n+'</td>'+a.map(x=>'<td>'+f(x[0],x[1])+'</td>').join('')+'</tr>';\n"
  "$('tb').innerHTML='<tr><td></td>'+a.map(x=>'<th>'+NM[x[1]]+'</th>').join('')+'</tr>'+R('Карта',r=>esc(r.name)+' '+(r.mb/1000).toFixed(0)+' ГБ')+R('Время',r=>ts(r.ms/1000))+R('Частота, МГц',r=>r.khz/1000)+R('Скорость, КБ/с',r=>r.avg)+R('Самая низкая',r=>r.vmin)+R('Долгая запись, мс',r=>(r.pmax/10).toFixed(0))+R('Дольше 100 мс',r=>r.p100)+R('Буфер, КБ',(r,i)=>i==2?'':Math.round(r.fmax/1024)+' из '+Math.round(r.buf/1024))+R('Потеряно, КБ',(r,i)=>i==2?'':Math.ceil(r.lost/1e3))+R('Ошибок',r=>r.werr+r.verr)+R('Плохих блоков',r=>r.ver?r.vbad+r.wbad:'не сверяли')}}\n"
  "async function report(){let L=['ОТЧЁТ: тест карты для DSO138, скетч 1.0',new Date().toLocaleString('ru-RU'),''],c=S.card;\n"
  "L.push('ESP: '+S.idf+', свободно памяти '+S.heap+' байт, причина запуска '+S.rst,'');\n"
  "L.push('КАРТА СЕЙЧАС: '+(c.ok?c.name+', производитель '+c.mid+', '+c.mb+' МБ, '+c.fs+', кластер '+c.clk+' КБ, свободно '+c.free+' МБ':'не готова'));\n"
  "c.s.forEach(x=>{if(x[0])L.push('  '+['','ок','ОШИБКА','внимание'][x[0]]+': '+x[1])});if(S.fmt)L.push('  '+S.fmsg);\n"
  "const ST=['','идёт','закончен','остановлен вручную','не прошёл','прерван перезапуском'];\n"
  "try{for(let i=0;i<3;i++){let r=S.r[i];if(!r.st)continue;L.push('','=== '+NM[i]+' ===','Карта: '+r.name+' '+r.mb+' МБ','Состояние: '+ST[r.st]+(r.st==5?', причина '+r.rst:''),\n"
  "'Итог: '+verdict(r,i).replace(/<[^>]+>/g,''),'Частота '+r.khz/1000+' МГц, задано '+r.dur+' с, прошло '+(r.ms/1000).toFixed(1)+' с',\n"
  "'Записано '+r.done+' блоков из '+r.total+' по 8 КБ','Скорость КБ/с: средняя '+r.avg+', самая низкая '+r.vmin+', чтение '+r.rspd,\n"
  "'Долгая запись '+(r.pmax/10).toFixed(1)+' мс; дольше 50 мс: '+r.p50+', 100 мс: '+r.p100+', 200 мс: '+r.p200,\n"
  "'Буфер '+r.fmax+' из '+r.buf+' байт','Потеряно '+r.lost+' байт, разрывов '+r.nlost,'Ошибок записи '+r.werr+', не записано блоков '+r.wbad,\n"
  "'Сверено блоков '+r.vdone+', плохих '+r.vbad+', ошибок чтения '+r.verr,'Сообщение: '+(r.err||'нет'));\n"
  "let d=await(await fetch('/h?r='+i)).json();L.push('Шаг графика '+r.bin+' мс','Буфер, %: '+d[0].map(x=>x/10).join(' '),'Долгая запись, мс: '+d[1].join(' '),'Скорость, КБ/с: '+d[2].join(' '))}}catch(e){alert('Нет связи с ESP, отчёт не собран');return}\n"
  "let a=document.createElement('a');a.href=URL.createObjectURL(new Blob(['\\ufeff'+L.join('\\r\\n')],{type:'text/plain;charset=utf-8'}));a.download='otchet_karta.txt';document.body.appendChild(a);a.click();a.remove()}\n"
  "window.onresize=()=>hist();\n"
  "let tick=0,lock=0;\n"
  "async function poll(){if(lock)return;lock=1;try{let ac=new AbortController(),t=setTimeout(()=>ac.abort(),4000);S=await(await fetch('/s',{signal:ac.signal})).json();clearTimeout(t);fail=0;off=0;$('net').style.display='none';draw();\n"
  "if(tick++%2==0||lastPh!=S.ph){if(S.busy||lastPh!=S.ph||tick<3||!plot.done){await hist();plot.done=1}}lastPh=S.ph}catch(e){if(++fail>1||off){$('net').style.display='block';$('net').textContent=off?'Идёт тест без Wi-Fi. '+(off>Date.now()?'Запись закончится примерно через '+ts((off-Date.now())/1000)+', потом сверка. ':'Запись должна была закончиться, возможно, идёт сверка. ')+'Когда сеть DSO-KARTA появится, подключись к ней снова.':'Нет связи с ESP. Проверь, что телефон в сети DSO-KARTA.'}}lock=0}\n"
  "setInterval(poll,1000);poll();\n"
  "</script></body></html>\n";
/* Тест карты памяти для самописца DSO138. ESP32 DevKit, своя страница по Wi-Fi. */

static volatile bool busy, wifi_on, job;   /* job: есть новое задание */
static req_t rq;
static TaskHandle_t work;
static uint8_t rst;
static uint32_t kcheck = 10000;

static void worker(void *a)
{
    if (K.pending) {
        K.pending = 0;
        busy = true; run_test(&K.req); busy = false;
        xTaskNotifyGive((TaskHandle_t)a);
    }
    for (;;) {
        while (!job) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   /* чужие уведомления не запускают тест */
        job = false;
        if (rq.fmt) run_format(rq.khz);
        else if (rq.dur) {
            if (!rq.wifi) {                    /* чистая память только после перезапуска */
                K.req = rq; K.pending = 1;
                vTaskDelay(pdMS_TO_TICKS(700));
                esp_restart();
            }
            run_test(&rq);
        } else card_check(kcheck);
        busy = false;
    }
}
static void ledt(void *a)
{
    for (int n = 0;; n++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        int p = phase == PH_WRITE ? n & 1 : phase == PH_VERIFY ? (n / 5) & 1 : phase ? (n / 2) & 1 : wifi_on ? n % 20 == 0 : 1;
        gpio_set_level(G(PIN_LED), p);
        if (!wifi_on && busy && !gpio_get_level(G(PIN_BTN))) stop_req = true;
    }
}

/* ---------- страница ---------- */
static esp_err_t h_root(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, index_html, HTTPD_RESP_USE_STRLEN);
}
static char out[1500];
#define SEND(...) do { int n_ = snprintf(out, sizeof out, __VA_ARGS__); \
    if (httpd_resp_send_chunk(r, out, n_ < (int)sizeof out ? n_ : sizeof out - 1)) return ESP_FAIL; } while (0)
#define U(x) (unsigned)(x)
static esp_err_t h_stat(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    SEND("{\"ph\":%u,\"busy\":%d,\"cur\":%u,\"rst\":%u,\"heap\":%u,\"idf\":\"%s\",\"fmt\":%u,\"fmsg\":\"%s\",\"card\":{\"ok\":%d,\"name\":\"%s\",\"mid\":%u,\"mb\":%u,\"free\":%u,\"fs\":\"%s\",\"clk\":%u,\"s\":[",
         phase, busy, cur, rst, U(esp_get_free_heap_size()), esp_get_idf_version(), fmt_st, fmt_msg, C.ok, C.name, C.mid, U(C.mb), U(C.freemb), C.fs, U(C.clk));
    for (int i = 0; i < NSTEP; i++) SEND("%s[%u,\"%s\"]", i ? "," : "", C.s[i].st, C.s[i].t);
    SEND("]},\"r\":[");
    for (int i = 0; i < SL_N; i++) {
        const res_t *q = &K.r[i];
        SEND("%s{\"st\":%u,\"wifi\":%u,\"ver\":%u,\"rst\":%u,\"khz\":%u,\"dur\":%u,\"bin\":%u,\"ms\":%u,\"total\":%u,\"done\":%u,"
             "\"avg\":%u,\"vmin\":%u,\"now\":%u,\"pmax\":%u,\"p50\":%u,\"p100\":%u,\"p200\":%u,\"buf\":%u,\"fnow\":%u,\"fmax\":%u,",
             i ? "," : "", q->state, q->wifi, q->verify, q->rst, U(q->khz), U(q->dur), U(q->bin_ms), U(q->ms), U(q->total), U(q->done),
             U(q->avg), U(q->vmin), U(q->now), U(q->pmax), U(q->p50), U(q->p100), U(q->p200), U(q->buf), U(q->fnow), U(q->fmax));
        SEND("\"lost\":%u,\"nlost\":%u,\"werr\":%u,\"wbad\":%u,\"vdone\":%u,\"vbad\":%u,\"verr\":%u,\"rspd\":%u,\"nh\":%u,\"name\":\"%s\",\"mb\":%u,\"err\":\"%s\"}",
             U(q->lost), U(q->nlost), U(q->werr), U(q->wbad), U(q->vdone), U(q->vbad), U(q->verr), U(q->rspd), U(q->nh), q->name, U(q->mb), q->err);
    }
    SEND("]}");
    return httpd_resp_send_chunk(r, NULL, 0);
}
static int arg(httpd_req_t *r, const char *k, int def)
{
    char qs[100], v[12];
    if (httpd_req_get_url_query_str(r, qs, sizeof qs) || httpd_query_key_value(qs, k, v, sizeof v)) return def;
    return atoi(v);
}
static esp_err_t h_hist(httpd_req_t *r)
{
    int i = arg(r, "r", 0);
    if (i < 0 || i >= SL_N) i = 0;
    const res_t *q = &K.r[i];
    const uint16_t *a[3] = { q->hf, q->hp, q->hs };
    int nh = q->nh > NH ? NH : q->nh;
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    for (int k = 0; k < 3; k++) {
        SEND(k ? "],[" : "[[");
        for (int j = 0; j < nh; ) {
            int n = 0;
            for (; j < nh && n < (int)sizeof out - 10; j++) n += snprintf(out + n, sizeof out - n, "%s%u", j ? "," : "", a[k][j]);
            if (httpd_resp_send_chunk(r, out, n)) return ESP_FAIL;
        }
    }
    SEND("]]");
    return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t ok(httpd_req_t *r, const char *s)
{
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(r, s);
}
static esp_err_t h_go(httpd_req_t *r)
{
    if (busy) return ok(r, "Уже идёт работа, подожди или нажми Стоп");
    int k = arg(r, "mhz", 20), d = arg(r, "dur", 60), s = arg(r, "slot", 0);
    k = k == 4 ? 4000 : k == 10 ? 10000 : 20000;
    kcheck = k;
    memset(&rq, 0, sizeof rq);
    if (arg(r, "fmt", 0) == 1) { rq.fmt = 1; rq.khz = k; }
    else if (arg(r, "check", 0) == 0) {
        rq.slot = s < 0 || s >= SL_N ? 0 : s;
        rq.wifi = rq.slot != SL_NOWIFI;
        rq.verify = arg(r, "ver", 1);
        rq.khz = k;
        rq.dur = d < 5 ? 5 : d > 600 ? 600 : d;
    }
    busy = true;
    esp_err_t e = ok(r, "ok");
    job = true;
    xTaskNotifyGive(work);
    return e;
}
static esp_err_t h_stop(httpd_req_t *r) { stop_req = true; return ok(r, "ok"); }

static void wifi_start(void)
{
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
    c.static_rx_buf_num = 4; c.dynamic_rx_buf_num = 8; c.dynamic_tx_buf_num = 16;   /* память нужнее буферу карты */
    c.ampdu_rx_enable = 0; c.ampdu_tx_enable = 0;
    ESP_ERROR_CHECK(esp_wifi_init(&c));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    wifi_config_t w;
    memset(&w, 0, sizeof w);
    strcpy((char *)w.ap.ssid, "DSO-KARTA"); w.ap.ssid_len = 9;
    strcpy((char *)w.ap.password, "12345678");
    w.ap.channel = 6; w.ap.authmode = WIFI_AUTH_WPA2_PSK; w.ap.max_connection = 2; w.ap.beacon_interval = 100;
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &w));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_max_tx_power(52);      /* 13 дБм: меньше рывки тока, телефон рядом */

    httpd_config_t h = HTTPD_DEFAULT_CONFIG();
    h.core_id = 0; h.stack_size = 5120; h.max_open_sockets = 4; h.lru_purge_enable = true;
    httpd_handle_t s = NULL;
    ESP_ERROR_CHECK(httpd_start(&s, &h));
    static const struct { const char *p; httpd_method_t m; esp_err_t (*h)(httpd_req_t *); } u[] = {
        { "/", HTTP_GET, h_root }, { "/s", HTTP_GET, h_stat }, { "/h", HTTP_GET, h_hist },
        { "/go", HTTP_POST, h_go }, { "/stop", HTTP_POST, h_stop },
    };
    for (int i = 0; i < 5; i++) {
        httpd_uri_t x;
        memset(&x, 0, sizeof x);
        x.uri = u[i].p; x.method = u[i].m; x.handler = u[i].h;
        httpd_register_uri_handler(s, &x);
    }
    wifi_on = true;
}

void setup()
{
    rst = esp_reset_reason();
    if (K.magic != MAGIC || rst == ESP_RST_POWERON) { memset(&K, 0, sizeof K); K.magic = MAGIC; }
    for (int i = 0; i < SL_N; i++) if (K.r[i].state == RS_RUN) { K.r[i].state = RS_RESET; K.r[i].rst = rst; }
    if (rst != ESP_RST_SW) K.pending = 0;

    gpio_reset_pin(G(PIN_LED)); gpio_set_direction(G(PIN_LED), GPIO_MODE_OUTPUT);
    gpio_reset_pin(G(PIN_BTN)); gpio_set_direction(G(PIN_BTN), GPIO_MODE_INPUT); gpio_pullup_en(G(PIN_BTN));
    if (nvs_flash_init()) { nvs_flash_erase(); nvs_flash_init(); }

    bool alone = K.pending;
    xTaskCreatePinnedToCore(ledt, "led", 2048, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(worker, "work", 6144, xTaskGetCurrentTaskHandle(), 6, &work, 1);
    if (alone) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    wifi_start();
    if (!alone && !busy) { busy = true; rq.dur = 0; job = true; xTaskNotifyGive(work); }
}

void loop() { vTaskDelete(NULL); }
