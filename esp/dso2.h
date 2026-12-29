/* Меню «Запись» на экране DSO 2.0 */
#pragma once
static const uint16_t vs2[9] = { 500, 200, 100, 50, 20, 10, 5, 2, 1 };        /* вольт на деление, шаг 10 мВ */
static int k_vs(uint32_t info) { int k = (int)(info & 255) - 4; return k < 0 ? 0 : k > 8 ? 8 : k; }
static int pt_mv(int pt, uint32_t info) { return pt * 825 * (int)vs2[k_vs(info)] / 2048; }          /* точки от нуля в милливольты */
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
static int live_screen(void)
{
  bool all = true, stop = false; uint32_t t = 0, lm = 0, info = R.h.info; most2_t x; char a[40], b[80], c[40];
  memset(&x, 0, sizeof x); uGap = 15;
  int ret = 0;
  while (T.run && R.st == 1) {
    if (all) {
      all = false; t = lm = 0;
      u_fill(0, 0, 320, 22, CL_RED); u_text(8, 3, "ИДЁТ ЗАПИСЬ", CL_WHITE, CL_RED, 0, 20);
      u_fill(0, 22, 320, 218, 0); u_foot(stop ? "Останавливаю" : "OK метка  + - развёртка  SEL 1 с: стоп");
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
      vstr(pt_mv(x.lmin, info), a, sizeof a); vstr(pt_mv(x.lmax, info), c, sizeof c);
      snprintf(b, sizeof b, "Мин %s  Макс %s", a, c);
      u_text(8, 160, lvT[lvTb], CL_CYAN, 0, 8, 8); u_text(80, 160, b, CL_WHITE, 0, 29, 29);
      snprintf(b, sizeof b, "Осталось %s", tstr(e > s ? e - s : 0, a, sizeof a)); u_text(8, 178, b, CL_WHITE, 0, 38, 38);
      if (lo) snprintf(b, sizeof b, "Потеряно %u мс", UU(rec_ms((uint64_t)lo * FR_DATA, R.h.div2))); else snprintf(b, sizeof b, "Потеряно 0");
      u_text(8, 196, b, lo ? CL_RED : CL_GREEN, 0, 20, 20);
      snprintf(b, sizeof b, "Меток %u", UU(R.nm)); u_text(200, 196, b, CL_ORANGE, 0, 12, 12);
    }
    if (lm && millis() - lm > 300) { lm = 0; u_fill(0, 216, 320, 2, 0); }
    int k = u_key(60);
    if (k == K_LOST) { ret = -2; break; }
    if (k == K_REDRAW) { all = true; continue; }
    if (stop) continue;
    if (ISK(k, KEY_OK) && R.nm < NMARK) { R.m[R.nm] = X.next * FR_DATA; R.nm = R.nm + 1; u_fill(0, 216, 320, 2, CL_ORANGE); lm = millis(); t = 0; }
    if (ISK(k, KEY_INC) && lvTb + 1 < LV_NTB) { lvTb++; u_live(1); t = 0; }
    if (ISK(k, KEY_DEC) && lvTb) { lvTb--; u_live(1); t = 0; }
    if (k == (KEY_SEL | EV_LONG << 8)) { stop = true; R.stop = 1; u_foot("Останавливаю"); }
  }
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
static int rec_view(void)                      /* вся запись на одном экране; 1: удалить */
{
  const head_t *h = &R.h; char a[40], b[100], c[40];
  uint32_t ms = rec_ms((uint64_t)h->n * CH, h->div2);
  for (;;) {
    snprintf(b, sizeof b, "Запись %04u", UU(h->no));
    u_clear(b, "OK удалить   SEL назад");
    if (h->t0) { time_t q = h->t0; struct tm k; localtime_r(&q, &k); strftime(a, sizeof a, "%d.%m.%y %H:%M", &k); u_text(200, 3, a, CL_WHITE, CL_BLUE, 14, 14); }
    int lo = h->lo, hi = h->hi; if (lo > hi) lo = 0, hi = 255;
    int md = lo + hi, sp = hi - lo + 4; if (sp < 12) sp = 12;             /* размах с запасом; md удвоенный */
    int top = (md + sp) / 2, z = (512 + h->ofs) / 4;
    u_fill(9, 27, 302, 1, CL_DARK); u_fill(9, 156, 302, 1, CL_DARK);
    for (int q = 0; q < 2; q++) {
      uint32_t *p = u_get(4 + 75); p[0] = OP_COLS | 79 << 8 | 150u << 16; p[1] = (10 + q * 150) | 28 << 16; p[2] = 128; p[3] = CL_GREEN;
      uint8_t *o = (uint8_t *)(p + 4);
      for (int i = 0; i < 150; i++, o += 2) {
        int L = R.col[(i + q * 150) * 2], H = R.col[(i + q * 150) * 2 + 1];
        if (L > H) { o[0] = 127; o[1] = 127; continue; }
        int y0 = (top - H) * 127 / sp, y1 = (top - L) * 127 / sp; o[0] = y0 < 0 ? 0 : y0; o[1] = y1 > 127 ? 127 : y1;
      }
    }
    int yz = (top - z) * 127 / sp; if (yz >= 0 && yz < 128) { u_fill(2, 28 + yz, 7, 1, CL_YELLOW); u_fill(311, 28 + yz, 7, 1, CL_YELLOW); }   /* где ноль */
    for (uint32_t i = 0; i < h->nm; i++) { int x = (uint64_t)R.m[i] * 300 / ((uint64_t)h->n * CH); u_fill(10 + (x > 299 ? 299 : x), 157, 1, 5, CL_ORANGE); }
    for (uint32_t i = 0; i < h->ngap; i++) {                              /* здесь данные пропали */
      uint64_t N = (uint64_t)h->n * CH; int x = (uint64_t)R.gp[i] * 300 / N, w = ((uint64_t)R.gp[i] + R.gl[i]) * 300 / N - x + 1;
      if (x > 299) x = 299; if (x + w > 300) w = 300 - x;
      u_fill(10 + x, 28, w, 128, CL_RED);
    }
    vstr(pt_mv(lo * 4 - 512 - h->ofs, h->info), a, sizeof a); vstr(pt_mv(hi * 4 - 512 - h->ofs, h->info), c, sizeof c);
    snprintf(b, sizeof b, "Мин %s  Макс %s", a, c); u_text(8, 164, b, CL_WHITE, 0, 38, 38);
    snprintf(b, sizeof b, "Длина %s, %s", dur_s(ms, a, sizeof a), mdName[h->mode]); u_text(8, 182, b, CL_CYAN, 0, 38, 38);
    uint32_t lost = rec_ms((uint64_t)h->lost * FR_DATA, h->div2);
    snprintf(b, sizeof b, "Меток %u, потеряно %u мс%s", UU(h->nm), UU(lost), h->state == 3 ? ", был обрыв" : h->nch ? ", вольты меняли" : ""); u_text(8, 200, b, h->lost ? CL_RED : CL_WHITE, 0, 38, 38);
    for (;;) { int k = u_key(200); if (k == K_LOST) return -2; if (k == K_REDRAW) break; if (ISK(k, KEY_SEL)) return 0; if (ISK(k, KEY_OK)) return 1; }
  }
}
static int recs(void)
{
  int at = 0; bool load = true;
  for (;;) {
    int e;
    if (load) { e = run_test(TJ_LIST, true); if (e) return e; if (T.ok != 1) return 0; load = false; }
    int r = menu("Просмотр", nrl, n_rec, &at);
    if (r < 0) return r == -2 ? r : 0;
    openNo = rl[r].no;
    e = run_test(TJ_OPEN, true); if (e) return e;
    if (T.ok != 1) continue;
    e = rec_view(); if (e == -2) return e;
    if (e == 1) {
      int a = 0; char t[40]; snprintf(t, sizeof t, "Удалить запись %04d?", openNo);
      e = menu(t, 2, n_del, &a); if (e == -2) return e;
      if (e == 1) { snprintf(delName, sizeof delName, "REC%04d.DSO", openNo); e = run_test(TJ_DEL, true); if (e) return e; load = true; }
    }
  }
}
/* ---------- настройки ---------- */
static const char *n_set(int i, char *b, int n)
{
  static const char *const d[4] = { "до остановки", "1 мин", "10 мин", "60 мин" };
  if (i == 0) snprintf(b, n, "Режим: %s", mdName[recMode]);
  if (i == 1) snprintf(b, n, "Длительность: %s", d[recDur]);
  if (i == 2) return "Сервис: карта, прошивки, тесты";
  return b;
}
static int settings(void)
{
  int at = 0;
  for (;;) {
    int r = menu("Настройки", 3, n_set, &at), e = 0;
    if (r < 0) return r == -2 ? r : 0;
    if (r == 0) { recMode = (recMode + 1) % 3; prefs.putInt("rmode", recMode); }
    if (r == 1) { recDur = (recDur + 1) & 3; prefs.putInt("rdur", recDur); }
    if (r == 2) e = main_menu(true);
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
  int at = 0;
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
