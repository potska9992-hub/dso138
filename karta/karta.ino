/*
  Тест карты памяти для самописца DSO138. ESP32 DevKit (30 ножек).
  Arduino IDE: плата "ESP32 Dev Module" (или "DOIT ESP32 DEVKIT V1"), остальное по умолчанию.
  После прошивки: сеть DSO-KARTA, пароль 12345678, страница http://192.168.4.1

  Контакты карты: 1-D26  2-D13  3-GND  4-3V3  5-D14  6-GND  7-D27
  Тест пишет один файл DSOTEST.BIN и потом удаляет его. Остальные файлы не трогает.
  Форматирование стирает всю карту, только по кнопке и после подтверждения.
  Журнал тестов лежит во флеше самой ESP (раздел spiffs) и не пропадает без питания.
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
#include "nvs.h"
#include "esp_partition.h"
#include "esp_idf_version.h"
#include <sys/time.h>
#include <time.h>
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
#define MAGIC    0x4B415235u

enum { PH_IDLE, PH_PROBE, PH_PREP, PH_WRITE, PH_VERIFY, PH_CLEAN, PH_FORMAT };
enum { RS_NONE, RS_RUN, RS_DONE, RS_STOP, RS_FAIL, RS_RESET };
enum { SL_WIFI, SL_NOWIFI, SL_MAX, SL_N };

typedef struct {                /* итог одного теста */
    uint8_t  state, slot, verify, rst;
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
    uint32_t mb, sn, mid;
    uint16_t hf[NH], hp[NH], hs[NH];  /* буфер %*10, пауза мс, скорость КБ/с */
} res_t;

typedef struct { uint8_t slot, verify; uint32_t khz, dur; } req_t;

#define NT 24
typedef struct {                /* задача плана */
    uint8_t  slot, verify, times, ok, bad, r[3];
    uint32_t khz, dur;
} task_t;
typedef struct {                /* переживает перезапуск, но не отключение питания */
    uint32_t magic;
    uint8_t  mode;              /* 0 стоим, 1 один тест, 2 план */
    uint8_t  n, idx, rep;       /* задач, номер текущей, номер повтора */
    task_t   one, t[NT];
    char     msg[120];
    res_t    r;                 /* текущий или последний тест */
} keep_t;
/* запись журнала. Все типы должны стоять до первой функции: так требует Arduino IDE */
typedef struct {
    uint32_t magic, seq, crc, when;      /* when: местное время, секунды; 0 неизвестно */
    uint32_t sn, freemb, clk, mid;
    char     fs[8];
    res_t    r;
} rec_t;
__NOINIT_ATTR keep_t K;

