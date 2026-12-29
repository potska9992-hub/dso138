/* Карта памяти по SPI: проверка, форматирование, непрерывный файл. Взято из проверенного теста карты (папка karta).
   Подключение, прошивка узнаёт его сама:
   родной режим SD, быстрый:  1-D26  2-D15  3-GND  4-3V3  5-D14  6-GND  7-D2, между D2 и 3V3 резистор 1 кОм
   прежнее, SPI:              1-D26  2-D13  3-GND  4-3V3  5-D14  6-GND  7-D27 */
#pragma once
#define G(n) ((gpio_num_t)(n))
#define PIN_CS   PIN_SDCS
#define PIN_MOSI 13
#define PIN_CLK  14
#define PIN_MISO 27
#define SD_KHZ   20000
#define CH       8192u        /* кусок буфера */
#define SPC      (CH / 512)
#define MAXN     28           /* буфер до 160 КБ */
#define POOLOK   17           /* меньше 128 КБ для записи мало */
#define FN       "0:/DSOTEST.BIN"
#define NSTEP 6
typedef struct { uint8_t st; char t[150]; } step_t;   /* 0 не дошли, 1 ок, 2 ошибка, 3 замечание */
typedef struct {
    step_t   s[NSTEP];
    bool     ok;
    char     name[8], fs[8];
    uint8_t  mid;
    uint32_t sn, mb, freemb, clk;
} card_t;
static card_t C;
static sdmmc_card_t *card;
static bool bus;
static bool sdm;                              /* карта в родном режиме SD */
static uint32_t cKhz;                         /* частота, на которой работаем */
static uint32_t sdMax = 40000;                /* после ошибок на 40 МГц остаётся 20 */
#define STEP(i, st_, ...) do { C.s[i].st = st_; snprintf(C.s[i].t, sizeof C.s[i].t, __VA_ARGS__); } while (0)
static const gpio_num_t pin[4] = { G(PIN_CS), G(PIN_MOSI), G(PIN_CLK), G(PIN_MISO) };
static const char *cnm[4] = { "1 (D26)", "2 (D13)", "5 (D14)", "7 (D27)" };
#define CHALF 3   /* мкс на полтакта */

static uint8_t xfer(uint8_t v)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        gpio_set_level(G(PIN_MOSI), v >> 7); v <<= 1;
        esp_rom_delay_us(CHALF); gpio_set_level(G(PIN_CLK), 1);
        r = r << 1 | gpio_get_level(G(PIN_MISO));
        esp_rom_delay_us(CHALF); gpio_set_level(G(PIN_CLK), 0);
    }
    return r;
}
static uint8_t crc7(const uint8_t *p, int n)
{
    uint8_t c = 0;
    while (n--) { uint8_t d = *p++; for (int i = 0; i < 8; i++) { c <<= 1; if ((d ^ c) & 0x80) c ^= 9; d <<= 1; } }
    return c << 1 | 1;
}
static uint8_t sdcmd(uint8_t c, uint32_t a, uint8_t *ex, int n)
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

