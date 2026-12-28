/* Тест карты памяти для самописца DSO138. ESP32 DevKit, своя страница по Wi-Fi. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "app.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

__NOINIT_ATTR keep_t K;
volatile uint8_t phase, cur;
volatile bool stop_req;
static volatile bool busy, wifi_on, ota_on;
static req_t rq;
static TaskHandle_t work;
static uint8_t rst;
static uint32_t kcheck = 10000;
extern const char index_html[] asm("_binary_index_html_start");

static void worker(void *a)
{
    if (K.pending) {
        K.pending = 0;
        busy = true; run_test(&K.req); busy = false;
        xTaskNotifyGive((TaskHandle_t)a);
    }
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (rq.dur) {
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
static void led(void *a)
{
    for (int n = 0;; n++) {
        vTaskDelay(pdMS_TO_TICKS(100));
        int p = phase == PH_WRITE ? n & 1 : phase == PH_VERIFY ? (n / 5) & 1 : phase ? (n / 2) & 1 : wifi_on ? n % 20 == 0 : 1;
        gpio_set_level(PIN_LED, p);
        if (!wifi_on && busy && !gpio_get_level(PIN_BTN)) stop_req = true;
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
    if (httpd_resp_send_chunk(r, out, n_ < sizeof out ? n_ : sizeof out - 1)) return ESP_FAIL; } while (0)
#define U(x) (unsigned)(x)
static esp_err_t h_stat(httpd_req_t *r)
{
    httpd_resp_set_type(r, "application/json");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    SEND("{\"ph\":%u,\"busy\":%d,\"cur\":%u,\"rst\":%u,\"heap\":%u,\"card\":{\"ok\":%d,\"name\":\"%s\",\"mid\":%u,\"mb\":%u,\"free\":%u,\"fs\":\"%s\",\"clk\":%u,\"s\":[",
         phase, busy, cur, rst, U(esp_get_free_heap_size()), C.ok, C.name, C.mid, U(C.mb), U(C.freemb), C.fs, U(C.clk));
    for (int i = 0; i < NSTEP; i++) SEND("%s[%u,\"%s\"]", i ? "," : "", C.s[i].st, C.s[i].t);
    SEND("]},\"r\":[");
    for (int i = 0; i < SL_N; i++) {
        const res_t *q = &K.r[i];
        SEND("%s{\"st\":%u,\"wifi\":%u,\"ver\":%u,\"rst\":%u,\"khz\":%u,\"dur\":%u,\"bin\":%u,\"ms\":%u,\"total\":%u,\"done\":%u,"
             "\"avg\":%u,\"vmin\":%u,\"now\":%u,\"pmax\":%u,\"p50\":%u,\"p100\":%u,\"p200\":%u,\"buf\":%u,\"fnow\":%u,\"fmax\":%u,",
             i ? "," : "", q->state, q->wifi, q->verify, q->rst, U(q->khz), U(q->dur), U(q->bin_ms), U(q->ms), U(q->total), U(q->done),
             U(q->avg), U(q->vmin), U(q->now), U(q->pmax), U(q->p50), U(q->p100), U(q->p200), U(q->buf), U(q->fnow), U(q->fmax));
        SEND("\"lost\":%u,\"nlost\":%u,\"werr\":%u,\"wbad\":%u,\"vdone\":%u,\"vbad\":%u,\"verr\":%u,\"rspd\":%u,\"nh\":%u,\"err\":\"%s\"}",
             U(q->lost), U(q->nlost), U(q->werr), U(q->wbad), U(q->vdone), U(q->vbad), U(q->verr), U(q->rspd), U(q->nh), q->err);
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
            for (; j < nh && n < sizeof out - 10; j++) n += snprintf(out + n, sizeof out - n, "%s%u", j ? "," : "", a[k][j]);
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
    if (busy || ota_on) return ok(r, "Уже идёт работа, подожди или нажми Стоп");
    int k = arg(r, "mhz", 20), d = arg(r, "dur", 60), s = arg(r, "slot", 0);
    k = k == 4 ? 4000 : k == 10 ? 10000 : 20000;
    kcheck = k;
    memset(&rq, 0, sizeof rq);
    if (arg(r, "check", 0) == 0) {
        rq.slot = s < 0 || s >= SL_N ? 0 : s;
        rq.wifi = rq.slot != SL_NOWIFI;
        rq.verify = arg(r, "ver", 1);
        rq.khz = k;
        rq.dur = d < 5 ? 5 : d > 600 ? 600 : d;
    }
    busy = true;
    esp_err_t e = ok(r, "ok");
    xTaskNotifyGive(work);
    return e;
}
static esp_err_t h_stop(httpd_req_t *r) { stop_req = true; return ok(r, "ok"); }

static esp_err_t h_ota(httpd_req_t *r)
{
    if (busy || ota_on) return ok(r, "Сначала останови тест");
    ota_on = true;
    const char *msg = NULL;
    const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
    esp_ota_handle_t h = 0;
    char *b = malloc(2048);
    int left = r->content_len, first = 1, miss = 0;
    if (!b || !p) msg = "Не хватило памяти";
    else if (left < 100000 || left > p->size) msg = "Это не тот файл";
    while (!msg && left > 0) {
        int n = httpd_req_recv(r, b, left < 2048 ? left : 2048);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++miss < 5) continue;
        if (n <= 0) { msg = "Связь оборвалась, попробуй ещё раз"; break; }
        if (first) {
            if ((uint8_t)b[0] != 0xE9) { msg = "Это не тот файл: для страницы нужен karta_wifi.bin"; break; }
            if (esp_ota_begin(p, OTA_WITH_SEQUENTIAL_WRITES, &h)) { h = 0; msg = "Память ESP не готова"; break; }
            first = 0;
        }
        if (esp_ota_write(h, b, n)) msg = "Ошибка записи прошивки";
        left -= n;
    }
    free(b);
    if (!msg) { if (esp_ota_end(h)) msg = "Файл повреждён, осталась старая прошивка"; else if (esp_ota_set_boot_partition(p)) msg = "Не удалось переключиться"; }
    else if (h) esp_ota_abort(h);
    if (msg) { ota_on = false; httpd_resp_set_hdr(r, "Connection", "close"); ok(r, msg); return left > 0 ? ESP_FAIL : ESP_OK; }
    ok(r, "ok");
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
    return ESP_OK;
}

static void wifi_start(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();
    wifi_init_config_t c = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&c));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    wifi_config_t w = { .ap = { .ssid = "DSO-KARTA", .ssid_len = 9, .password = "12345678", .channel = 6,
                                .authmode = WIFI_AUTH_WPA2_PSK, .max_connection = 2 } };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &w));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_max_tx_power(52);      /* 13 дБм: меньше рывки тока, телефон рядом */

    httpd_config_t h = HTTPD_DEFAULT_CONFIG();
    h.core_id = 0; h.stack_size = 5120; h.max_open_sockets = 4; h.lru_purge_enable = true;
    httpd_handle_t s = NULL;
    ESP_ERROR_CHECK(httpd_start(&s, &h));
    const httpd_uri_t u[] = {
        { "/", HTTP_GET, h_root, NULL }, { "/s", HTTP_GET, h_stat, NULL }, { "/h", HTTP_GET, h_hist, NULL },
        { "/go", HTTP_POST, h_go, NULL }, { "/stop", HTTP_POST, h_stop, NULL }, { "/ota", HTTP_POST, h_ota, NULL },
    };
    for (int i = 0; i < 6; i++) httpd_register_uri_handler(s, &u[i]);
    wifi_on = true;
}

void app_main(void)
{
    rst = esp_reset_reason();
    if (K.magic != MAGIC || rst == ESP_RST_POWERON) { memset(&K, 0, sizeof K); K.magic = MAGIC; }
    for (int i = 0; i < SL_N; i++) if (K.r[i].state == RS_RUN) { K.r[i].state = RS_RESET; K.r[i].rst = rst; }
    if (rst != ESP_RST_SW) K.pending = 0;

    gpio_reset_pin(PIN_LED); gpio_set_direction(PIN_LED, GPIO_MODE_OUTPUT);
    gpio_reset_pin(PIN_BTN); gpio_set_direction(PIN_BTN, GPIO_MODE_INPUT); gpio_pullup_en(PIN_BTN);
    if (nvs_flash_init()) { nvs_flash_erase(); nvs_flash_init(); }

    bool alone = K.pending;
    xTaskCreatePinnedToCore(led, "led", 2048, NULL, 3, NULL, 0);
    xTaskCreatePinnedToCore(worker, "work", 6144, xTaskGetCurrentTaskHandle(), 6, &work, 1);
    if (alone) ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    wifi_start();
    if (!alone && !busy) { busy = true; rq.dur = 0; xTaskNotifyGive(work); }
}