#define NSTEP 6
typedef struct { uint8_t st; char t[150]; } step_t;   /* 0 не дошли, 1 ок, 2 ошибка, 3 замечание */
typedef struct {
    step_t   s[NSTEP];
    bool     ok;
    char     name[8], fs[8];
    uint8_t  mid;
    uint32_t sn;                /* серийный номер карты */
    uint32_t mb, freemb, clk;   /* clk: размер кластера, КБ */
} card_t;
card_t C;
volatile uint8_t phase;
volatile bool stop_req, stop_all;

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
            C.mid = card->cid.mfg_id; C.sn = card->cid.serial;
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
        R = &K.r;
    memset(R, 0, sizeof *R);
    R->state = RS_RUN; R->slot = rq->slot; R->verify = rq->verify; R->khz = rq->khz; R->dur = rq->dur;
    R->bin_ms = rq->dur * 1000 / NH; if (R->bin_ms < 1000) R->bin_ms = 1000;
    bool maxm = rq->slot == SL_MAX;
    made = false;
    stop_req = false; bb = bt = tb = tt = 0; bp = 0; binfill = 0;

    if (!card_check(rq->khz)) FAIL("Карта не готова, смотри шаги проверки");
    memcpy(R->name, C.name, 8); R->mb = C.mb; R->sn = C.sn; R->mid = C.mid;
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

    pool_alloc(rq->slot == SL_NOWIFI ? 20000 : 40000);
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
  "h1{font-size:21px;margin:4px 0 12px}h2{font-size:17px;margin:0 0 8px}.b{background:#1a222b;border-radius:12px;padding:14px;margin-bottom:12px}\n"
  ".s{display:flex;gap:8px;margin:5px 0;color:#b9c4ce}.s b{width:20px;flex:none;text-align:center}.g{color:#4cd07d}.r{color:#ff6b6b}.y{color:#ffc24d}.m{color:#93a1ae;font-size:14px}\n"
  "button{font:inherit;font-weight:600;border:0;border-radius:10px;padding:12px;width:100%;background:#2f7df6;color:#fff;margin-top:8px;cursor:pointer}button:hover{filter:brightness(1.12)}\n"
  "button.q{background:#2b3641}button.x{background:#c93c3c}button:disabled{opacity:.4;cursor:default}.w2{display:grid;grid-template-columns:1fr 1fr;gap:8px}\n"
  "select,input[type=number]{font:inherit;background:#10151b;color:inherit;border:1px solid #3a4753;border-radius:8px;padding:9px;width:100%}\n"
  "label{display:block;margin:9px 0 4px;color:#b9c4ce}.c{display:flex;gap:9px;align-items:center}.c input{width:22px;height:22px}\n"
  ".k{display:grid;grid-template-columns:1fr 1fr;gap:8px}.k div{background:#10151b;border-radius:9px;padding:9px}.k span{display:block;color:#93a1ae;font-size:13px}.k b{font-size:19px}\n"
  ".p{height:16px;background:#10151b;border-radius:8px;overflow:hidden;margin:6px 0 12px}.p i{display:block;height:100%;width:0;background:#2f7df6;transition:width .5s}.p i.a{background:#4cd07d}\n"
  ".cp{display:flex;justify-content:space-between;gap:10px}canvas{width:100%;height:110px;display:block;background:#10151b;border-radius:8px;margin:4px 0 10px}\n"
  ".t{display:flex;gap:8px;align-items:center;padding:8px 10px;background:#10151b;border-radius:9px;margin:6px 0}.t.n{outline:2px solid #2f7df6}.t span{flex:1}.t button{width:auto;margin:0;padding:3px 11px;background:#2b3641}\n"
  ".o{overflow-x:auto}table{width:100%;border-collapse:collapse;font-size:14px;white-space:nowrap}td,th{padding:7px 6px;border-bottom:1px solid #2b3641;text-align:right}td:nth-child(-n+5),th:nth-child(-n+5){text-align:left}th{color:#93a1ae;font-weight:500}tbody tr{cursor:pointer}tbody tr:hover,tr.n{background:#243040}\n"
  "#net{display:none;background:#5a4210;border-radius:10px;padding:11px;margin-bottom:12px}\n"
  "@media(min-width:900px){body{max-width:1280px;padding:22px}#w{display:grid;grid-template-columns:390px minmax(0,1fr);gap:16px;align-items:start}h1{font-size:25px}.k{grid-template-columns:repeat(4,1fr)}canvas{height:140px}}\n"
  "</style></head><body>\n"
  "<h1>Тест карты для DSO138</h1><div id=\"net\"></div>\n"
  "<div id=\"w\"><div>\n"
  "<div class=\"b\"><h2>Карта</h2><div id=\"ci\"></div><div id=\"st\"></div><div class=\"w2\"><button class=\"q\" id=\"bc\">Проверить снова</button><button class=\"q\" id=\"fm\">Форматировать</button></div><div id=\"fr\" style=\"margin-top:8px\"></div></div>\n"
  "<div class=\"b\"><h2>Условия теста</h2>\n"
  "<label>Что проверяем</label><select id=\"slot\"><option value=\"0\">Поток 0,86 МБ/с, Wi-Fi включён</option><option value=\"1\">Поток 0,86 МБ/с, без Wi-Fi</option><option value=\"2\">Предел скорости карты</option></select>\n"
  "<label>Время записи</label><select id=\"dur\"><option value=\"60\">1 минута (51 МБ)</option><option value=\"180\">3 минуты (154 МБ)</option><option value=\"600\">10 минут (514 МБ)</option><option value=\"1800\">30 минут (1,54 ГБ)</option><option value=\"3600\">1 час (3,09 ГБ)</option></select>\n"
  "<div class=\"w2\"><div><label>Частота</label><select id=\"mhz\"><option value=\"20\">20 МГц</option><option value=\"10\">10 МГц</option><option value=\"4\">4 МГц</option></select></div>\n"
  "<div><label>Повторить, раз</label><input type=\"number\" id=\"times\" value=\"1\" min=\"1\" max=\"50\"></div></div>\n"
  "<label class=\"c\"><input type=\"checkbox\" id=\"ver\" checked>Потом прочитать и сверить</label>\n"
  "<div class=\"m\" id=\"hint\"></div><button id=\"add\">Добавить в план</button><button class=\"q\" id=\"go\">Запустить один раз сейчас</button></div>\n"
  "<div class=\"b\"><h2>План</h2><div id=\"pl\"></div><div id=\"ps\" class=\"m\"></div><button id=\"run\">Запустить план</button><button class=\"q\" id=\"pc\">Очистить план</button></div>\n"
  "</div><div>\n"
  "<div class=\"b\" id=\"prog\" style=\"display:none\"><h2 id=\"ph\"></h2>\n"
  "<div class=\"cp\"><span id=\"l1\"></span><span class=\"m\" id=\"p1\"></span></div><div class=\"p\"><i id=\"b1\"></i></div>\n"
  "<div id=\"allb\"><div class=\"cp\"><span id=\"l2\"></span><span class=\"m\" id=\"p2\"></span></div><div class=\"p\"><i class=\"a\" id=\"b2\"></i></div></div>\n"
  "<div id=\"tm\" class=\"m\"></div><div class=\"w2\" id=\"sb\"><button class=\"q\" id=\"skip\">Пропустить этот тест</button><button class=\"x\" id=\"stop\">Остановить всё</button></div></div>\n"
  "<div class=\"b\"><h2>Общий отчёт</h2><div id=\"rs\" class=\"m\"></div><div class=\"w2\"><button id=\"dl\">Скачать отчёт</button><button class=\"q\" id=\"cl\">Сбросить отчёт</button></div>\n"
  "<div class=\"o\" id=\"lo\" style=\"margin-top:12px\"><table><thead><tr><th>№</th><th>Итог</th><th>Когда</th><th>Карта</th><th>Тест</th><th>МГц</th><th>Время</th><th>Долгая, мс</th><th>&gt;100 мс</th><th>Буфер, КБ</th><th>Потеряно, КБ</th><th>Ошибок</th></tr></thead><tbody id=\"tb\"></tbody></table></div></div>\n"
  "<div class=\"b\" id=\"res\" style=\"display:none\"><h2 id=\"rt\"></h2><div id=\"vd\"></div><div class=\"k\" id=\"kv\"></div>\n"
  "<div class=\"m cp\" style=\"margin-top:12px\"><span>Заполнение буфера, %</span><span id=\"m0\"></span></div><canvas id=\"c0\"></canvas>\n"
  "<div class=\"m cp\"><span>Самая долгая запись блока, мс</span><span id=\"m1\"></span></div><canvas id=\"c1\"></canvas>\n"
  "<div class=\"m cp\"><span>Скорость карты, КБ/с (нужно больше 857)</span><span id=\"m2\"></span></div><canvas id=\"c2\"></canvas></div>\n"
  "</div></div>\n"
  "<script>\n"
  "const $=i=>document.getElementById(i),PH=['','Проверяю карту','Готовлю место под файл','Идёт запись','Читаю и сверяю','Убираю за собой','Форматирую карту'],\n"
  "NM=['С Wi-Fi','Без Wi-Fi','Предел скорости'],RST={4:'сбой программы',5:'сбой программы',6:'сбой программы',7:'сбой программы',9:'просадка питания'},CH=8192;\n"
  "let S=null,LOG=[],have=0,view=0,H=null,hv='',fail=0,lastOk=0,lock=0,tick=0;\n"
  "const mb=b=>(b/1e6).toFixed(b<1e7?1:0),kb=b=>Math.ceil(b/1e3),two=x=>String(x).padStart(2,'0'),\n"
  "ts=s=>{s=Math.max(0,Math.round(s));let h=Math.floor(s/3600);return h?h+':'+two(Math.floor(s/60)%60)+':'+two(s%60):Math.floor(s/60)+':'+two(s%60)},\n"
  "esc=t=>String(t).replace(/[<>&\"]/g,c=>'&#'+c.charCodeAt(0)+';'),cn=(n,m)=>(n||'?')+(m?' '+(m/1000).toFixed(m<1e4?1:0)+' ГБ':''),\n"
  "wh=t=>t?new Date(t*1000).toISOString().slice(5,16).replace('T',' ').replace(/(\\d+)-(\\d+)/,'$2.$1'):'?',\n"
  "good=r=>r.st==2&&!r.lost&&!r.werr&&!r.wbad&&!r.vbad&&!r.verr,dn=d=>d<60?d+' с':d<3600?d/60+' мин':d/3600+' ч';\n"
  "const EV={20:.55,10:1.05,4:2.5};\n"
  "/* сколько примерно длится одна задача, с */\n"
  "const est=t=>8+t[1]+(t[3]?t[1]*(EV[t[2]]||.55)*(t[0]==2?1.6:1):0)+(t[0]==1?4:0);\n"
  "async function post(u){let r=await fetch(u,{method:'POST'});return r.text()}\n"
  "async function act(u){try{let t=await post(u);if(t!='ok')alert(t)}catch(e){alert('Нет связи с ESP')}poll()}\n"
  "const form=()=>'slot='+$('slot').value+'&dur='+$('dur').value+'&mhz='+$('mhz').value+'&ver='+($('ver').checked?1:0)+'&times='+$('times').value;\n"
  "function hint(){let s=+$('slot').value,o=[];$('dur').disabled=s==2;if(s==1)o.push('Сеть DSO-KARTA пропадёт на время теста и потом вернётся сама. Прервать можно кнопкой BOOT на плате.');if(s==2)o.push('20 секунд пишет так быстро, как может карта.');if(s<2&&$('mhz').value==4)o.push('На 4 МГц такой поток не пройдёт, связь слишком медленная.');$('hint').textContent=o.join(' ')}\n"
  "['slot','mhz'].forEach(i=>$(i).onchange=hint);hint();\n"
  "$('add').onclick=()=>act('/plan?'+form());$('go').onclick=()=>{view=0;act('/go?k=2&'+form())};$('run').onclick=()=>{view=0;act('/go?k=3&mhz='+$('mhz').value)};\n"
  "$('pc').onclick=()=>{if(confirm('Убрать все задачи из плана?'))act('/plan?clear=1')};$('bc').onclick=()=>act('/go?k=0&mhz='+$('mhz').value);\n"
  "$('skip').onclick=()=>act('/stop?all=0');$('stop').onclick=()=>act('/stop?all=1');\n"
  "$('cl').onclick=()=>{if(confirm('Сбросить общий отчёт? Все накопленные тесты ('+LOG.length+') сотрутся.')){view=0;act('/clear')}};\n"
  "$('fm').onclick=()=>{let c=S&&S.card,n=c&&c.ok?cn(c.name,c.mb)+', занято '+Math.max(0,Math.round(c.mb-c.free))+' МБ':'которая сейчас вставлена';if(confirm('Стереть карту: '+n+'?\\n\\nВсе файлы на ней пропадут, вернуть их будет нельзя.'))act('/go?k=1&mhz='+$('mhz').value)};\n"
  "function del(i){act('/plan?del='+i)}\n"
  "function verdict(r){let o=[],bad=0;\n"
  "if(r.st==5)return'<p class=\"r\"><b>Тест прервался: '+(RST[r.rst]||'ESP перезапустилась')+'.</b> '+(r.rst==9?'Поставь 10 мкФ между контактами 4 и 3.':'')+'</p>';\n"
  "if(r.st==1)return r.lost||r.werr?'<p class=\"r\"><b>Уже есть потери или ошибки</b></p>':'';\n"
  "if(r.st==4)return'<p class=\"r\"><b>Тест не прошёл.</b> '+esc(r.err)+'</p>';\n"
  "if(r.st==3)o.push('<b class=\"y\">Остановлен вручную.</b>');\n"
  "if(r.slot<2){if(r.lost){bad=1;o.push('<b class=\"r\">Поток терялся: '+kb(r.lost)+' КБ, разрывов '+r.nlost+'.</b>')}else if(r.st==2)o.push('<b class=\"g\">Поток записан без потерь.</b> Запас буфера '+Math.round(100-100*r.fmax/r.buf)+' %.')}\n"
  "if(r.werr||r.wbad){bad=1;o.push('<b class=\"r\">Ошибок записи: '+r.werr+', не записано блоков: '+r.wbad+'.</b>')}\n"
  "if(r.ver&&r.vdone){if(r.vbad||r.verr){bad=1;o.push('<b class=\"r\">Сверка: плохих блоков '+r.vbad+', ошибок чтения '+r.verr+'.</b>')}else o.push('Сверено '+mb(r.vdone*CH)+' МБ, <b class=\"g\">все данные совпали.</b>')}\n"
  "if(r.err&&bad)o.push(esc(r.err)+'. Попробуй частоту ниже: если пройдёт, дело в проводах или питании.');\n"
  "return'<p>'+o.join(' ')+'</p>'}\n"
  "function kv(r){let a=[['Записано',mb(r.done*CH)+' МБ'],['Скорость карты',r.avg+' КБ/с'],['Самая низкая',r.vmin+' КБ/с'],['Долгая запись',(r.pmax/10).toFixed(0)+' мс'],['Дольше 100 мс',r.p100+' раз'],['Дольше 200 мс',r.p200+' раз']];\n"
  "if(r.slot<2)a.push(['Буфер максимум',Math.round(r.fmax/1024)+' из '+Math.round(r.buf/1024)+' КБ'],['Потеряно',kb(r.lost)+' КБ']);a.push(['Ошибок записи',r.werr]);\n"
  "if(r.vdone)a.push(['Скорость чтения',r.rspd+' КБ/с'],['Плохих блоков',r.vbad]);\n"
  "return a.map(x=>'<div><span>'+x[0]+'</span><b>'+x[1]+'</b></div>').join('')}\n"
  "function plot(id,d,c,line,min){let v=$(id),w=v.clientWidth*2,h=v.clientHeight*2,g=v.getContext('2d');v.width=w;v.height=h;let m=Math.max(min,line||0,...d)*1.08;\n"
  "g.strokeStyle='#2b3641';g.beginPath();g.moveTo(0,h/2);g.lineTo(w,h/2);g.stroke();\n"
  "let n=Math.max(d.length,20),bw=w/n;g.fillStyle=c;d.forEach((y,i)=>{let q=h*y/m;g.fillRect(i*bw,h-q,Math.max(1,bw-1),q)});\n"
  "if(line){g.strokeStyle='#ff6b6b';g.lineWidth=2;g.setLineDash([10,8]);g.beginPath();g.moveTo(0,h-h*line/m);g.lineTo(w,h-h*line/m);g.stroke()}\n"
  "$('m'+id[1]).textContent=d.length?'максимум '+Math.round(Math.max(...d)):''}\n"
  "function charts(r){if(!H)return;plot('c0',H[0].map(x=>x/10),'#2f7df6',0,100);plot('c1',H[1],'#ffc24d',0,50);plot('c2',H[2],'#4cd07d',r.slot<2?857:0,1000)}\n"
  "async function rec(n){let a=(await(await fetch('/log?n='+n)).text()).split('\\n');let q=JSON.parse(a[0]);if(!q)return null;q.h=JSON.parse(a[1]);return q}\n"
  "/* показать: идущий тест или выбранную запись журнала */\n"
  "async function result(){let live=S&&S.busy&&S.ph>1&&S.ph<6&&S.r.st==1,r=null,ti='';\n"
  "if(live&&!view){r=S.r;ti='Сейчас: '}else{let q=LOG.find(x=>x.n==view)||LOG[LOG.length-1];if(q){r=q.r;ti='№ '+q.n+': '}}\n"
  "$('res').style.display=r?'':'none';if(!r)return;\n"
  "$('rt').textContent=ti+cn(r.name,r.mb)+', '+NM[r.slot]+', '+r.khz/1000+' МГц, '+(r.st==1?'идёт':ts(r.ms/1000));$('vd').innerHTML=verdict(r);$('kv').innerHTML=kv(r);\n"
  "let key=ti;if(live&&!view){if(tick%2&&hv==key)return;try{H=await(await fetch('/h')).json();hv=key;charts(r)}catch(e){}}\n"
  "else if(hv!=key){try{let q=await rec(+ti.slice(2,-2));if(q){H=q.h;hv=key;charts(r)}}catch(e){}}}\n"
  "async function log(){if(have==S.last+1)return;let from=have&&have<=S.last?have:0;try{let a=await(await fetch('/log?from='+from)).json();LOG=from?LOG.concat(a):a;have=S.last+1}catch(e){return}\n"
  "if(!S.busy)view=0;table()}\n"
  "function table(){$('lo').style.display=LOG.length?'':'none';let c=new Set(LOG.map(q=>q.sn+q.r.name+q.r.mb)),g=LOG.filter(q=>good(q.r)).length;\n"
  "$('rs').textContent=!S.cap?'Во флеше ESP нет места под журнал. В Arduino IDE выбери Partition Scheme: Default 4MB with spiffs.':LOG.length?'Тестов '+LOG.length+', карт '+c.size+', прошло чисто '+g+', с проблемами '+(LOG.length-g)+'. Хранится во флеше ESP, без питания не пропадёт. Помещается '+S.cap+'.':'Пока пусто. Сюда сам добавится каждый тест.';\n"
  "$('dl').disabled=!LOG.length;\n"
  "$('tb').innerHTML=LOG.slice().reverse().map(q=>{let r=q.r,f=r.st==3;return'<tr data-n=\"'+q.n+'\"><td>'+q.n+'</td><td class=\"'+(good(r)?'g':f?'y':'r')+'\">'+(good(r)?'чисто':f?'остановлен':r.st==5?'прерван':r.lost?'потери':'ошибка')+'</td><td>'+wh(q.when)+'</td><td>'+esc(cn(r.name,r.mb))+'</td><td>'+NM[r.slot]+'</td><td>'+r.khz/1000+'</td><td>'+ts(r.ms/1000)+'</td><td>'+(r.pmax/10).toFixed(0)+'</td><td>'+r.p100+'</td><td>'+(r.slot<2?Math.round(r.fmax/1024)+'/'+Math.round(r.buf/1024):'')+'</td><td>'+(r.slot<2?kb(r.lost):'')+'</td><td>'+(r.werr+r.verr+r.vbad+r.wbad)+'</td></tr>'}).join('');\n"
  "document.querySelectorAll('#tb tr').forEach(t=>t.onclick=()=>{view=+t.dataset.n;hv='';mark();result()})}\n"
  "function mark(){let n=view||(S.busy?0:LOG.length&&LOG[LOG.length-1].n);document.querySelectorAll('#tb tr').forEach(t=>t.className=+t.dataset.n==n?'n':'')}\n"
  "/* ход: сколько секунд сделано в текущем тесте и всего */\n"
  "function tasks(){return S.mode==1?[S.one]:S.t}\n"
  "function curSec(){let t=tasks()[S.mode==1?0:S.idx],r=S.r;if(!t||r.st!=1)return 0;let d=t[1],v=est(t)-8-d-(t[0]==1?4:0);return S.ph==3?6+Math.min(d,r.ms/1000):S.ph==4?6+d+v*r.vdone/(r.done||1):S.ph==5?7+d+v:2}\n"
  "function progress(extra){let T=tasks(),run=S.busy&&(S.ph>1||S.mode);$('prog').style.display=run?'':'none';if(!run)return;\n"
  "if(S.ph==6){$('ph').textContent=PH[6];$('l1').textContent='Обычно меньше минуты. Не выключай питание.';$('p1').textContent='';$('b1').style.width='100%';$('allb').style.display=$('sb').style.display='none';$('tm').textContent='';return}\n"
  "$('sb').style.display='';let i=S.mode==1?0:S.idx,k=S.mode==1?0:S.rep,sec=curSec()+extra,tot=0,done=0,num=0,cnt=0;\n"
  "if(!T[i])return;while(extra&&sec>=est(T[i])&&(k+1<T[i][4]||i+1<T.length)){sec-=est(T[i]);if(++k>=T[i][4]){k=0;i++}}\n"
  "T.forEach((t,j)=>{tot+=est(t)*t[4];cnt+=t[4];if(j<i){done+=est(t)*t[4];num+=t[4]}});done+=est(T[i])*k;num+=k;\n"
  "let t=T[i],e=est(t),q=Math.min(extra?.99:1,sec/e),a=Math.min(extra?.99:1,(done+Math.min(sec,e))/tot);\n"
  "$('ph').textContent=S.mode==1?'Идёт тест':'Идёт план';$('l1').textContent='Этот тест: '+NM[t[0]]+', '+dn(t[1])+', '+t[2]+' МГц'+(t[4]>1?', повтор '+(k+1)+' из '+t[4]:'');\n"
  "$('p1').textContent=Math.round(q*100)+' %';$('b1').style.width=q*100+'%';\n"
  "$('allb').style.display=S.mode==1?'none':'';$('l2').textContent='Весь план: тест '+(num+1)+' из '+cnt;$('p2').textContent=Math.round(a*100)+' %, осталось примерно '+ts(tot-done-Math.min(sec,e));$('b2').style.width=a*100+'%';\n"
  "let r=S.r;$('tm').textContent=extra?'Связи с ESP сейчас нет, полосы идут по расчёту.':(PH[S.ph]||'Перехожу к следующему тесту')+(S.ph==3?': '+mb(r.done*CH)+(r.slot==2?'':' из '+mb(r.total*CH))+' МБ, сейчас '+r.now+' КБ/с':S.ph==4?': '+mb(r.vdone*CH)+' из '+mb(r.done*CH)+' МБ, плохих блоков '+r.vbad:'')}\n"
  "let ptxt='';\n"
  "function plan(){let bz=S.busy,h=S.t.map((t,i)=>'<div class=\"t'+(S.mode==2&&i==S.idx?' n':'')+'\"><span>'+(i+1)+'. '+NM[t[0]]+', '+dn(t[1])+', '+t[2]+' МГц'+(t[3]?'':', без сверки')+(t[4]>1?', '+t[4]+' раз':'')+(t[5]||t[6]?'<br><span class=\"m\">'+(t[5]?'<b class=\"g\">чисто '+t[5]+'</b> ':'')+(t[6]?'<b class=\"r\">с проблемами '+t[6]+'</b>':'')+'</span>':'')+'</span>'+(bz?'':'<button onclick=\"del('+i+')\" title=\"Убрать\">×</button>')+'</div>').join('')||'<div class=\"m\">Выбери условия выше и нажми «Добавить в план». Так можно собрать до 24 задач.</div>';\n"
  "if(h!=ptxt)$('pl').innerHTML=ptxt=h;let e=S.t.reduce((a,t)=>a+est(t)*t[4],0);$('ps').innerHTML=(S.t.length?'Займёт примерно '+ts(e)+'. План сохраняется, для другой карты просто запусти его снова.':'')+(S.msg?'<br><b class=\"y\">'+esc(S.msg)+'</b>':'');\n"
  "$('run').disabled=bz||!S.t.length;$('pc').disabled=bz||!S.t.length;['bc','fm','add','go','cl'].forEach(i=>$(i).disabled=bz)}\n"
  "function draw(){let c=S.card;$('ci').innerHTML=c.ok?'<b class=\"g\">'+esc(c.name||'Карта')+'</b>, '+(c.mb/1000).toFixed(2)+' ГБ, '+c.fs+', кластер '+c.clk+' КБ<br>Свободно '+c.free+' МБ, хватит на '+ts(c.free/.857143)+' записи':S.busy&&S.ph==1?'Проверяю':'<b class=\"r\">Карта не готова</b>';\n"
  "$('st').innerHTML=c.s.map(x=>x[0]?'<div class=\"s\"><b class=\"'+['','g','r','y'][x[0]]+'\">'+['','✓','✕','!'][x[0]]+'</b><span>'+esc(x[1])+'</span></div>':'').join('');\n"
  "$('fr').innerHTML=S.fmt?'<span class=\"'+(S.fmt==1?'g':'r')+'\">'+esc(S.fmsg)+'</span>':'';plan();progress(0)}\n"
  "$('dl').onclick=async()=>{let b=$('dl'),L=['ОБЩИЙ ОТЧЁТ: тесты карт для DSO138, скетч 1.0','Скачан '+new Date().toLocaleString('ru-RU')],c=S.card,by={};b.disabled=true;\n"
  "L.push('ESP: '+S.idf+', свободно памяти '+S.heap+' байт, причина запуска '+S.rst,'Тестов в журнале: '+LOG.length,'');\n"
  "LOG.forEach(q=>{let k=cn(q.r.name,q.r.mb)+', производитель '+q.mid+', серийный '+q.sn.toString(16);(by[k]=by[k]||[]).push(q)});\n"
  "L.push('=== ПО КАРТАМ ===');for(let k in by){let a=by[k];L.push(k,'  тестов '+a.length+', чисто '+a.filter(q=>good(q.r)).length);\n"
  "[0,1,2].forEach(s=>{let z=a.filter(q=>q.r.slot==s&&q.r.st==2).map(q=>q.r);if(z.length)L.push('  '+NM[s]+': '+z.length+' шт, скорость средняя '+Math.round(z.reduce((x,r)=>x+r.avg,0)/z.length)+' КБ/с, самая низкая '+Math.min(...z.map(r=>r.vmin))+' КБ/с, самая долгая запись '+(Math.max(...z.map(r=>r.pmax))/10).toFixed(0)+' мс, потеряно всего '+kb(z.reduce((x,r)=>x+r.lost,0))+' КБ')})}\n"
  "L.push('','КАРТА СЕЙЧАС: '+(c.ok?cn(c.name,c.mb)+', '+c.fs+', кластер '+c.clk+' КБ, свободно '+c.free+' МБ':'не готова'));c.s.forEach(x=>{if(x[0])L.push('  '+['','ок','ОШИБКА','внимание'][x[0]]+': '+x[1])});\n"
  "const ST=['','идёт','закончен','остановлен вручную','не прошёл','прерван перезапуском'];let no=0;\n"
  "for(let i=0;i<LOG.length;i++){let q=LOG[i],r=q.r,d=null;b.textContent='Собираю '+(i+1)+' из '+LOG.length;for(let k=0;k<3&&!d;k++)try{d=await rec(q.n)}catch(e){await new Promise(z=>setTimeout(z,700))}\n"
  "L.push('','=== № '+q.n+', '+(q.when?new Date(q.when*1000).toISOString().slice(0,19).replace('T',' '):'время неизвестно')+' ===','Карта: '+r.name+' '+r.mb+' МБ, производитель '+q.mid+', серийный '+q.sn.toString(16)+', '+q.fs+', кластер '+q.clk+' КБ, свободно '+q.free+' МБ',\n"
  "'Тест: '+NM[r.slot]+', '+r.khz/1000+' МГц, задано '+r.dur+' с, прошло '+(r.ms/1000).toFixed(1)+' с, сверка '+(r.ver?'да':'нет'),'Состояние: '+ST[r.st]+(r.st==5?', причина '+r.rst:'')+(q.bad?', ЗАПИСЬ ПОВРЕЖДЕНА':''),'Итог: '+verdict(r).replace(/<[^>]+>/g,''),\n"
  "'Записано '+r.done+' блоков из '+r.total+' по 8 КБ','Скорость КБ/с: средняя '+r.avg+', самая низкая '+r.vmin+', чтение '+r.rspd,'Долгая запись '+(r.pmax/10).toFixed(1)+' мс; дольше 50 мс: '+r.p50+', 100 мс: '+r.p100+', 200 мс: '+r.p200,\n"
  "'Буфер '+r.fmax+' из '+r.buf+' байт','Потеряно '+r.lost+' байт, разрывов '+r.nlost,'Ошибок записи '+r.werr+', не записано блоков '+r.wbad,'Сверено блоков '+r.vdone+', плохих '+r.vbad+', ошибок чтения '+r.verr,'Сообщение: '+(r.err||'нет'));\n"
  "if(d)L.push('Шаг графика '+r.bin+' мс','Буфер, %: '+d.h[0].map(x=>x/10).join(' '),'Долгая запись, мс: '+d.h[1].join(' '),'Скорость, КБ/с: '+d.h[2].join(' '));else{no++;L.push('ГРАФИКИ НЕ ПРОЧИТАЛИСЬ')}}\n"
  "b.textContent='Скачать отчёт';b.disabled=false;if(no)alert('Связь прерывалась: у '+no+' тестов в отчёте нет графиков. Цифры есть все.');\n"
  "let a=document.createElement('a');a.href=URL.createObjectURL(new Blob(['\\ufeff'+L.join('\\r\\n')],{type:'text/plain;charset=utf-8'}));a.download='otchet_karta.txt';document.body.appendChild(a);a.click();a.remove()};\n"
  "window.onresize=()=>{let q=LOG.find(x=>x.n==view)||LOG[LOG.length-1];if(q||S)charts(q?q.r:S.r)};\n"
  "let clock=0;\n"
  "async function poll(){if(lock)return;lock=1;try{let ac=new AbortController(),t=setTimeout(()=>ac.abort(),4000);S=await(await fetch('/s',{signal:ac.signal})).json();clearTimeout(t);let was=fail>2;fail=0;lastOk=Date.now();$('net').style.display='none';\n"
  "if(!clock||was){clock=1;let d=new Date();post('/time?t='+Math.floor(d/1000-d.getTimezoneOffset()*60)).catch(()=>{})}\n"
  "draw();await log();if(!have)table();mark();tick++;await result()}\n"
  "catch(e){if(++fail>1){let off=S&&S.busy&&S.mode&&tasks().slice(S.mode==1?0:S.idx).some(t=>t[0]==1);$('net').style.display='block';\n"
  "$('net').textContent=off?'Идут тесты без Wi-Fi, сеть DSO-KARTA пока выключена. Когда она появится, подключись к ней, страница продолжит сама.':'Нет связи с ESP. Проверь, что ты в сети DSO-KARTA.';if(off)progress((Date.now()-lastOk)/1000)}}lock=0}\n"
  "setInterval(poll,1000);poll();\n"
  "</script></body></html>\n";
