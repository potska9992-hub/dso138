#pragma once
#include <stdint.h>
#include <stdbool.h>
#define PIN_CS   26   /* контакт 1 */
#define PIN_MOSI 13   /* контакт 2 */
#define PIN_CLK  14   /* контакт 5 */
#define PIN_MISO 27   /* контакт 7 */
#define PIN_LED  2
#define PIN_BTN  0
#define RATE     857143u      /* поток от DSO138, байт/с */
#define CH       8192u        /* кусок буфера */
#define NH       300          /* точек на графике */
#define MAGIC    0x4B415232u

enum { PH_IDLE, PH_PROBE, PH_PREP, PH_WRITE, PH_VERIFY, PH_CLEAN };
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
    uint16_t hf[NH], hp[NH], hs[NH];  /* буфер %*10, пауза мс, скорость КБ/с */
} res_t;

typedef struct { uint8_t slot, wifi, verify; uint32_t khz, dur; } req_t;

typedef struct {
    uint32_t magic;
    uint8_t  pending;           /* тест без Wi-Fi после перезапуска */
    req_t    req;
    res_t    r[SL_N];
} keep_t;
extern keep_t K;

#define NSTEP 6
typedef struct { uint8_t st; char t[150]; } step_t;   /* 0 не дошли, 1 ок, 2 ошибка, 3 замечание */
typedef struct {
    step_t   s[NSTEP];
    bool     ok;
    char     name[8], fs[8];
    uint8_t  mid;
    uint32_t mb, freemb, clk;   /* clk: размер кластера, КБ */
} card_t;
extern card_t C;
extern volatile uint8_t phase, cur;
extern volatile bool stop_req;

bool probe_lines(void);                 /* проверка проводов и ответа карты */
bool card_check(uint32_t khz);          /* полная проверка: провода, карта, FAT */
void run_test(const req_t *q);
