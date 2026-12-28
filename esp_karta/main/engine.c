/* Тест карты: поток как от DSO138 через кольцевой буфер прямо на сектора
   заранее подготовленного непрерывного файла. */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "ff.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define FN "0:/DSOTEST.BIN"
#define SPC (CH / 512)
#define MAXN 48
#define now() esp_timer_get_time()

card_t C;
static sdmmc_card_t *card;
static bool bus;

#define STEP(i, s, ...) do { C.s[i].st = s; snprintf(C.s[i].t, sizeof C.s[i].t, __VA_ARGS__); } while (0)

static void umount(void)
{
    if (card) { esp_vfs_fat_sdcard_unmount("/sd", card); card = NULL; }
    if (bus) { spi_bus_free(SPI2_HOST); bus = false; }
}
static esp_err_t mount(uint32_t khz)
{
    spi_bus_config_t b = { .mosi_io_num = PIN_MOSI, .miso_io_num = PIN_MISO, .sclk_io_num = PIN_CLK,
                           .quadwp_io_num = -1, .quadhd_io_num = -1, .max_transfer_sz = 4096 };
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO);
    if (e) return e;
    bus = true;
    sdmmc_host_t h = SDSPI_HOST_DEFAULT();
    h.slot = SPI2_HOST; h.max_freq_khz = khz;
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
    d.host_id = SPI2_HOST; d.gpio_cs = PIN_CS;
    esp_vfs_fat_mount_config_t m = { .format_if_mount_failed = false, .max_files = 2 };
    gpio_pullup_en(PIN_MISO); gpio_pullup_en(PIN_CS); gpio_pullup_en(PIN_MOSI);
    e = esp_vfs_fat_sdspi_mount("/sd", &h, &d, &m, &card);
    if (e) { card = NULL; umount(); }
    gpio_pullup_en(PIN_MISO);
    return e;
}
bool card_check(uint32_t khz)
{
    uint8_t old = phase;
    phase = PH_PROBE;
    umount();
    memset(&C, 0, sizeof C);
    bool ok = false;
    if (probe_lines()) {
        esp_err_t e = mount(khz);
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
            int f = 0; sdspi_host_get_real_freq(card->host.slot, &f);
            STEP(4, 1, "Карта работает на %d.%d МГц", f / 1000, f % 1000 / 100);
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

/* ---------- буфер ---------- */
static uint8_t *q[MAXN], *base[MAXN];
static int N, nbase;
static void pool_free(void) { while (nbase) free(base[--nbase]); N = 0; }
static void pool_alloc(uint32_t reserve)
{
    pool_free();
    for (uint32_t sz = CH * 4; sz >= CH; sz /= 2)
        while (N + sz / CH <= MAXN && heap_caps_get_free_size(MALLOC_CAP_DMA) > reserve + sz) {
            uint8_t *p = heap_caps_malloc(sz, MALLOC_CAP_DMA);
            if (!p) break;
            base[nbase++] = p;
            for (uint32_t o = 0; o < sz; o += CH) q[N++] = p + o;
        }
}

static uint32_t seed;
static inline uint32_t pat(uint32_t n) { return (n + 1) * 2654435761u ^ seed; }
static IRAM_ATTR void fill(uint8_t *b, uint32_t n)
{
    uint32_t v = pat(n), *w = (uint32_t *)b;
    for (int i = 0; i < CH / 4; i++) { w[i] = v; v = v * 1664525u + 1013904223u; }
}
static IRAM_ATTR bool same(const uint8_t *b, uint32_t n)
{
    uint32_t v = pat(n); const uint32_t *w = (const uint32_t *)b;
    for (int i = 0; i < CH / 4; i++) { if (w[i] != v) return false; v = v * 1664525u + 1013904223u; }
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
            if (head - tail < N - 1) { fill(q[head % N], head); head++; gap = false; xTaskNotifyGive(writer); }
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
#define FAILK(...) do { if (!R->err[0]) snprintf(R->err, sizeof R->err, __VA_ARGS__); goto bad; } while (0)
#define FAIL(...) do { snprintf(R->err, sizeof R->err, __VA_ARGS__); goto bad; } while (0)

void run_test(const req_t *rq)
{
    static FIL fil;
    cur = rq->slot;
    R = &K.r[cur];
    memset(R, 0, sizeof *R);
    R->state = RS_RUN; R->wifi = rq->wifi; R->verify = rq->verify; R->khz = rq->khz; R->dur = rq->dur;
    R->bin_ms = rq->dur * 1000 / NH; if (R->bin_ms < 1000) R->bin_ms = 1000;
    bool maxm = cur == SL_MAX, made = false;
    stop_req = false; bb = bt = tb = tt = 0; bp = 0; binfill = 0;

    if (!card_check(rq->khz)) FAIL("Карта не готова, смотри шаги проверки");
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
    x = f_expand(&fil, need, 1);
    uint32_t s0 = 0;
    if (!x) { fs = fil.obj.fs; s0 = fs->database + (fil.obj.sclust - 2) * fs->csize; }
    FRESULT y = f_close(&fil);
    if (x == FR_DENIED) FAIL("Нет сплошного свободного куска %u МБ: удали с карты лишние файлы", (unsigned)(need / 1000000));
    if (x || y) FAIL("Место под файл не выделилось (код %d)", x ? x : y);
    if (stop_req) goto stopped;

    pool_alloc(rq->wifi ? 40000 : 20000);
    if (N < 4 || q[3] != q[0] + 3 * CH) FAIL("Не хватило памяти под буфер");
    R->buf = (N - 1) * CH;
    seed = esp_random();
    head = tail = 0;
    writer = xTaskGetCurrentTaskHandle();
    ulTaskNotifyTake(pdTRUE, 0);
    phase = PH_WRITE;
    t0 = now();
    uint32_t badrow = 0;
    if (maxm) {
        while (R->done + 4 <= R->total && !stop_req && now() - t0 < rq->dur * 1000000LL) {
            for (int i = 0; i < 4; i++) fill(q[i], R->done + i);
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
            while (n < 4 && n < a && k + n < N && q[k + n] == q[k] + n * CH) n++;
            int64_t t = now();
            bool ok = put(s0 + tail * SPC, q[k], n * SPC);
            account(n * CH, now() - t);
            if (!ok) R->wbad += n;
            badrow = ok ? 0 : badrow + 1;
            tail += n; R->done = tail;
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
            while (n < 4 && i + n < R->done && n < N && q[n] == q[0] + n * CH) n++;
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
        halted = stop_req;
    }
stopped:
    R->state = stop_req ? RS_STOP : RS_DONE;
    goto end;
bad:
    R->state = RS_FAIL;
end:
    pool_free();
    phase = PH_CLEAN;
    if (made && card) f_unlink(FN);
    umount();
    phase = PH_IDLE;
}