/* Тест карты памяти для самописца DSO138. ESP32 DevKit, своя страница по Wi-Fi. */

/* ---------- журнал: один тест на сектор флеша 4 КБ, самые старые затираются ---------- */
#define LMAGIC 0x4C4F4735u
static_assert(sizeof(rec_t) <= 4096, "rec_t");
static const esp_partition_t *lp;
static const uint8_t *lmap;              /* журнал читается прямо из флеша, без остановки ядер */
static uint32_t lcap, lnext = 1;

static uint32_t sum(const res_t *q)
{
    uint32_t h = 2166136261u; const uint8_t *p = (const uint8_t *)q;
    for (size_t i = 0; i < sizeof *q; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}
static const rec_t *log_get(uint32_t n)
{
    if (!lcap || !n || n >= lnext) return NULL;
    const rec_t *q = (const rec_t *)(lmap + n % lcap * 4096);
    return q->magic == LMAGIC && q->seq == n ? q : NULL;
}
static uint32_t log_first(void) { return lnext > lcap ? lnext - lcap : 1; }
static uint32_t log_count(void)
{
    uint32_t c = 0;
    for (uint32_t n = log_first(); n < lnext; n++) if (log_get(n)) c++;
    return c;
}
static void log_init(void)
{
    lp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
    if (!lp) lp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, NULL);
    if (!lp) lp = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, NULL);
    if (!lp || lp->size < 65536) return;
    uint32_t sz = lp->size > 0x100000 ? 0x100000 : lp->size & ~0xFFFu;
    const void *p = NULL;