static bool probe_lines(void)
{
    uint8_t ex[4], r = 0xFF;
    /* 0: замыкания */
    for (int i = 0; i < 4; i++) in_up(pin[i]);
    vTaskDelay(pdMS_TO_TICKS(3));
    STEP(0, 1, "Замыканий не видно");
    int low = -1;
    for (int i = 0; i < 4; i++) if (!gpio_get_level(pin[i])) low = i;
    if (low >= 0) STEP(0, 3, "Контакт %s прижат к земле: проверь замыкание", cnm[low]);
    else for (int i = 0; i < 3; i++) {
        gpio_set_level(pin[i], 0); gpio_set_direction(pin[i], GPIO_MODE_OUTPUT);
        esp_rom_delay_us(50);
        for (int j = i + 1; j < 4; j++)
            if (!(i == 0 && j == 3) && !gpio_get_level(pin[j]))
                STEP(0, 3, "Похоже, контакты %s и %s замкнуты между собой", cnm[i], cnm[j]);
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
        r = sdcmd(0, 0, NULL, 0);
        if (r == 0) zeros++;
        if (r != 1) vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (r != 1) {
        if (r == 0xFF) STEP(1, 2, "Карта молчит. Проверь: вставлена ли, 3.3 В на 4, земля на 3, провода 2 на D15, 7 на D2, 5 на D14, 1 на D26, резистор D2 - 3V3");
        else if (zeros) STEP(1, 2, "На контакте 7 всё время 0: замыкание на землю или карта зависла. Выдерни USB на 3 секунды");
        else STEP(1, 2, "Ответ с мусором (0x%02X): плохой контакт или помехи, проверь землю и провод 5", r);
        return false;
    }
    STEP(1, 1, "Сброс принят, карта в режиме SPI");
    /* 2: питание */
    bool v2 = false;
    r = sdcmd(8, 0x1AA, ex, 4);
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
    do { sdcmd(55, 0, NULL, 0); r = sdcmd(41, v2 ? 0x40000000 : 0, NULL, 0); if (r) vTaskDelay(pdMS_TO_TICKS(10)); }
    while (r && esp_timer_get_time() - t0 < 2000000);
    int ms = (esp_timer_get_time() - t0) / 1000;
    if (r) { STEP(3, 2, "Карта не готова за 2 секунды (0x%02X): похоже на слабое питание, добавь 10 мкФ между 4 и 3", r); return false; }
    STEP(3, 1, "Карта готова через %d мс", ms);
    return true;
}
static void umnt(void)
{
    if (card) { esp_vfs_fat_sdcard_unmount("/sd", card); card = NULL; }
    if (bus) { spi_bus_free(SPI2_HOST); bus = false; }
}
static void sd_cfg(sdmmc_host_t *h, sdmmc_slot_config_t *s, uint32_t khz)
{
    sdmmc_host_t h0 = SDMMC_HOST_DEFAULT(); sdmmc_slot_config_t s0 = SDMMC_SLOT_CONFIG_DEFAULT();
    h0.flags = SDMMC_HOST_FLAG_1BIT; h0.max_freq_khz = khz; s0.width = 1; s0.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    *h = h0; *s = s0;
    /* контакт 1 должен быть высоким, иначе карта уйдёт в SPI; прежние провода не мешают */
    in_up(G(PIN_MOSI)); in_up(G(PIN_MISO));
    gpio_reset_pin(G(PIN_CS)); gpio_set_level(G(PIN_CS), 1); gpio_set_direction(G(PIN_CS), GPIO_MODE_OUTPUT);
}
static esp_err_t mnt_sd(uint32_t khz)
{
    sdmmc_host_t h; sdmmc_slot_config_t s; esp_vfs_fat_mount_config_t m;
    sd_cfg(&h, &s, khz);
    memset(&m, 0, sizeof m); m.max_files = 1;
    esp_err_t e = esp_vfs_fat_sdmmc_mount("/sd", &h, &s, &m, &card);
    if (e) { card = NULL; return e; }
    if (khz > 20000) {                        /* 40 МГц по проводам: прочитать 1 МБ, каждый блок проверяется контрольной суммой */
        void *b = heap_caps_malloc(4096, MALLOC_CAP_DMA);
        for (int i = 0; b && i < 256 && !e; i++) e = sdmmc_read_sectors(card, b, i * 8, 8);
        heap_caps_free(b);
        if (e) { umnt(); return ESP_ERR_INVALID_CRC; }
    }
    return e;
}
/* карта в этом режиме ответила: всё остальное уже не про провода */
static bool answered(esp_err_t e) { return !e || e == ESP_FAIL || e == ESP_ERR_NO_MEM; }
static esp_err_t mnt(uint32_t khz)
{
    spi_bus_config_t b;
    memset(&b, 0, sizeof b);
    b.mosi_io_num = PIN_MOSI; b.miso_io_num = PIN_MISO; b.sclk_io_num = PIN_CLK;
    b.quadwp_io_num = -1; b.quadhd_io_num = -1; b.max_transfer_sz = 4096;
    esp_err_t e = spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH1);
    if (e) return e;
    bus = true;
    sdmmc_host_t h = SDSPI_HOST_DEFAULT();
    h.slot = SPI2_HOST; h.max_freq_khz = khz;
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
    d.host_id = SPI2_HOST; d.gpio_cs = G(PIN_SDCS);
    esp_vfs_fat_mount_config_t m;
    memset(&m, 0, sizeof m);              /* сама карта никогда не форматируется */
    m.max_files = 1;                      /* файлы открываем напрямую, этот запас только ест память */
    gpio_pullup_en(G(PIN_MISO)); gpio_pullup_en(G(PIN_SDCS)); gpio_pullup_en(G(PIN_MOSI));
    e = esp_vfs_fat_sdspi_mount("/sd", &h, &d, &m, &card);
    if (e) { card = NULL; umnt(); }
    gpio_pullup_en(G(PIN_MISO));
    return e;
}
/* ---------- буфер ---------- */
/* Две части: обычная память, её карта берёт сама, и свободная память программ (IRAM). Вторую можно трогать
   только целыми словами по 4 байта, а на карту она идёт через промежуточный кусок bnc */
