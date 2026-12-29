/* Меню «Запись» на экране DSO 2.0 */
#pragma once
static const char *vstr(int mv, char *b, int n)
{
  int a = abs(mv); const char *s = mv < 0 ? "-" : "";
  if (a < 1000) snprintf(b, n, "%s%d мВ", s, a);
  else if (a < 10000) snprintf(b, n, "%s%d.%02d В", s, a / 1000, a % 1000 / 10);
  else snprintf(b, n, "%s%d.%d В", s, a / 1000, a % 1000 / 100);
  return b;
}
static const char *tstr(uint32_t s, char *b, int n)      /* сколько времени, словами */
{
  if (s >= 86400) snprintf(b, n, "%u сут %u ч", UU(s / 86400), UU(s / 3600 % 24));
  else if (s >= 3600) snprintf(b, n, "%u ч %u мин", UU(s / 3600), UU(s / 60 % 60));
  else if (s >= 60) snprintf(b, n, "%u мин %u с", UU(s / 60), UU(s % 60)); else snprintf(b, n, "%u с", UU(s));
  return b;
}
static const char *const mdName[3] = { "быстрый, 857 тыс/с", "долгий, 107 тыс/с", "сутками, 5000 пар/с" };
/* ---------- идёт запись ---------- */
static const char *const lvT[LV_NTB] = { "50 мкс", "0.1 мс", "0.2 мс", "0.5 мс", "1 мс", "2 мс", "5 мс", "10 мс", "20 мс", "50 мс", "0.1 с", "0.2 с", "0.5 с", "1 с", "2 с" };
static uint8_t lvTb = 7;
static void u_live(int on) { uint32_t *p = u_get(2); p[0] = OP_LIVE | 2 << 8 | (uint32_t)on << 16; p[1] = lvTb; }
static uint8_t feat;                            /* DSO умеет сетку и линии уровней */
static int lv_yy(int mv, uint32_t info, const most2_t *x) { int y = LV_Y + LV_H / 2 - ((mv_pt(mv, info) + (int)x->vpos) * 41 >> 6); return y < LV_Y || y >= LV_Y + LV_H ? 0xFFFF : y; }
static void u_level(uint32_t info, const most2_t *x)
{
  if (!feat) return;
  uint32_t a = aKind && aKind != AK_LO ? lv_yy(aHi, info, x) : 0xFFFF, b = aKind == AK_LO || aKind == AK_OUT ? lv_yy(aLo, info, x) : 0xFFFF;
  uint32_t *p = u_get(2); p[0] = OP_LVL | 2 << 8; p[1] = a | b << 16;
}
static const char *const akName[5] = { "выключено", "выше уровня", "ниже уровня", "вне пределов", "сигнал пропал" };
static const char *lvl_s(int mv, char *b, int n) { int a = abs(mv); if (a < 1000) return vstr(mv, b, n); snprintf(b, n, "%s%d.%02d В", mv < 0 ? "-" : "", a / 1000, a % 1000 / 10); return b; }
static void au_fix(bool hi) { if (aKind == AK_OUT && aHi <= aLo) { if (hi) aLo = aHi - 10; else aHi = aLo + 10; } }   /* верх всегда выше низа */
static void lv_move(bool low, int d, int rp, uint32_t info, const most2_t *x)     /* сдвинуть линию уровня */
{
  int *v = low ? &aLo : &aHi, st = 825 * (int)vs2[k_vs(info)] * 2 / 2048; if (st < 1) st = 1;      /* шаг: одна строка экрана */
  if (lv_yy(*v, info, x) == 0xFFFF) *v = pt_mv((*v > pt_mv(-x->vpos, info) ? 90 : -90) - x->vpos, info);      /* линия была за экраном: поставить у края */
  else *v += d * st * (rp > 4 ? 4 : 1); if (*v > 50000) *v = 50000; if (*v < -50000) *v = -50000;
  au_fix(!low);
}
static int live_screen(void)
{
  int foc = 0, rp_ = 0; bool pend = false; uint32_t pp = 0, pt = 0;      /* + и - меняют: 0 развёртку, 1 уровень или верх, 2 низ; ручная метка ждёт, не держат ли OK */
  bool all = true, stop = false; uint32_t t = 0, lm = 0, info = R.h.info, lv = 0; most2_t x; char a[40], b[80], c[40];
  memset(&x, 0, sizeof x); uGap = 15;
  int ret = 0;
  while (T.run && R.st == 1) {
    if (all) {
      all = false; t = lm = 0; lv = 0;
      u_fill(0, 0, 320, 22, CL_RED); u_text(8, 3, "ИДЁТ ЗАПИСЬ", CL_WHITE, CL_RED, 0, 20);
      u_fill(0, 22, 320, 218, 0); u_foot(stop ? "Останавливаю" : foc ? aKind ? "+ - уровень  держать OK: вид меток" : "Держать OK: включить метки" : "OK метка  SEL уровень, держать: стоп");
      u_live(1);
    }
    if (!t || millis() - t >= 500) {
      t = millis();
      uint32_t s = rec_ms((uint64_t)X.next * FR_DATA, R.h.div2) / 1000, e = rec_ms((uint64_t)R.total * CH, R.h.div2) / 1000, lo = R.h.lost;
      snprintf(b, sizeof b, "%02u:%02u:%02u", UU(s / 3600), UU(s / 60 % 60), UU(s % 60)); u_text(248, 3, b, CL_YELLOW, CL_RED, 8, 8);
      if (lk_take(100)) { lk_rd(MOST2_ADDR, (uint32_t *)&x, 7); lk_give(); }
      if (x.info && x.info != info) {             /* переключили вольты или вход: записать, с какого места */
        info = x.info; uint32_t n = R.nch; if (n < NCHG) { R.chp[n] = x.infono * FR_DATA; R.chi[n] = info; R.nch = n + 1; }
      }
      if (x.info && lv != x.info) { lv = x.info; u_level(info, &x); }
      vstr(pt_mv(x.lmin, info), a, sizeof a); vstr(pt_mv(x.lmax, info), c, sizeof c);
      snprintf(b, sizeof b, "Мин %s  Макс %s", a, c);
      u_text(8, 160, lvT[lvTb], CL_CYAN, 0, 8, 8); u_text(80, 160, b, CL_WHITE, 0, 29, 29);
      if (!foc) { snprintf(b, sizeof b, "Осталось %s", tstr(e > s ? e - s : 0, a, sizeof a)); u_text(8, 178, b, CL_WHITE, 0, 38, 38); }
      else {
        bool low = aKind == AK_LO || foc == 2, off = aKind && lv_yy(low ? aLo : aHi, info, &x) == 0xFFFF;
        if (!aKind) snprintf(b, sizeof b, "Метки сами: выключено");
        else if (aKind == AK_OUT) snprintf(b, sizeof b, "Вне: %s %s  %s %s%s", low ? " верх" : ">верх", lvl_s(aHi, a, sizeof a), low ? ">низ" : " низ", lvl_s(aLo, c, sizeof c), off ? " за экр." : "");
        else snprintf(b, sizeof b, "%s %s%s", aKind == AK_HI ? "Выше" : aKind == AK_LO ? "Ниже" : "Пропал, середина", lvl_s(low ? aLo : aHi, a, sizeof a), off ? "  за экраном" : "");
        u_text(8, 178, b, !aKind ? CL_GRAY : low ? CL_RED : CL_YELLOW, 0, 38, 38);
      }
      if (lo) snprintf(b, sizeof b, "Потеряно %u мс", UU(rec_ms((uint64_t)lo * FR_DATA, R.h.div2))); else snprintf(b, sizeof b, "Потеряно 0");
      u_text(8, 196, b, lo ? CL_RED : CL_GREEN, 0, 16, 16);
      if (E.kind) snprintf(b, sizeof b, "Меток %u, сами %u", UU(R.nm - R.na), UU(R.na)); else snprintf(b, sizeof b, "Меток %u", UU(R.nm));
      u_text(144, 196, b, CL_ORANGE, 0, 21, 21);
    }
    if (lm && millis() - lm > 300) { lm = 0; u_fill(0, 216, 320, 2, 0); }
    int k = u_key(60);
    if (k == K_LOST) { ret = -2; break; }
    if (k == K_REDRAW) { all = true; continue; }
    if (stop) continue;
    bool kind = foc && k == (KEY_OK | EV_LONG << 8);
    if (kind) pend = false;                      /* OK держали: это была не метка */
    if (pend && k == (KEY_OK | EV_REPEAT << 8)) pt = millis();      /* ещё держат */
    if (pend && ((k && k >> 8 == EV_PRESS) || millis() - pt > 1300)) { pend = false; mark_add(pp, false); t = 0; }
    if (ISK(k, KEY_OK)) {
      pp = X.next * FR_DATA; pt = millis(); u_fill(0, 216, 320, 2, CL_ORANGE); lm = pt; t = 0;
      if (foc && rec_ms((uint64_t)(R.total - pp / CH) * CH, R.h.div2) > 3000) pend = true; else mark_add(pp, false);
    }
    if (kind) { aKind = (aKind + 1) % 5; if (aKind == AK_OUT && aLo >= aHi) aLo = pt_mv(x.lmin - 8, info); au_fix(true); foc = 1; }      /* низ сразу чуть ниже сигнала */
    if (ISK(k, KEY_SEL)) { foc = !foc ? 1 : foc == 1 && aKind == AK_OUT ? 2 : 0; all = true; }
    int d = ISR_(k, KEY_INC) ? 1 : ISR_(k, KEY_DEC) ? -1 : 0; rp_ = d && k >> 8 ? rp_ + 1 : 0;
    if (foc && d && aKind && x.info) lv_move(aKind == AK_LO || foc == 2, d, rp_, info, &x);
    if (kind || (foc && d && aKind)) { auDirty = true; __sync_synchronize(); auNew = true; u_level(info, &x); t = 0; }
    if (kind) u_foot(aKind ? "+ - уровень  держать OK: вид меток" : "Держать OK: включить метки");
    if (all) { all = false; t = 0; u_foot(foc ? aKind ? "+ - уровень  держать OK: вид меток" : "Держать OK: включить метки" : "OK метка  SEL уровень, держать: стоп"); }
    if (!foc && ISK(k, KEY_INC) && lvTb + 1 < LV_NTB) { lvTb++; u_live(1); t = 0; }
    if (!foc && ISK(k, KEY_DEC) && lvTb) { lvTb--; u_live(1); t = 0; }
    if (k == (KEY_SEL | EV_LONG << 8)) {
      if (pend) { pend = false; mark_add(pp, false); } stop = true; R.stop = 1; u_foot("Останавливаю"); }
  }
  if (pend && R.st == 1) mark_add(pp, false);
  uGap = 6; u_live(0);
  return ret;
}
static int dso_rec(void)                       /* подготовка, запись, итог */
{
  for (;;) {
    int r = test_screen();
    if (r != 5) return r;
    if ((r = live_screen())) return r;
  }
}
/* ---------- просмотр ---------- */
static const char *dur_s(uint32_t ms, char *b, int n)
{
  uint32_t s = ms / 1000;
  if (s >= 3600) snprintf(b, n, "%u:%02u:%02u", UU(s / 3600), UU(s / 60 % 60), UU(s % 60)); else snprintf(b, n, "%u:%02u", UU(s / 60), UU(s % 60));
  return b;
}
static const char *n_rec(int i, char *b, int n)
{
  rl_t *r = &rl[i]; char d[30], t[20], z[20], m[8] = "";
  if (r->t0) { time_t q = r->t0; struct tm k; localtime_r(&q, &k); strftime(d, sizeof d, "%d.%m %H:%M", &k); } else snprintf(d, sizeof d, "Запись %04u", r->no);
  size_s(r->n, z, sizeof z);
  for (uint32_t k = 0; k < r->nm && k < 4; k++) strcat(m, "*");
  dur_s(rec_ms((uint64_t)r->n * CH, recDiv[r->mode]), t, sizeof t);
  snprintf(b, n, "%s%*s %8s %-4s %*s%s", d, 11 - u8len(d), "", t, m, 8 - u8len(z), "", z);
  return b;
}
static void cal_push(void);
#include "view.h"
static int recs(void)
{
  int at = 0; bool load = true;
  for (;;) {
    int e;
    if (load) { e = run_test(TJ_LIST, true); if (e) return e; if (T.ok != 1) return 0; load = false; }
    bool del = false; int r = menu("Просмотр", nrl, n_rec, &at, true, &del);
    if (r < 0) return r == -2 ? r : 0;
    openNo = rl[r].no;
    char d[30], c[20], t[80]; time_t q = rl[r].t0; struct tm h; localtime_r(&q, &h); dur_s(rec_ms((uint64_t)rl[r].n * CH, recDiv[rl[r].mode]), c, sizeof c);
    if (q) strftime(d, sizeof d, "%d.%m %H:%M", &h); else snprintf(d, sizeof d, "запись %04d", openNo);
    snprintf(t, sizeof t, "Удалить %s, %s?", d, c);
    if (del) e = 1;
    else {
      e = run_test(TJ_OPEN, true); if (e) return e;
      if (T.ok != 1) continue;
      e = viewer(); if (e == -2) return e;
    }
    if (e == 1) {
      int a = 0;
      e = menu(t, 2, n_del, &a); if (e == -2) return e;
      if (e == 1) { snprintf(delName, sizeof delName, "REC%04d.DSO", openNo); e = run_test(TJ_DEL, true); if (e) return e; load = true; }
    }
  }
}
/* ---------- метки сами ---------- */
static int auN; static uint8_t auRow[5];       /* какие строки сейчас нужны: 0 вид, 1 верх, 2 низ, 3 пауза, 4 тишина, 5 живой сигнал */
static void au_rows(void)
{
  auN = 0; auRow[auN++] = 0;
  if (aKind && aKind != AK_LO) auRow[auN++] = 1;
  if (aKind == AK_LO || aKind == AK_OUT) auRow[auN++] = 2;
  if (aKind == AK_LOST) auRow[auN++] = 4; else if (aKind) auRow[auN++] = 3;
  if (aKind) auRow[auN++] = 5;
}
static const char *n_au(int i, char *b, int n)
{
  char v[30];
  switch (auRow[i]) {
    case 0: snprintf(b, n, "Вид: %s", akName[aKind]); break;
    case 1: snprintf(b, n, "%s: %s", aKind == AK_OUT ? "Верх" : aKind == AK_LOST ? "Уровень, середина" : "Уровень", lvl_s(aHi, v, sizeof v)); break;
    case 2: snprintf(b, n, "%s: %s", aKind == AK_OUT ? "Низ" : "Уровень", lvl_s(aLo, v, sizeof v)); break;
    case 3: if (auPau[aPau] < 1000) snprintf(b, n, "Пауза между метками: 0.%u с", auPau[aPau] / 100); else snprintf(b, n, "Пауза между метками: %u с", auPau[aPau] / 1000); break;
    case 4: snprintf(b, n, "Тишина дольше: %u мс", auTmo[aTmo]); break;
    default: return "Поставить по живому сигналу";
  }
  return b;
}
static void x_au(bool all)
{
  static const char *const h[5][3] = { { "Меток сами не ставятся.", "OK меняет вид", "" }, { "Метка, когда сигнал поднялся", "выше уровня", "" },
    { "Метка, когда сигнал опустился", "ниже уровня", "" }, { "Метка, когда сигнал вышел за верх", "или за низ", "" }, { "Метка, когда импульсы через уровень", "прекратились", "" } };
  static uint8_t was = 9;
  if (!all && was == aKind) return;
  was = aKind; for (int i = 0; i < 2; i++) u_text(8, 152 + i * 18, h[aKind][i], CL_GRAY, 0, 38, 38);
}
static int edit_mv(const char *title, int *v, bool hi)  /* уровень цифрами */
{
  bool all = true; int rp_ = 0; char a[30];
  for (;;) {
    if (all) { all = false; u_clear(title, "+ - меняют (держать)   OK готово"); }
    u_text(120, 80, lvl_s(*v, a, sizeof a), CL_YELLOW, 0, 12, 12);
    int k = u_key(200); if (k == K_LOST) return -2; if (k == K_REDRAW) { all = true; continue; }
    if (ISK(k, KEY_OK) || ISK(k, KEY_SEL)) { au_fix(hi); return 0; }
    int d = ISR_(k, KEY_INC) ? 1 : ISR_(k, KEY_DEC) ? -1 : 0; if (!d) continue;
    rp_ = k >> 8 ? rp_ + 1 : 0;
    int s = abs(*v + d) < 1000 ? 10 : 100; if (rp_ > 12) s *= 10;
    *v = (*v + d * s) / s * s; if (*v > 50000) *v = 50000; if (*v < -50000) *v = -50000;
  }
}
static int au_live(void)                       /* уровень по живой картинке: DSO меряет, на карту ничего не пишется */
{
  bool low = aKind == AK_LO, all = true, dirty = true; uint32_t t = 0, info = 0; most2_t x; char a[40], b[90], c[40]; int ret = 0, rp_ = 0;
  memset(&x, 0, sizeof x);
  if (!feat) return say_screen("Уровень меток", "Обнови DSO до новой сборки 2.0", CL_YELLOW);
  if (!lk_stream(3, 0, 0)) return say_screen("Уровень меток", "DSO не начал измерять", CL_RED);
  for (;;) {
    if (all) { all = false; dirty = true; t = 0; u_clear("Уровень меток", aKind == AK_OUT ? "+ - уровень  SEL верх/низ  OK готово" : "+ - уровень (держать)   OK готово"); u_live(1); }
    if (!t || millis() - t > 300) {
      t = millis(); if (lk_take(100)) { lk_rd(MOST2_ADDR, (uint32_t *)&x, 7); lk_give(); }
      if (x.info && x.info != info) { info = x.info; dirty = true; }
      vstr(pt_mv(x.lmin, info), a, sizeof a); vstr(pt_mv(x.lmax, info), c, sizeof c);
      snprintf(b, sizeof b, "Сигнал: от %s до %s", a, c); u_text(8, 160, b, CL_GREEN, 0, 38, 38);
    }
    if (dirty && info) {
      dirty = false; u_level(info, &x);
      if (aKind == AK_OUT) snprintf(b, sizeof b, "%s %s   %s %s", low ? " верх" : ">верх", lvl_s(aHi, a, sizeof a), low ? ">низ" : " низ", lvl_s(aLo, c, sizeof c));
      else snprintf(b, sizeof b, "Уровень %s", lvl_s(low ? aLo : aHi, a, sizeof a));
      u_text(8, 180, b, low ? CL_RED : CL_YELLOW, 0, 38, 38);
      u_text(8, 199, lv_yy(low ? aLo : aHi, info, &x) == 0xFFFF ? "Линия за экраном: нажми + или -" : "", CL_GRAY, 0, 38, 38);
    }
    int k = u_key(60); if (k == K_LOST) { ret = -2; break; } if (k == K_REDRAW) { all = true; continue; }
    if (ISK(k, KEY_OK) || k == (KEY_SEL | EV_LONG << 8)) break;
    if (ISK(k, KEY_SEL)) { if (aKind == AK_OUT) { low = !low; dirty = true; } else break; }
    int d = ISR_(k, KEY_INC) ? 1 : ISR_(k, KEY_DEC) ? -1 : 0; if (!d || !info) continue;
    rp_ = k >> 8 ? rp_ + 1 : 0;
    lv_move(low, d, rp_, info, &x); dirty = true;
  }
  u_live(0); u_flush(); lk_stream(0, 0, 0);
  return ret;
}
static int au_menu(void)
{
  int at = 0;
  for (;;) {
    au_rows(); mExtra = x_au; int r = menu("Метки сами", auN, n_au, &at), e = 0; mExtra = NULL;
    if (r < 0) return r == -2 ? r : 0;
    switch (auRow[r]) {
      case 0: aKind = (aKind + 1) % 5; au_fix(true); break;
      case 1: e = edit_mv(aKind == AK_OUT ? "Верх" : "Уровень", &aHi, true); break;
      case 2: e = edit_mv(aKind == AK_OUT ? "Низ" : "Уровень", &aLo, false); break;
      case 3: aPau = (aPau + 1) % 5; break;
      case 4: aTmo = (aTmo + 1) % 7; break;
      case 5: e = au_live(); break;
    }
    au_save(); if (e == -2) return e;
  }
}
/* ---------- поправка вольт ---------- */
static void cal_push(void)                     /* таблица хранится в ESP; если в DSO другая, отдать */
{
  uint32_t t[10], v = 0; if (feat < 2 || T.run) return;
  for (int k = 0; k < 9; k++) t[k + 1] = (uint32_t)cal_g(k) | (uint32_t)(uint16_t)cal_z(k) << 16;
  if (!lk_get(MOST2_ADDR + offsetof(most2_t, cal), &v) || v == cal_sum(t + 1) || (!v && !K.mask)) return;
  t[0] = OP_CAL | 10 << 8; u_flush(); lk_send(t, 10);
}
static const char *vd_s(int k, char *b, int n) { int m = vs2[k] * 10; if (m >= 1000) snprintf(b, n, "%d В", m / 1000); else if (m >= 100) snprintf(b, n, "0.%d В", m / 100); else snprintf(b, n, "%d мВ", m); return b; }
static uint32_t cal_info(void) { uint32_t v = 0; lk_get(MOST2_ADDR, &v); return v; }
static const char *n_cal(int i, char *b, int n)
{
  char a[20]; if (!i) return "Проверить по мультиметру"; if (i == 10) return "Убрать все поправки";
  int k = i - 1, g = cal_g(k) - 10000; bool d = K.mask >> k & 1;
  if (d || K.mask) snprintf(b, n, "%-6s %s%d.%d %%%s", vd_s(k, a, sizeof a), g < 0 ? "-" : "+", abs(g) / 100, abs(g) % 100 / 10, d ? "  проверено" : "  среднее"); else snprintf(b, n, "%-6s нет", vd_s(k, a, sizeof a));
  return b;
}
/* среднее n раз по 0.15 с, в точках x256; -1 связь пропала, -2 переключили вольты или вход, -3 замеры не идут */
static int cal_avg(int n, uint32_t info, int *out)
{
  most2_t x; int64_t s = 0; uint32_t no = 0; int k = -1; uint32_t t = millis();
  while (k < n) {
    if (u_key(20) == K_LOST) return -1;
    bool ok = false; if (lk_take(100)) { ok = lk_rd(MOST2_ADDR, (uint32_t *)&x, 11); lk_give(); }
    if (ok && x.info != info) return -2;
    if (ok && x.avgn != no) { no = x.avgn; t = millis(); if (k >= 0) s += x.avg; k++; }     /* первое могло начаться до нас */
    if (millis() - t > 2500) return -3;
  }
  *out = s / n / 4 - (512 + x.ofs) * 256; return 0;
}
static const char *cv_s(int k, int mv, char *b, int n) { if (vs2[k] >= 50) return lvl_s(mv, b, n); snprintf(b, n, "%s%d.%03d В", mv < 0 ? "-" : "", abs(mv) / 1000, abs(mv) % 1000); return b; }   /* на мелких положениях нужны милливольты */
static int cal_do_(uint32_t info)              /* 0 готово или отказ, -2 связь */
{
  char a[30], b[360]; int k = k_vs(info), z = 0, m = 0, r; static const char *ti = "Поправка вольт";
  auto bad = [&](int r) { return r == -1 ? -2 : say_screen(ti, r == -2 ? "Во время проверки сдвинули переключатель. Начни сначала" : "DSO не отдаёт замеры. Повтори", CL_YELLOW); };
  bool all = true;
  for (;;) {                                   /* 1: нуль */
    if (all) {
      all = false; u_clear(ti, "OK замерить нуль   SEL назад");
      snprintf(b, sizeof b, "Проверяем положение %s", vd_s(k, a, sizeof a)); u_text(8, 32, b, CL_CYAN, 0, 38, 38);
      u_wrap(56, "1. Нуль. Соедини иглу щупа с его же земляным зажимом и нажми OK", CL_WHITE);
    }
    int q = u_key(200); if (q == K_LOST) return -2; if (q == K_REDRAW) all = true; if (ISK(q, KEY_SEL)) return 0; if (ISK(q, KEY_OK)) break;
  }
  u_text(8, 130, "Меряю", CL_YELLOW, 0, 38, 38); u_flush();
  if ((r = cal_avg(8, info, &z))) return bad(r);
  if (abs(z) > 60 * 256) return say_screen(ti, "Нуль слишком далеко. Щуп соединён со своей землёй? Если да, выставь нуль в осциллографе: SEL до левой метки и держать OK", CL_YELLOW);
  int lo = vs2[k] * 10 * 3, hi = vs2[k] * 10 * 8; all = true; bool set = false; int val = 0; uint32_t t = 0, no = 0; int rp_ = 0;
  if (hi > 30000) { lo = 12000; hi = 30000; }
  for (;;) {                                   /* 2: известное напряжение */
    if (all) {
      all = false; t = 0; u_clear(ti, "+ - число  OK сохранить  SEL назад");
      char d[30]; snprintf(b, sizeof b, "2. Подключи постоянное напряжение от %s до %s и мультиметр туда же", vstr(lo, a, sizeof a), vstr(hi, d, sizeof d)); u_wrap(32, b, CL_WHITE);
      u_wrap(144, "Кнопками + и - поставь то, что показывает мультиметр. Держать: быстрее", CL_GRAY);
    }
    most2_t x; bool got = false; if (lk_take(100)) { got = lk_rd(MOST2_ADDR, (uint32_t *)&x, 11); lk_give(); }
    if (got && x.info != info) return bad(-2);
    if (t && millis() - t > 3000) return bad(-3);
    if (got && (!t || x.avgn != no)) {         /* новое среднее; кнопки при этом не теряются */
      t = millis(); no = x.avgn; m = (int)x.avg / 4 - (512 + x.ofs) * 256;
      int raw = (int)((int64_t)(m - z) * 825 * vs2[k] / (2048LL * 256)); if (!set) val = raw;
      snprintf(b, sizeof b, "DSO без поправки: %s", cv_s(k, raw, a, sizeof a)); u_text(8, 92, b, CL_GREEN, 0, 38, 38);
      snprintf(b, sizeof b, "Мультиметр:       %s", cv_s(k, val, a, sizeof a)); u_text(8, 114, b, CL_YELLOW, 0, 38, 38);
    }
    int q = u_key(60); if (q == K_LOST) return -2; if (q == K_REDRAW) { all = true; continue; }
    if (ISK(q, KEY_SEL)) return 0;
    int d = ISR_(q, KEY_INC) ? 1 : ISR_(q, KEY_DEC) ? -1 : 0;
    if (d) {
      rp_ = q >> 8 ? rp_ + 1 : 0; int st = vs2[k] >= 50 ? 10 : 1; if (!set) val = val / st * st; set = true; val += d * st * (rp_ > 8 ? 10 : 1);
      snprintf(b, sizeof b, "Мультиметр:       %s", cv_s(k, val, a, sizeof a)); u_text(8, 114, b, CL_YELLOW, 0, 38, 38); continue;
    }
    if (!ISK(q, KEY_OK)) continue;
    u_text(8, 190, "Меряю", CL_YELLOW, 0, 38, 38); u_flush();
    if ((r = cal_avg(8, info, &m))) return bad(r);
    int64_t p = m - z; int pm = (int)(p * 825 * vs2[k] / (2048LL * 256));
    if (abs(pm) < lo / 2) { if (say_screen(ti, "Напряжение слишком маленькое, поправка выйдет неточной", CL_YELLOW)) return -2; all = true; continue; }
    int g = (int)(((int64_t)val * 2048 * 256 * 10000 + (p * 825 * vs2[k]) / 2) / (p * 825 * vs2[k]));
    if (g < 8500 || g > 11500) { if (say_screen(ti, "Разница больше 15 %. Проверь: щуп 1:1, вход DC, число с мультиметра", CL_YELLOW)) return -2; all = true; continue; }
    K.g[k] = g; K.z[k] = z / 16; K.mask |= 1u << k; prefs.putBytes("cal", &K, sizeof K);
    g -= 10000; snprintf(b, sizeof b, "Готово. Положение %s: поправка %s%d.%02d %%. Она уже действует в осциллографе, при записи и в просмотре, старые записи тоже пересчитаются", vd_s(k, a, sizeof a), g < 0 ? "-" : "+", abs(g) / 100, abs(g) % 100);
    return say_screen(ti, b, CL_GREEN) == -2 ? -2 : 0;
  }
}
static int cal_menu(void)
{
  int at = 0;
  if (feat < 2) return say_screen("Поправка вольт", "Обнови DSO до новой сборки 2.0", CL_YELLOW);
  for (;;) {
    int r = menu("Поправка вольт", 11, n_cal, &at), e = 0;
    if (r < 0) return r == -2 ? r : 0;
    if (!r) {
      uint32_t info = cal_info();
      if (info >> 8) e = say_screen("Поправка вольт", "Поставь переключатель входа на DC и повтори", CL_YELLOW);
      else if (!lk_stream(3, 1 << 15, 0)) e = say_screen("Поправка вольт", "DSO не начал измерять", CL_RED);
      else { e = cal_do_(info); u_flush(); lk_stream(0, 0, 0); cal_push(); }
    }
    if (r == 10 && K.mask) { int a = 0; e = menu("Убрать все поправки?", 2, n_del, &a); if (e == 1) { memset(&K, 0, sizeof K); prefs.putBytes("cal", &K, sizeof K); cal_push(); } if (e != -2) e = 0; }
    if (e == -2) return e;
  }
}
static int clock_set(void)                     /* взять время по Wi-Fi и выключить его */
{
  bool was = wifiWant; int r = need_net("Часы");
  if (r > 0) {
    u_clear("Часы", "SEL назад"); u_text(8, 60, "Спрашиваю время в интернете", CL_WHITE, 0, 0, 38); r = 0;
    configTzTime("EET-2EEST,M3.5.0/3,M10.5.0/4", "pool.ntp.org", "time.google.com");
    uint32_t t0 = millis(); while (time(NULL) < 1700000000 && millis() - t0 < 20000 && !r) { int k = u_key(200); if (k == K_LOST) r = -2; if (ISK(k, KEY_SEL)) break; }
    if (!r && time(NULL) < 1700000000 && millis() - t0 >= 20000) r = say_screen("Часы", "Время не пришло. Проверь, что в домашней сети есть интернет", CL_RED);
  }
  wifiWant = was;
  return r;
}
/* ---------- настройки ---------- */
static const char *n_set(int i, char *b, int n)
{
  static const char *const d[4] = { "до остановки", "1 мин", "10 мин", "60 мин" };
  if (i == 0) snprintf(b, n, "Режим: %s", mdName[recMode]);
  if (i == 1) snprintf(b, n, "Длительность: %s", d[recDur]);
  if (i == 2) snprintf(b, n, "Метки сами: %s", akName[aKind]);
  if (i == 3) return "Поправка вольт";
  if (i == 4) { time_t t = time(NULL); struct tm k; localtime_r(&t, &k); if (t > 1700000000) strftime(b, n, "Часы: %d.%m.%Y %H:%M", &k); else snprintf(b, n, "Часы: не стоят, взять по Wi-Fi"); }
  if (i == 5) return "Сервис: карта, прошивки, тесты";
  return b;
}
static int settings(void)
{
  int at = 0;
  for (;;) {
    int r = menu("Настройки", 6, n_set, &at), e = 0;
    if (r < 0) return r == -2 ? r : 0;
    if (r == 0) { recMode = (recMode + 1) % 3; prefs.putInt("rmode", recMode); }
    if (r == 1) { recDur = (recDur + 1) & 3; prefs.putInt("rdur", recDur); }
    if (r == 2) e = au_menu();
    if (r == 3) e = cal_menu();
    if (r == 4) e = clock_set();
    if (r == 5) e = main_menu(true);
    if (e == -2) return e;
  }
}
/* ---------- меню «Запись» ---------- */
static const char *n_rmain(int i, char *, int) { static const char *t[4] = { "Начать запись", "Просмотр", "Настройки", "Выход в осциллограф" }; return t[i]; }
static void x_rmain(bool all)
{
  static bool wait; char a[40], b[120];
  if (all) { snprintf(b, sizeof b, "Режим: %s", mdName[recMode]); u_text(8, 124, b, CL_CYAN, 0, 38, 38); wait = true; if (T.run) u_text(8, 142, "Проверяю карту", CL_GRAY, 0, 38, 38); }
  if (!wait || T.run) return;
  wait = false;
  if (T.kind == TJ_CARD && T.ok == 2) { u_wrap(142, card_why(), CL_RED); return; }
  uint32_t mb = C.freemb; uint64_t s = (uint64_t)mb * 1000000 / 1025 * 992 / rec_bps(recMode), f = (uint64_t)FMAX * 992 / 1025 * CH / rec_bps(recMode);
  snprintf(b, sizeof b, "Карта: свободно %u.%u ГБ", UU(mb / 1000), UU(mb % 1000 / 100)); u_text(8, 142, b, CL_WHITE, 0, 38, 38);
  snprintf(b, sizeof b, "Хватит на %s", tstr(s, a, sizeof a)); u_text(8, 160, b, CL_WHITE, 0, 38, 38);
  if (s > f) { snprintf(b, sizeof b, "Одна запись до %s", tstr(f, a, sizeof a)); u_text(8, 178, b, CL_WHITE, 0, 38, 38); }
}
static void rec_ui(void)
{
  int at = 0; uint32_t v = 0;
  feat = lk_get(MOST2_ADDR + offsetof(most2_t, feat), &v) && v < 100 ? v : 0;
  cal_push();
  if (T.run && (T.kind == TJ_DSO ? dso_rec() : test_screen()) == -2) return;
  for (;;) {
    if (!T.run) tst_start(TJ_CARD);
    mExtra = x_rmain; int r = menu("Запись", 4, n_rmain, &at), e = 0; mExtra = NULL;
    if (r == 0) {
      for (int i = 0; i < 80 && T.run && T.kind == TJ_CARD; i++) if (u_key(100) == K_LOST) return;
      if (!tst_start(TJ_DSO)) e = say_screen("Занято", "ESP сейчас занята, подожди и повтори", CL_YELLOW); else e = dso_rec();
    }
    if (r == 1) e = recs();
    if (r == 2) e = settings();
    if (r == 3 || r == -1) {                   /* обратно в осциллограф */
      for (int i = 0; i < 80 && T.run; i++) delay(100);
      uint32_t c = OP_EXIT | 1 << 8; lk_send(&c, 1);
      for (int i = 0; i < 100; i++) { if (lk_poll() == LK_OK && M.ver & MV_SCOPE) return; delay(20); }
      return;
    }
    if (r == -2 || e == -2) return;
  }
}
/* Один раз после включения питания: взять время по домашнему Wi-Fi и выключить его. На экране ничего, только
   значок записи серый, пока TP12 не поднята. Потом перезапуск: Wi-Fi раздробил память, а записи нужен целый буфер.
   Часы программный перезапуск переживают */