#if ESP_IDF_VERSION_MAJOR >= 5
    esp_partition_mmap_handle_t h;
    if (esp_partition_mmap(lp, 0, sz, ESP_PARTITION_MMAP_DATA, &p, &h)) return;
#else
    spi_flash_mmap_handle_t h;
    if (esp_partition_mmap(lp, 0, sz, SPI_FLASH_MMAP_DATA, &p, &h)) return;
#endif
    lmap = (const uint8_t *)p; lcap = sz / 4096;
    for (uint32_t i = 0; i < lcap; i++) {
        const rec_t *q = (const rec_t *)(lmap + i * 4096);
        if (q->magic == LMAGIC && q->seq % lcap == i && q->seq >= lnext && q->seq != 0xFFFFFFFF) lnext = q->seq + 1;
    }
}
static void log_add(void)
{
    if (!lcap) return;
    rec_t *q = (rec_t *)calloc(1, sizeof(rec_t));
    if (!q) return;
    q->magic = LMAGIC; q->seq = lnext;
    time_t t = time(NULL);
    q->when = t > 1700000000 ? t : 0;
    q->sn = K.r.sn; q->freemb = C.freemb; q->clk = C.clk; q->mid = K.r.mid; memcpy(q->fs, C.fs, 8);
    q->r = K.r; q->crc = sum(&q->r);
    uint32_t o = lnext % lcap * 4096;
    if (!esp_partition_erase_range(lp, o, 4096) && !esp_partition_write(lp, o, q, sizeof *q)) lnext++;
    free(q);
}
static void log_clear(void)
{
    for (uint32_t i = 0; i < lcap; i++)
        if (((const rec_t *)(lmap + i * 4096))->magic != 0xFFFFFFFF) esp_partition_erase_range(lp, i * 4096, 4096);
    lnext = 1;
}