static uint8_t *cq[MAXN], *base[MAXN];
static bool cir[MAXN];                        /* этот кусок в памяти программ */
static int cN, nbase, cD;                     /* всего кусков, выделений, из них кусков в обычной памяти */
static uint8_t *bnc; static int bncN;         /* промежуточный кусок и его размер в кусках */
static int bootN;                             /* сколько кусков удалось взять сразу после включения */
#ifndef SIM
static bool in_iram(const void *p) { uint32_t a = (uint32_t)p; return a >= 0x40080000 && a < 0x400A0000; }
#define IRAM_CAP (MALLOC_CAP_EXEC | MALLOC_CAP_32BIT)
#endif
static void cp4(void *d, const void *s, uint32_t n)       /* только словами: volatile не даст заменить на memcpy */
{
    volatile uint32_t *a = (volatile uint32_t *)d; const volatile uint32_t *b = (const volatile uint32_t *)s;
    for (n /= 4; n; n--) *a++ = *b++;
}
static void zr4(void *d, uint32_t n) { volatile uint32_t *a = (volatile uint32_t *)d; for (n /= 4; n; n--) *a++ = 0; }
static void pool_free(void)
{
    while (nbase) heap_caps_free(base[--nbase]);
    if (bnc) heap_caps_free(bnc);
    bnc = NULL; bncN = 0; cN = cD = 0;
}
static uint32_t ram_free(void) { return heap_caps_get_free_size(MALLOC_CAP_DMA) / 1024; }
static uint32_t ram_big(void) { return heap_caps_get_largest_free_block(MALLOC_CAP_DMA) / 1024; }
/* Буфер берёт всё, кроме запаса для карты и остальных. Запас сначала занимаем цельными кусками и в конце
   отпускаем: одной суммы свободного мало, карте нужен большой неразорванный кусок. boot: ещё и под стеки задач */
static void pool_alloc(bool boot)
{
    static const uint16_t keep[] = { 20480, 8192, 6144, 4608, 9216, 9216 };
    void *g[6]; int ng = boot ? 6 : 4;
    uint8_t *ir[8]; int nir = 0;
    pool_free();
    while (nir < 8) {
        uint8_t *p = (uint8_t *)heap_caps_malloc(CH, IRAM_CAP);
        if (!p) break;
        if (!in_iram(p)) { heap_caps_free(p); break; }     /* это уже обычная память */
        ir[nir++] = p;
    }
    for (int i = 0; i < ng; i++) g[i] = heap_caps_malloc(keep[i], MALLOC_CAP_DMA);
    if (nir) for (bncN = 2; bncN; bncN--) if ((bnc = (uint8_t *)heap_caps_malloc(bncN * CH, MALLOC_CAP_DMA))) break;
    for (uint32_t sz = CH * 4; sz >= CH; sz /= 2)
        while (cN + sz / CH <= MAXN - 8 && heap_caps_get_free_size(MALLOC_CAP_DMA) > 3000 + sz) {
            uint8_t *p = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_DMA);
            if (!p) break;
            base[nbase++] = p;
            for (uint32_t o = 0; o < sz; o += CH) { cir[cN] = false; cq[cN++] = p + o; }
        }
    cD = cN;
    for (int i = 0; i < nir; i++) {
        if (!bnc || !cD) { heap_caps_free(ir[i]); continue; }
        base[nbase++] = ir[i]; cir[cN] = true; cq[cN++] = ir[i];
    }
    for (int i = 0; i < ng; i++) if (g[i]) heap_caps_free(g[i]);
    if (boot) bootN = cN;
}

