/* Связь с мостом в DSO: команды рисования и кнопки идут по DIO/CLK (SWD) через память STM32 */
#pragma once
enum { LK_NONE, LK_BUSY, LK_OTHER, LK_OK };  /* DSO молчит; провода заняты прошивальщиком; в DSO другая прошивка; мост работает */
#define HDR_WORDS 24                          /* сколько слов читаем при каждом опросе */
static most_t M;                              /* последняя копия заголовка */
static uint32_t hbn;

/* запись подряд, словами */
static bool wr(uint32_t ad, const uint32_t *b, int n)
{
  if (!sz(CSW32)) return false;
  while (n) {
    int k = (1024 - (ad & 1023)) / 4; if (k > n) k = n;
    if (!apw(4, ad)) return false;
    for (int i = 0; i < k; i++) if (!apw(12, b[i])) return false;
    b += k; ad += k * 4; n -= k;
  }
  uint32_t x; return dpr(12, &x);
}
/* взять линию; ошибки связи здесь не должны попадать на страницу */
static bool lk_take(int ms)
{
  if (xSemaphoreTake(swdLock, pdMS_TO_TICKS(ms)) != pdTRUE) return false;
  quiet = true;
  if (!swdOn) swdOn = attach();
  return true;
}
static void lk_give(void) { quiet = false; xSemaphoreGive(swdLock); }
#define MOFF(f) (MOST_ADDR + offsetof(most_t, f))
static bool lk_rd(uint32_t ad, uint32_t *b, int n)
{
  if (!swdOn) return false;
  if (rd(ad, b, n)) return true;
  swdOn = attach();
  return swdOn && rd(ad, b, n);
}
static int lk_poll(void)
{
  if (!lk_take(3)) return LK_BUSY;
  uint32_t t[HDR_WORDS]; int r = LK_NONE;
  if (lk_rd(MOST_ADDR, t, HDR_WORDS)) {
    r = LK_OTHER;
    if (t[0] == MOST_MAGIC && ((t[1] & 255) == 1 || (t[1] & 255) == 2)) { memcpy(&M, t, sizeof t); r = LK_OK; w32(MOFF(hb), ++hbn); }
  }
  lk_give();
  return r;
}
/* положить команды в очередь моста */
static bool lk_send(const uint32_t *b, int n)
{
  if (!lk_take(300)) return false;
  bool ok = false;
  uint32_t tail, head, t0 = millis();
  while (swdOn && lk_rd(MOFF(tail), &tail, 1) && lk_rd(MOFF(head), &head, 1)) {
    if (head - tail <= (uint32_t)(MOST_RING - n)) {
      int at = head % MOST_RING, k = MOST_RING - at < n ? MOST_RING - at : n;
      ok = wr(MOFF(ring) + at * 4, b, k) && (k == n || wr(MOFF(ring), b + k, n - k)) && w32(MOFF(head), head + n);
      break;
    }
    if (millis() - t0 > 400) break;
    lk_give(); delay(1);
    if (!lk_take(300)) return false;
  }
  lk_give();
  return ok;
}
static bool lk_get(uint32_t ad, uint32_t *v) { if (!lk_take(300)) return false; bool ok = lk_rd(ad, v, 1); lk_give(); return ok; }
static bool lk_stream(int m, int phase, uint32_t seed)
{
  uint32_t b[3] = { OP_STREAM | 3 << 8 | (uint32_t)m << 16, (uint32_t)phase, seed }, st = 1, h = 0, t = 0;
  if (!lk_send(b, 3)) return false;
  if (m) return true;
  /* стоп: дождаться, пока DSO его выполнит. Она может ещё рисовать, а старые посылки не должны попасть в новый приём */
  if (!lk_get(MOFF(head), &h)) return false;
  for (int i = 0; i < 500; i++) {
    if (lk_get(MOFF(tail), &t) && (int32_t)(t - h) >= 0 && lk_get(MOFF(st), &st) && !st) return true;
    delay(1);
  }
  return false;
}
/* выставить TP11..13 по битам; v < 0 отпустить. Ждёт, пока DSO подтвердит */
static bool lk_pins(int v)
{
  uint32_t b[2] = { OP_PINS | 2 << 8 | (v < 0 ? 0 : 1u << 16), v < 0 ? 100u : (uint32_t)v }, x = 0;
  if (!lk_send(b, 2)) return false;
  for (int i = 0; i < 200; i++) { if (lk_get(MOFF(pins), &x) && x == b[1] + 1) return true; delay(1); }
  return false;
}
/* запустить мост из оперативной памяти поверх другой прошивки: она остаётся на месте и вернётся после сброса */
static bool wreg(int r, uint32_t v)
{
  if (!w32(0xE000EDF8, v) || !w32(0xE000EDF4, 0x10000 | r)) return false;
  for (int i = 0; i < 100; i++) { uint32_t x; if (r32(DHCSR, &x) && x & 0x10000) return true; }
  return false;
}
static bool most_load(void)
{
  if (!lk_take(1000)) return false;
  int n = sizeof most_bin / 4;
  static uint32_t t[64];
  bool ok = swdOn && reset_halt() && w32(MOST_ADDR, 0) && wr(MOST_RAM, most_bin, n);
  for (int i = 0; ok && i < n; i += 64) { int k = n - i < 64 ? n - i : 64; ok = rd(MOST_RAM + i * 4, t, k) && !memcmp(t, most_bin + i, k * 4); }
  ok = ok && wreg(16, 0x01000000) && wreg(17, most_bin[0]) && wreg(13, most_bin[0]) && wreg(15, most_bin[1] & ~1u)
          && w32(0xE000ED08, MOST_RAM) && w32(DHCSR, 0xA05F0001) && w32(DHCSR, 0xA05F0000);
  if (!ok && swdOn) reset_run();
  lk_give();
  return ok;
}
static void dso_reset(void) { if (lk_take(1000)) { if (swdOn) { w32(MOST_ADDR, 0); reset_run(); } lk_give(); } }