/* ---------- план: список хранится в nvs, ход выполнения в K ---------- */
static void plan_save(void)
{
    nvs_handle_t h;
    if (nvs_open("karta", NVS_READWRITE, &h)) return;
    nvs_set_blob(h, "plan", K.t, sizeof K.t); nvs_set_u8(h, "n", K.n);
    nvs_commit(h); nvs_close(h);
}
static void plan_load(void)
{
    nvs_handle_t h;
    size_t z = sizeof K.t;
    uint8_t n = 0;
    if (nvs_open("karta", NVS_READONLY, &h)) return;
    if (!nvs_get_u8(h, "n", &n) && !nvs_get_blob(h, "plan", K.t, &z) && z == sizeof K.t && n <= NT) K.n = n;
    nvs_close(h);
    for (int i = 0; i < K.n; i++) K.t[i].ok = K.t[i].bad = 0;
}
static task_t *task(void) { return K.mode == 1 ? &K.one : &K.t[K.idx]; }
/* итог теста: в журнал, в счётчик задачи, и к следующей */
static void next(void)
{
    const res_t *q = &K.r;
    log_add();
    if (q->state == RS_DONE && !q->lost && !q->werr && !q->wbad && !q->vbad && !q->verr) task()->ok++; else task()->bad++;
    if (K.mode == 1) { K.mode = 0; return; }
    if (++K.rep >= task()->times) { K.rep = 0; K.idx++; }
    if (K.idx >= K.n) { K.mode = 0; snprintf(K.msg, sizeof K.msg, "План выполнен"); }
}