/* большой кусок для чтения подряд: берём из буфера, если он занят заранее; *n сколько там кусков по 8 КБ */
static uint8_t *bigb;
static uint8_t *big_get(int *n)
{
    if (cN) { int k = 1; while (k < 4 && k < cD && cq[k] == cq[0] + k * CH) k++; *n = k; return cq[0]; }
    for (*n = 4; *n; *n /= 2) if ((bigb = (uint8_t *)heap_caps_malloc(*n * CH, MALLOC_CAP_DMA))) return bigb;
    return NULL;
}
static void big_free(void) { if (bigb) heap_caps_free(bigb); bigb = NULL; }
static bool card_check(uint32_t khz)
{
    umnt();
    memset(&C, 0, sizeof C);
    bool ok = false;
    bool refill = false;
    esp_err_t e = mnt_sd(sdMax);
    if (e == ESP_ERR_NO_MEM && cN) { pool_free(); refill = true; e = mnt_sd(sdMax); }   /* отдать буфер, подключить карту, взять из того, что осталось */
    if (!answered(e) && sdMax > 20000) { e = mnt_sd(20000); if (answered(e)) sdMax = 20000; }
    sdm = answered(e);
    if (sdm) khz = sdMax;
    else { in_up(G(15)); in_up(G(2)); }
    cKhz = khz;
    if (sdm || probe_lines()) {
        if (!sdm) e = mnt(khz);
        if (!sdm && e == ESP_ERR_NO_MEM && cN) {      /* отдать буфер, подключить карту, взять буфер из того, что осталось */
            pool_free(); refill = true; e = mnt(khz);
        }
        if (e == ESP_FAIL) {
            STEP(4, 1, "Карта отвечает на %u МГц", (unsigned)(khz / 1000));
            STEP(5, 2, "Файловая система не читается: нужна FAT32 (не exFAT и не NTFS)");
        } else if (e == ESP_ERR_NO_MEM) {
            STEP(4, 2, "Карте не хватило памяти ESP: свободно %u КБ, цельный кусок %u КБ",
                 (unsigned)ram_free(), (unsigned)ram_big());
        } else if (e) {
            STEP(4, 2, "На %u МГц связь срывается (%s). Попробуй частоту ниже или короче провода",
                 (unsigned)(khz / 1000), esp_err_to_name(e));
        } else {
            memcpy(C.name, card->cid.name, 7); C.name[7] = 0;
            for (char *p = C.name; *p; p++) if (*p < 32 || *p > 126 || *p == '"' || *p == '\\') *p = '?';
            if (sdm && card->max_freq_khz && (uint32_t)card->max_freq_khz < khz) cKhz = khz = card->max_freq_khz;
            C.mid = card->cid.mfg_id; C.sn = card->cid.serial;
            C.mb = (uint64_t)card->csd.capacity * card->csd.sector_size / 1000000;
            STEP(4, 1, "Карта работает в режиме %s на %u МГц", sdm ? "SD" : "SPI", (unsigned)(khz / 1000));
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
    if (refill) pool_alloc(false);
    return ok;
}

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
    if (!sdm && spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH1)) { snprintf(fmt_msg, sizeof fmt_msg, "Не запустилась связь с картой"); return false; }
    sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
    d.host_id = SPI2_HOST; d.gpio_cs = G(PIN_CS);
    sdmmc_host_t h = SDSPI_HOST_DEFAULT();
    h.max_freq_khz = khz;
    sdmmc_slot_config_t sc; esp_err_t e;
    if (sdm) { sd_cfg(&h, &sc, sdMax); e = sdmmc_host_init(); if (!e) e = sdmmc_host_init_slot(h.slot, &sc); }
    else { sdspi_host_init(); e = sdspi_host_init_device(&d, &dev); }
    if (!e) {
        if (!sdm) { h.slot = dev; gpio_pullup_en(G(PIN_MISO)); gpio_pullup_en(G(PIN_CS)); gpio_pullup_en(G(PIN_MOSI)); }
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
        if (!sdm) sdspi_host_remove_device(dev);
    } else snprintf(fmt_msg, sizeof fmt_msg, "Не запустилась связь с картой (%s)", esp_err_to_name(e));
    if (sdm) sdmmc_host_deinit(); else { sdspi_host_deinit(); spi_bus_free(SPI2_HOST); }
    return good;
}
/* после ошибки: на 40 МГц сначала снизить частоту, иначе запустить карту заново */
static void card_again(esp_err_t e, int k)
{
    sdmmc_host_t h = card->host;
    if (sdm && sdMax > 20000 && e != ESP_ERR_TIMEOUT) { sdMax = cKhz = 20000; h.max_freq_khz = 20000; sdmmc_card_init(&h, card); }
    else if (k) sdmmc_card_init(&h, card);
}
/* запись с повторами */
static uint32_t werr;
static char cerr[120];
static bool put(uint32_t sec, uint8_t *b, uint32_t n)
{
    for (int k = 0; k < 4; k++) {
        esp_err_t e = sdmmc_write_sectors(card, b, sec, n);
        if (!e) return true;
        werr++;
        if (!cerr[0]) snprintf(cerr, sizeof cerr, "Ошибка записи: %s",
            e == ESP_ERR_INVALID_CRC ? "данные исказились на проводах" :
            e == ESP_ERR_TIMEOUT ? "карта не ответила вовремя" : esp_err_to_name(e));
        vTaskDelay(pdMS_TO_TICKS(5));
        card_again(e, k);
    }
    return false;
}
/* чтение с повторами */
static bool get(uint32_t sec, void *b, uint32_t n)
{
    for (int k = 0; k < 4; k++) {
        esp_err_t e = sdmmc_read_sectors(card, b, sec, n);
        if (!e) return true;
        vTaskDelay(pdMS_TO_TICKS(5)); card_again(e, k);
    }
    return false;
}
static FIL fil;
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