RTC_NOINIT_ATTR static uint32_t SYN;
static void clock_sync(void)
{
  static bool done = false;
  if (done) return;
  done = true;
  int r = esp_reset_reason();
  bool again = SYN == RTMAGIC && r != ESP_RST_POWERON && r != ESP_RST_BROWNOUT;   /* уже пробовали с последнего включения питания */
  if (again || !nnet || time(NULL) > 1700000000 || wifiWant || wifiOn || busy || T.run) return;
  syncing = true;
  pool_free(); umnt();
  WiFi.persistent(false); WiFi.setAutoReconnect(false); WiFi.mode(WIFI_STA);
  uint32_t t0 = millis(); bool on = false;
  int n = WiFi.scanNetworks();
  for (int i = 0; i < nnet && !on && !wifiWant; i++) {
    bool seen = false; for (int j = 0; j < n; j++) if (WiFi.SSID(j) == ns_[i]) seen = true;
    if (!seen) continue;
    WiFi.begin(ns_[i], np_[i]);
    for (uint32_t t = millis(); !on && millis() - t < 12000 && millis() - t0 < 30000 && !wifiWant; on = WiFi.status() == WL_CONNECTED) delay(50);
  }
  WiFi.scanDelete();
  if (on) {
    configTzTime("EET-2EEST,M3.5.0/3,M10.5.0/4", "pool.ntp.org", "time.google.com");
    while (time(NULL) < 1700000000 && millis() - t0 < 30000 && !wifiWant) delay(50);
  }
  WiFi.disconnect(false); delay(50); WiFi.mode(WIFI_OFF);
  if (!wifiWant) { SYN = RTMAGIC; esp_ota_mark_app_valid_cancel_rollback(); delay(50); ESP.restart(); }
  syncing = false;                             /* держали BOOT: дальше Wi-Fi включит loop() */
}
/* На экране осциллограф: провода DIO/CLK молчат, чтобы не мешать замерам. TP12 поднята: «ESP на месте».
   DSO поднимет TP11, когда на значке записи нажмут OK */
static void scope_wait(void)
{
  gpio_num_t in = (gpio_num_t)tpin[0], out = (gpio_num_t)tpin[1];
  uint32_t t = millis(); int up = 0;
  if (busy) { delay(50); return; }
  tp_free(); clock_sync();
  t = millis();
  gpio_set_pull_mode(in, GPIO_PULLDOWN_ONLY);
  gpio_set_level(out, 1); gpio_set_direction(out, GPIO_MODE_OUTPUT);
  while (!busy) {
    delay(10);
    up = gpio_get_level(in) ? up + 1 : 0;
    if (up > 2) { delay(20); if (lk_poll() == LK_OK && !(M.ver & MV_SCOPE)) break; up = 0; delay(100); }
    if (millis() - t > 5000) { t = millis(); int r = lk_poll(); if (r != LK_OK || !(M.ver & MV_SCOPE)) break; }  /* изредка: жив ли DSO */
  }
  gpio_set_level(out, 0); tp_free();
}