/* ---------- исполнитель ---------- */
enum { J_CHECK, J_FORMAT, J_RUN };
static volatile bool busy, wifi_on, want_wifi, job;
static volatile uint8_t jkind;
static TaskHandle_t work;
static uint8_t rst;
static uint32_t kcheck = 10000;

static void run_queue(void)
{
    while (K.mode) {
        task_t t = *task();
        if (t.slot == SL_NOWIFI && want_wifi) {        /* чистая память только после перезапуска */
            vTaskDelay(pdMS_TO_TICKS(1500));           /* страница успеет узнать, что будет дальше */
            if (stop_all) { K.mode = 0; snprintf(K.msg, sizeof K.msg, "Остановлено вручную"); break; }
            K.r.state = RS_NONE;
            esp_restart();
        }
        if (t.slot != SL_NOWIFI && !wifi_on) {
            want_wifi = true;
            while (!wifi_on) vTaskDelay(20);
        }
        req_t q;
        q.slot = t.slot; q.verify = t.verify; q.khz = t.khz; q.dur = t.dur;
        run_test(&q);
        int plan = K.mode == 2;
        next();
        if (stop_all) { K.mode = 0; snprintf(K.msg, sizeof K.msg, "Остановлено вручную"); }
        else if (plan && K.mode && !C.ok) { K.mode = 0; snprintf(K.msg, sizeof K.msg, "План остановлен: карта не отвечает"); }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    want_wifi = true;
}
static void worker(void *a)
{
    if (K.mode) run_queue();
    else { want_wifi = true; card_check(kcheck); }
    busy = false;
    for (;;) {
        while (!job) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   /* чужие уведомления не запускают тест */
        job = false;
        if (jkind == J_FORMAT) run_format(kcheck);
        else if (jkind == J_RUN) run_queue();
        else card_check(kcheck);
        busy = false;
    }
}
static void ledt(void *a)
{
    for (int n = 0;; n++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        int p = phase == PH_WRITE ? n & 1 : phase == PH_VERIFY ? (n / 5) & 1 : phase ? (n / 2) & 1 : wifi_on ? n % 20 == 0 : 1;
        gpio_set_level(G(PIN_LED), p);
        if (!wifi_on && busy && !gpio_get_level(G(PIN_BTN))) { stop_all = true; stop_req = true; }
    }
}

/* ---------- страница ---------- */
static esp_err_t h_root(httpd_req_t *r)
{
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    return httpd_resp_send(r, index_html, HTTPD_RESP_USE_STRLEN);
}
static char out[1700];
#define SEND(...) do { int n_ = snprintf(out, sizeof out, __VA_ARGS__); \
    if (httpd_resp_send_chunk(r, out, n_ < (int)sizeof out ? n_ : sizeof out - 1)) return ESP_FAIL; } while (0)
