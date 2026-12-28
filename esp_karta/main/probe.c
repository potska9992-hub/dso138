/* Проверка проводов и карты по шагам: медленно, ножками, без драйвера.
   Нужна, чтобы было видно, на чём именно всё остановилось. */
#include <stdio.h>
#include <string.h>
#include "app.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const uint8_t pin[4] = { PIN_CS, PIN_MOSI, PIN_CLK, PIN_MISO };
static const char *nm[4] = { "1 (D26)", "2 (D13)", "5 (D14)", "7 (D27)" };
#define T 3   /* мкс на полтакта */

static uint8_t xfer(uint8_t v)
{
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        gpio_set_level(PIN_MOSI, v >> 7); v <<= 1;
        esp_rom_delay_us(T); gpio_set_level(PIN_CLK, 1);
        r = r << 1 | gpio_get_level(PIN_MISO);
        esp_rom_delay_us(T); gpio_set_level(PIN_CLK, 0);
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
    uint8_t b[6] = { 0x40 | c, a >> 24, a >> 16, a >> 8, a }, r = 0xFF;
    b[5] = crc7(b, 5);
    xfer(0xFF); gpio_set_level(PIN_CS, 0); xfer(0xFF);
    for (int i = 0; i < 6; i++) xfer(b[i]);
    for (int i = 0; i < 10 && ((r = xfer(0xFF)) & 0x80); i++) ;
    for (int i = 0; i < n; i++) ex[i] = xfer(0xFF);
    gpio_set_level(PIN_CS, 1); xfer(0xFF);
    return r;
}
static void in_up(int p)
{
    gpio_reset_pin(p); gpio_set_direction(p, GPIO_MODE_INPUT); gpio_set_pull_mode(p, GPIO_PULLUP_ONLY);
}
#define STEP(i, s, ...) do { C.s[i].st = s; snprintf(C.s[i].t, sizeof C.s[i].t, __VA_ARGS__); } while (0)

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
    gpio_set_level(PIN_CS, 1); gpio_set_direction(PIN_CS, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_MOSI, 1); gpio_set_direction(PIN_MOSI, GPIO_MODE_OUTPUT);
    gpio_set_level(PIN_CLK, 0); gpio_set_direction(PIN_CLK, GPIO_MODE_OUTPUT);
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