/* карта на месте и читается; если её вынимали, подключить заново */
static bool card_ready(void)
{
    if (card && !sdmmc_get_status(card)) return true;
    return card_check(SD_KHZ);
}
static const char *card_why(void)
{
    for (int i = NSTEP - 1; i >= 0; i--) if (C.s[i].st == 2) return C.s[i].t;
    return "Карта не готова";
}
static uint32_t card_free(void)               /* МБ */
{
    FATFS *fs; DWORD fr;
    if (f_getfree("0:", &fr, &fs)) return C.freemb;
    return C.freemb = (uint64_t)fr * fs->csize * 512 / 1000000;
}
static uint32_t file_sec(void) { FATFS *fs = fil.obj.fs; return fs->database + (fil.obj.sclust - 2) * fs->csize; }
/* непрерывный файл размером need байт, в *s0 его первый сектор. NULL: готово, иначе причина */
static const char *make_file(const char *fn, uint64_t need, uint32_t *s0)
{
    static char e[120];
    f_unlink(fn);
    uint32_t mb = need / 1000000, fr = card_free();
    if (fr < mb + 4) { snprintf(e, sizeof e, "Мало места: нужно %u МБ, свободно %u МБ", (unsigned)mb, (unsigned)fr); return e; }
    FRESULT x = f_open(&fil, fn, FA_WRITE | FA_CREATE_ALWAYS);
    if (x) { snprintf(e, sizeof e, "Файл не создаётся (код %d)", x); return e; }
    x = reserve_file(need);
    if (!x) *s0 = file_sec();
    FRESULT y = f_close(&fil);
    if (!x && !y) return NULL;
    f_unlink(fn);
    if (x == FR_DENIED) snprintf(e, sizeof e, "Нет сплошного места %u МБ: удали с карты лишние файлы или отформатируй её", (unsigned)mb);
    else snprintf(e, sizeof e, "Место под файл не выделилось (код %d)", x ? x : y);
    return e;
}
