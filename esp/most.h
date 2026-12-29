/* Мост ESP32 - DSO138: общий ящик в памяти STM32 по адресу 0x20000000.
   ESP читает и пишет его по проводам DIO/CLK, процессор DSO при этом не останавливается.
   Верхнюю половину пишет только DSO, нижнюю только ESP. */
#pragma once
#include <stdint.h>
#define MOST_ADDR  0x20000000u
#define MOST_MAGIC 0x54534F4Du
#define MOST_VER   1u
#define MOST_RING  512            /* слов в очереди команд */
#define MOST_RAM   0x20000A00u    /* сюда ESP кладёт мост, когда в DSO стоит другая прошивка */
#define FR_DATA    2048           /* данных в одной посылке */
#define FR_SIZE    2056           /* плюс заголовок: метка и номер */
#define FR_MAGIC   0x5AA5C33Cu
typedef struct {
  /* пишет DSO */
  uint32_t magic, ver;            /* ver: 0 версия, бит 8: работает из оперативной памяти */
  uint32_t epoch;                 /* сменился: экран надо нарисовать заново */
  uint32_t ms;                    /* часы, по ним видно, что DSO жив */
  uint32_t tail;                  /* сколько слов команд разобрано */
  uint32_t keys;                  /* что нажато сейчас */
  uint32_t evn, ev[8];            /* события кнопок: номер, кольцо; код кнопки | вид << 8 */
  uint32_t st, made, sent, lost;  /* поток: идёт ли, посылок сделано, отдано, потеряно в DSO */
  uint32_t mark, pins, lcd, clkhz;
  /* пишет ESP */
  uint32_t head, hb, rsv[4];
  uint32_t ring[MOST_RING];
} most_t;
/* Добавка версии 2 (осциллограф с записью), лежит отдельно, чтобы ящик версии 1 не менялся.
   ver: 0..7 версия, бит 8 мост в оперативной памяти, бит 9 сейчас на экране осциллограф и ESP молчит */
#define MOST2_ADDR 0x20000880u
#define MV_SCOPE   0x200u
typedef struct {
  uint32_t info, infono;          /* делитель | вход << 8; с какой посылки действует */
  int32_t  lmin, lmax;            /* размах живой картинки, в точках от нуля */
  int32_t  ofs, vpos;             /* поправка нуля и сдвиг по вертикали, в точках */
  uint32_t tb;
  uint32_t feat;                  /* 1: умеет сетку в COLS и команду LVL; 2: поправку вольт */
  uint32_t cal;                   /* сумма таблицы поправок, 0 таблицы нет */
  uint32_t avg, avgn;             /* среднее за 0.15 с: замер 12 бит x256; счётчик */
  uint32_t rsv[5];
} most2_t;
enum { KEY_SEL = 1, KEY_DEC = 2, KEY_INC = 4, KEY_OK = 8 };
enum { EV_PRESS, EV_REPEAT, EV_LONG };
/* команда: первое слово = код | слов всего << 8 | аргумент << 16 */
enum { OP_FILL = 1, OP_TEXT, OP_COLS, OP_PINS, OP_STREAM, OP_MARK, OP_LED, OP_LIVE, OP_EXIT, OP_LVL, OP_CAL };
/* FILL: x|y<<16, w|h<<16, цвет
   TEXT: x|y<<16, цвет|фон<<16, UTF-8 с нулём в конце; аргумент: дополнить пробелами до стольких знаков
   COLS: x|y<<16, высота | шаг сетки по x << 8 | шаг по y << 16 (0 без сетки), цвет|фон<<16, пары байт верх, низ; аргумент: число столбиков
   PINS: значение; аргумент: 1 выставить TP11..13 по битам, 0 отпустить; в pins вернётся значение + 1
   STREAM: аргумент 0 стоп, 1 известные числа 857 КБ/с, 2 они же так быстро, как забирают, 3 настоящие замеры;
           фаза SPI | сжатие << 8 | считать среднее << 15 (0 нет, 1 среднее по 8, 2 минимум и максимум по 171), начальное число
   LIVE: живая картинка при записи; аргумент 0 убрать, 1 показать; номер развёртки
   EXIT: вернуться к осциллографу
   CAL: 9 слов, по одному на положение делителя: множитель x10000 | нуль в 1/16 точки << 16. DSO запоминает
   LVL: линии уровней на живой картинке: y верхней | y нижней << 16, 0xFFFF нет
   MARK: записать в mark, сколько мкс прошло с последнего нажатия */
static inline uint32_t cal_sum(const uint32_t *t) { uint32_t s = 0xCA15; for (int i = 0; i < 9; i++) s = (s << 5 | s >> 27) + t[i]; return s ? s : 1; }
/* содержимое посылки: по номеру и начальному числу обе стороны знают каждый байт */
static inline uint32_t fr_first(uint32_t no, uint32_t seed) { return (no + 1) * 2654435761u ^ seed; }
#define FR_NEXT(v) ((v) * 1664525u + 1013904223u)
/* цвета дисплея DSO138: красный в младших битах */
/* живая картинка: место на экране и развёртки */
#define LV_X 10
#define LV_Y 26
#define LV_W 299
#define LV_H 128
#define LV_NTB 15                 /* 50мкс 0.1мс 0.2 0.5 1 2 5 10 20 50 0.1с 0.2 0.5 1 2 */
#define CL_BLACK  0x0000
#define CL_WHITE  0xFFFF
#define CL_YELLOW 0x07FF
#define CL_GREEN  0x07E0
#define CL_RED    0x001F
#define CL_CYAN   0xFFE0
#define CL_GRAY   0x8410
#define CL_FOOT   0xC618
#define CL_DARK   0x4208
#define CL_BLUE   0xA180
#define CL_ORANGE 0x053F
#define CL_TEAL   0x9480
#define CL_DGREEN 0x0340