#define U(x) (unsigned)(x)
static esp_err_t send_res(httpd_req_t *r, const res_t *q)
{
    SEND("{\"st\":%u,\"slot\":%u,\"ver\":%u,\"rst\":%u,\"khz\":%u,\"dur\":%u,\"bin\":%u,\"ms\":%u,\"total\":%u,\"done\":%u,"
         "\"avg\":%u,\"vmin\":%u,\"now\":%u,\"pmax\":%u,\"p50\":%u,\"p100\":%u,\"p200\":%u,\"buf\":%u,\"fnow\":%u,\"fmax\":%u,",
         q->state, q->slot, q->verify, q->rst, U(q->khz), U(q->dur), U(q->bin_ms), U(q->ms), U(q->total), U(q->done),
         U(q->avg), U(q->vmin), U(q->now), U(q->pmax), U(q->p50), U(q->p100), U(q->p200), U(q->buf), U(q->fnow), U(q->fmax));
    SEND("\"lost\":%u,\"nlost\":%u,\"werr\":%u,\"wbad\":%u,\"vdone\":%u,\"vbad\":%u,\"verr\":%u,\"rspd\":%u,\"name\":\"%s\",\"mb\":%u,\"err\":\"%s\"}",
         U(q->lost), U(q->nlost), U(q->werr), U(q->wbad), U(q->vdone), U(q->vbad), U(q->verr), U(q->rspd), q->name, U(q->mb), q->err);
    return ESP_OK;
}
static esp_err_t json(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    return httpd_resp_set_hdr(r, "Cache-Control", "no-store");
}
static esp_err_t send_task(httpd_req_t *r, const task_t *t, const char *sep)
{
    SEND("%s[%u,%u,%u,%u,%u,%u,%u]", sep, t->slot, U(t->dur), U(t->khz / 1000), t->verify, t->times, t->ok, t->bad);
    return ESP_OK;
}
static esp_err_t h_stat(httpd_req_t *r)
{
    json(r);
    SEND("{\"ph\":%u,\"busy\":%d,\"rst\":%u,\"heap\":%u,\"idf\":\"%s\",\"fmt\":%u,\"fmsg\":\"%s\",\"card\":{\"ok\":%d,\"name\":\"%s\",\"mid\":%u,\"sn\":%u,\"mb\":%u,\"free\":%u,\"fs\":\"%s\",\"clk\":%u,\"s\":[",
         phase, busy, rst, U(esp_get_free_heap_size()), esp_get_idf_version(), fmt_st, fmt_msg, C.ok, C.name, C.mid, U(C.sn), U(C.mb), U(C.freemb), C.fs, U(C.clk));
    for (int i = 0; i < NSTEP; i++) SEND("%s[%u,\"%s\"]", i ? "," : "", C.s[i].st, C.s[i].t);
    SEND("]},\"mode\":%u,\"idx\":%u,\"rep\":%u,\"msg\":\"%s\",\"last\":%u,\"cap\":%u,\"one\":", K.mode, K.idx, K.rep, K.msg, U(lnext - 1), U(lcap));
    if (send_task(r, &K.one, "")) return ESP_FAIL;
    SEND(",\"t\":[");
    for (int i = 0; i < K.n; i++) if (send_task(r, &K.t[i], i ? "," : "")) return ESP_FAIL;
    SEND("],\"r\":");
    if (send_res(r, &K.r)) return ESP_FAIL;
    SEND("}");
    return httpd_resp_send_chunk(r, NULL, 0);
}
static int arg(httpd_req_t *r, const char *k, int def)
{
    char qs[100], v[12];
    if (httpd_req_get_url_query_str(r, qs, sizeof qs) || httpd_query_key_value(qs, k, v, sizeof v)) return def;
    return atoi(v);
}
static esp_err_t send_hist(httpd_req_t *r, const res_t *q)
{
    const uint16_t *a[3] = { q->hf, q->hp, q->hs };
    int nh = q->nh > NH ? NH : q->nh;
    for (int k = 0; k < 3; k++) {
        SEND(k ? "],[" : "[[");
        for (int j = 0; j < nh; ) {
            int n = 0;
            for (; j < nh && n < (int)sizeof out - 10; j++) n += snprintf(out + n, sizeof out - n, "%s%u", j ? "," : "", a[k][j]);
            if (httpd_resp_send_chunk(r, out, n)) return ESP_FAIL;
        }
    }
    SEND("]]");
    return ESP_OK;
}
static esp_err_t h_hist(httpd_req_t *r)
{
    json(r);
    if (send_hist(r, &K.r)) return ESP_FAIL;
    return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t send_rec(httpd_req_t *r, const rec_t *q, const char *sep)
{
    SEND("%s{\"n\":%u,\"when\":%u,\"sn\":%u,\"mid\":%u,\"free\":%u,\"clk\":%u,\"fs\":\"%s\",\"bad\":%d,\"r\":",
         sep, U(q->seq), U(q->when), U(q->sn), U(q->mid), U(q->freemb), U(q->clk), q->fs, q->crc != sum(&q->r));
    if (send_res(r, &q->r)) return ESP_FAIL;
    SEND("}");
    return ESP_OK;
}
/* журнал: без номера все записи подряд без графиков, с номером одна запись с графиками */
static esp_err_t h_log(httpd_req_t *r)
{
    int n = arg(r, "n", 0), from = arg(r, "from", 0);
    json(r);
    if (n > 0) {
        const rec_t *q = log_get(n);
        if (!q) { SEND("null"); }
        else {
            if (send_rec(r, q, "")) return ESP_FAIL;
            SEND("\n");
            if (send_hist(r, &q->r)) return ESP_FAIL;
        }
    } else {
        SEND("[");
        const char *sep = "";
        for (uint32_t i = log_first(); i < lnext; i++) {
            const rec_t *q = (int)i < from ? NULL : log_get(i);
            if (!q) continue;
            if (send_rec(r, q, sep)) return ESP_FAIL;
            sep = ",";
        }
        SEND("]");
    }
    return httpd_resp_send_chunk(r, NULL, 0);
}
static esp_err_t ok(httpd_req_t *r, const char *s)
{
    httpd_resp_set_type(r, "text/plain; charset=utf-8");
    return httpd_resp_sendstr(r, s);
}
static void args_task(httpd_req_t *r, task_t *t)
{
    int k = arg(r, "mhz", 20), d = arg(r, "dur", 60), s = arg(r, "slot", 0), x = arg(r, "times", 1);
    memset(t, 0, sizeof *t);
    t->slot = s < 0 || s >= SL_N ? 0 : s;
    t->verify = arg(r, "ver", 1) != 0;
    t->khz = k == 4 ? 4000 : k == 10 ? 10000 : 20000;
    t->dur = t->slot == SL_MAX ? 20 : d < 5 ? 5 : d > 3600 ? 3600 : d;
    t->times = x < 1 ? 1 : x > 50 ? 50 : x;
}
/* k: 0 проверить карту, 1 форматировать, 2 один тест, 3 весь план */
static esp_err_t h_go(httpd_req_t *r)
{
    if (busy) return ok(r, "Уже идёт работа, подожди или нажми Стоп");
    int k = arg(r, "k", 0), m = arg(r, "mhz", 20);
    if (k == 3 && !K.n) return ok(r, "План пустой, сначала добавь задачи");
    kcheck = m == 4 ? 4000 : m == 10 ? 10000 : 20000;
    stop_all = false; stop_req = false;
    K.msg[0] = 0;
    if (k == 2) { args_task(r, &K.one); K.one.times = 1; K.mode = 1; }
    if (k == 3) { for (int i = 0; i < K.n; i++) K.t[i].ok = K.t[i].bad = 0; K.idx = K.rep = 0; K.mode = 2; }
    jkind = k == 1 ? J_FORMAT : k >= 2 ? J_RUN : J_CHECK;
    busy = true;
    esp_err_t e = ok(r, "ok");
    job = true;
    xTaskNotifyGive(work);
    return e;
}
static esp_err_t h_stop(httpd_req_t *r) { if (arg(r, "all", 1)) stop_all = true; stop_req = true; return ok(r, "ok"); }
static esp_err_t h_plan(httpd_req_t *r)
{
    if (busy) return ok(r, "План можно менять, когда ничего не запущено");
    int d = arg(r, "del", -1);
    if (arg(r, "clear", 0)) K.n = 0;
    else if (d >= 0) { if (d < K.n) { memmove(&K.t[d], &K.t[d + 1], (K.n - d - 1) * sizeof(task_t)); K.n--; } }
    else { if (K.n >= NT) return ok(r, "В плане уже 24 задачи, больше не помещается"); args_task(r, &K.t[K.n]); K.n++; }
    for (int i = 0; i < K.n; i++) K.t[i].ok = K.t[i].bad = 0;
    K.idx = K.rep = 0; K.msg[0] = 0;
    plan_save();
    return ok(r, "ok");
}
static esp_err_t h_clear(httpd_req_t *r)
{
    if (busy) return ok(r, "Сначала дождись конца теста или останови его");
    log_clear();
    memset(&K.r, 0, sizeof K.r);
    return ok(r, "ok");
}
static esp_err_t h_time(httpd_req_t *r)      /* часов у ESP нет, время даёт браузер */
{
    int t = arg(r, "t", 0);
    if (t > 1700000000) { struct timeval v; v.tv_sec = t; v.tv_usec = 0; settimeofday(&v, NULL); }
    return ok(r, "ok");
}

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
    h.core_id = 0; h.stack_size = 6144; h.max_open_sockets = 4; h.lru_purge_enable = true; h.max_uri_handlers = 12;
    httpd_handle_t s = NULL;
    ESP_ERROR_CHECK(httpd_start(&s, &h));
    static const struct { const char *p; httpd_method_t m; esp_err_t (*h)(httpd_req_t *); } u[] = {
        { "/", HTTP_GET, h_root }, { "/s", HTTP_GET, h_stat }, { "/h", HTTP_GET, h_hist },
        { "/go", HTTP_POST, h_go }, { "/stop", HTTP_POST, h_stop }, { "/log", HTTP_GET, h_log },
        { "/plan", HTTP_POST, h_plan }, { "/clear", HTTP_POST, h_clear }, { "/time", HTTP_POST, h_time },
    };
    for (int i = 0; i < 9; i++) {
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
    if (nvs_flash_init()) { nvs_flash_erase(); nvs_flash_init(); }
    log_init();
    if (K.magic != MAGIC || rst == ESP_RST_POWERON || K.n > NT || K.idx > NT) {
        memset(&K, 0, sizeof K); K.magic = MAGIC;
        plan_load();
    }
    if (K.r.state == RS_RUN) {            /* прошлый тест оборвался: записать и идти дальше */
        K.r.state = RS_RESET; K.r.rst = rst;
        if (K.mode) next();
    }
    gpio_reset_pin(G(PIN_LED)); gpio_set_direction(G(PIN_LED), GPIO_MODE_OUTPUT);
    gpio_reset_pin(G(PIN_BTN)); gpio_set_direction(G(PIN_BTN), GPIO_MODE_INPUT); gpio_pullup_en(G(PIN_BTN));

    busy = true;                          /* worker сам продолжит план или проверит карту */
    xTaskCreatePinnedToCore(ledt, "led", 2048, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(worker, "work", 6144, NULL, 6, &work, 1);
    while (!want_wifi) vTaskDelay(20);
    wifi_start();
}

void loop() { vTaskDelete(NULL); }
