/* Меню на экране DSO. Всё рисует ESP короткими командами, DSO только показывает и сообщает о кнопках */
#pragma once
enum { K_NONE = 0, K_REDRAW = 0x1000, K_LOST = 0x2000 };
static uint32_t ob[200]; static int on_;       /* накопленные команды */
static uint32_t uEpoch, uEv, uMs, uMsAt; static bool uUp; static int uGap = 6;   /* uGap: как часто спрашивать DSO, мс */

static void u_flush(void) { if (on_) { lk_send(ob, on_); on_ = 0; } }
static uint32_t *u_get(int n) { if (on_ + n > 200) u_flush(); uint32_t *p = ob + on_; on_ += n; return p; }
static void u_fill(int x, int y, int w, int h, int c)
{
  uint32_t *p = u_get(4); p[0] = OP_FILL | 4 << 8; p[1] = x | y << 16; p[2] = w | h << 16; p[3] = c;
}
static int u8len(const char *s) { int n = 0; for (; *s; s++) if ((*s & 0xC0) != 0x80) n++; return n; }
/* строка не длиннее max знаков, остаток до pad закрашивается */
static void u_text(int x, int y, const char *s, int fg, int bg, int pad, int max)
{
  int b = 0, n = 0;
  while (s[b] && b < 160) { if ((s[b] & 0xC0) != 0x80 && n++ == max) break; b++; }
  int w = 3 + (b + 4) / 4;
  uint32_t *p = u_get(w); p[w - 1] = 0;
  p[0] = OP_TEXT | w << 8 | (uint32_t)pad << 16; p[1] = x | y << 16; p[2] = fg | (uint32_t)bg << 16;
  memcpy(p + 3, s, b); memset((char *)(p + 3) + b, 0, (w - 3) * 4 - b);
}
/* опрос DSO. Возвращает кнопку: код | вид << 8, либо K_REDRAW, K_LOST */
static int u_key(int ms)
{
  uint32_t t0 = millis(); u_flush();
  for (;;) {
    int r = lk_poll();
    if (r == LK_OK) {
      if (M.ver & MV_SCOPE) return K_LOST;            /* на экране осциллограф, меню закрыто */
      uint32_t n = millis();
      if (M.ms != uMs) { uMs = M.ms; uMsAt = n; }
      else if (n - uMsAt > 1500) return K_LOST;       /* часы стоят: программа в DSO зависла или её нет */
      if (M.epoch != uEpoch) { uEpoch = M.epoch; uEv = M.evn; return K_REDRAW; }
      if (uEv != M.evn) { if (M.evn - uEv > 8) uEv = M.evn - 1; return M.ev[uEv++ & 7]; }
    } else if (r == LK_BUSY) uMsAt = millis();
    else if (millis() - uMsAt > 1500) return K_LOST;
    if (millis() - t0 >= (uint32_t)ms) return K_NONE;
    delay(uGap);
  }
}
#define ISK(k, c) (((k) & 0xFFF) == (c))                       /* нажатие */
#define ISR_(k, c) (((k) & 0xFF) == (c) && (k) >> 8 <= EV_REPEAT)  /* нажатие или удержание */
static void u_head(const char *t)
{
  u_fill(0, 0, 320, 22, CL_BLUE); u_text(8, 3, t, CL_WHITE, CL_BLUE, 0, 28);
}
static void u_wifi(bool force)                 /* состояние Wi-Fi в правом верхнем углу */
{
  static int was = -1;
  int s = !wifiOn ? 0 : WiFi.status() == WL_CONNECTED ? 2 : 1;
  if (s == was && !force) return;
  was = s;
  static const char *n[3] = { "         ", "    Wi-Fi", "Wi-Fi дом" }; static const int c[3] = { CL_GRAY, CL_YELLOW, CL_GREEN };
  u_text(240, 3, n[s], c[s], CL_BLUE, 9, 9);
}
static void u_foot(const char *t) { u_fill(0, 218, 320, 1, CL_DARK); u_text(8, 222, t, CL_FOOT, CL_BLACK, 38, 38); }
static void u_clear(const char *t, const char *f) { u_fill(0, 22, 320, 218, CL_BLACK); u_head(t); u_wifi(true); u_foot(f); }
#define MOVE "+ - выбор   OK войти   SEL назад"
#define ROWS 10
/* меню. Возвращает номер, -1 назад, -2 связь пропала. name(i) даёт текст пункта */
typedef const char *(*name_t)(int i, char *b, int n);
static void (*mExtra)(bool all) = NULL;        /* что ещё нарисовать под пунктами */
static void m_row(int i, int top, int cur, int n, name_t f)
{
  char b[160] = ""; int y = 28 + (i - top) * 19; bool s = i == cur;
  const char *t = i < n ? f(i, b, sizeof b) : "";
  int bg = s && i < n ? CL_YELLOW : CL_BLACK;
  u_fill(4, y - 1, 304, 1, bg); u_fill(4, y, 4, 16, bg); u_fill(4, y + 16, 304, 1, bg);
  u_text(8, y, t, bg ? CL_BLACK : CL_WHITE, bg, 37, 37); u_fill(304, y, 4, 16, bg);
}
static bool u_held(void)                       /* OK нажали: 1 держат секунду, 0 отпустили раньше */
{
  for (;;) {
    int k = u_key(20); if (k == K_LOST || k == K_REDRAW) return false;
    if (k == (KEY_OK | EV_LONG << 8)) return true;
    if (k == K_NONE && !(M.keys & KEY_OK)) return false;
  }
}
static int menu(const char *title, int n, name_t f, int *at, bool back = true, bool *del = NULL)      /* del: в списке можно удалять, держа OK */
{
  int cur = *at, top = 0; bool all = true;
  uint32_t t = 0;
  if (cur >= n) cur = n ? n - 1 : 0;
  for (;;) {
    int o = top;
    if (cur < top) top = cur; if (cur >= top + ROWS) top = cur - ROWS + 1;
    if (o != top) for (int i = top; i < top + ROWS; i++) m_row(i, top, cur, n, f);
    if (all) { u_clear(title, del ? n ? "OK войти, держать: удалить  SEL назад" : "SEL назад" : back ? MOVE : "+ - выбор   OK войти"); for (int i = top; i < top + ROWS && i < n; i++) m_row(i, top, cur, n, f); if (!n) u_text(8, 60, "Пусто", CL_GRAY, 0, 0, 20); if (mExtra) mExtra(true); all = false; }
    else if (mExtra) mExtra(false);
    if (n > ROWS) { int h = 188 * ROWS / n, y = 28 + (188 - h) * top / (n - ROWS); u_fill(312, 28, 4, y - 28, CL_DARK); u_fill(312, y, 4, h, CL_WHITE); u_fill(312, y + h, 4, 216 - y - h, CL_DARK); }
    int k = u_key(200);
    if (k == K_LOST) return -2;
    if (k == K_REDRAW) { all = true; continue; }
    if (millis() - t > 500) { t = millis(); u_wifi(false); }
    int w = cur;
    if (ISR_(k, KEY_INC) && n) cur = cur ? cur - 1 : k >> 8 ? 0 : n - 1;
    if (ISR_(k, KEY_DEC) && n) cur = cur + 1 < n ? cur + 1 : k >> 8 ? cur : 0;
    if (w != cur && cur >= top && cur < top + ROWS) { m_row(w, top, cur, n, f); m_row(cur, top, cur, n, f); }
    if (ISK(k, KEY_OK) && n) { if (del) *del = u_held(); *at = cur; return cur; }
    if (ISK(k, KEY_SEL) && back) { *at = cur; return -1; }
  }
}
/* текст с переносом по словам на экран; возвращает следующую строку */
static int u_wrap(int y, const char *s, int col)
{
  while (*s && y <= 200) {
    int n = 0, b = 0, cut = 0;
    while (s[b] && s[b] != '\n') { if ((s[b] & 0xC0) != 0x80) { if (n == 38) break; n++; if (s[b] == ' ') cut = b; } b++; }
    if (!s[b] || s[b] == '\n') cut = b; else if (s[b] == ' ' || !cut) cut = b;
    char t[160]; int c = cut < 158 ? cut : 158; memcpy(t, s, c); t[c] = 0;
    u_text(8, y, t, col, 0, 38, 38); y += 18;
    s += cut; while (*s == ' ') s++; if (*s == '\n') s++;
  }
  return y;
}
static int say_screen(const char *title, const char *text_, int col)      /* сообщение, любая кнопка закрывает */
{
  for (;;) {
    u_clear(title, "OK назад"); u_wrap(34, text_, col);
    for (;;) { int k = u_key(200); if (k == K_LOST) return -2; if (k == K_REDRAW) break; if (ISK(k, KEY_OK) || ISK(k, KEY_SEL)) return 0; }
  }
}
static void u_bar(int pct)
{
  int w = 304 * (pct < 0 ? 0 : pct > 100 ? 100 : pct) / 100;
  u_fill(8, 211, w, 5, CL_GREEN); u_fill(8 + w, 211, 304 - w, 5, CL_DARK);
}
/* ход теста. Строки перерисовываются, только если изменились */
static int test_screen(bool quick = false)
{
  static char was[TLN][160]; char ti[60] = ""; int pct = -2; bool run = true, all = true;
  for (;;) {
    bool r = T.run;
    if (quick && !r && T.ok == 1) return 0;
    if (T.kind == TJ_DSO && R.st == 1) return 5;           /* запись пошла: у неё свой экран */
    if (all || strcmp(ti, T.title) || r != run) {
      run = r; memcpy(ti, T.title, sizeof ti);
      if (all || r) { u_clear(ti, r ? "SEL остановить" : "OK назад"); memset(was, 0, sizeof was); pct = -2; }
      else { u_head(ti); u_wifi(true); u_foot("OK назад"); }
      all = false;
    }
    for (int i = 0; i < TLN; i++) {
      char t[160]; memcpy(t, T.ln[i], 160); t[159] = 0;
      if (!strcmp(t, was[i])) continue;
      memcpy(was[i], t, 160);
      int c = *t == 1 ? CL_GREEN : *t == 2 ? CL_RED : *t == 3 ? CL_YELLOW : CL_WHITE;
      const char *s = t + (*t > 0 && *t < 4);
      if (i == 8 && u8len(s) > 38) { u_wrap(28 + i * 18, s, c); continue; }
      /* длинная строка: продолжение ложится на следующие, они в это время пустые */
      if (u8len(s) > 38) u_wrap(28 + i * 18, s, c); else u_text(8, 28 + i * 18, s, c, 0, 38, 38);
    }
    int p = T.pct; if (p != pct) { pct = p; if (p >= 0) u_bar(p); else u_fill(8, 211, 304, 5, 0); }
    int k = u_key(100);
    if (k == K_LOST) return -2;
    if (k == K_REDRAW) { all = true; continue; }
    u_wifi(false);
    if (r && ISK(k, KEY_SEL)) { T.stop = 1; u_foot("Останавливаю"); }
    if (!r && !T.run && (ISK(k, KEY_OK) || ISK(k, KEY_SEL))) return 0;
  }
}
static int run_test(int j, bool quick = false)
{
  for (int i = 0; i < 80 && T.run && T.kind == TJ_CARD; i++) if (u_key(100) == K_LOST) return -2;   /* карту проверяли в фоне */
  if (!tst_start(j)) return say_screen("Занято", "ESP сейчас занята: идёт работа со страницы. Подожди и повтори", CL_YELLOW);
  return test_screen(quick);
}
/* ---------- экран и кнопки ---------- */
static int8_t sinT(int a) { a &= 63; int s = a >= 32; a &= 31; int v = a * (32 - a) * 100 / 256; return s ? -v : v; }
static int keys_test(void)
{
  static const char *nm[4] = { "SEL", " - ", " + ", " OK" };
  int cnt[4] = { 0 }; uint32_t mx = 0, sum = 0, n = 0, fr = 0, t0 = 0, tf = 0, fps = 0; bool all = true; int lit = -1; uint32_t tl_ = 0, ph = 0;
  for (;;) {
    if (all) {
      u_clear("Экран и кнопки", "Держи SEL: закончить");
      u_text(8, 30, "Нажми каждую кнопку несколько раз", CL_WHITE, 0, 0, 38);
      for (int i = 0; i < 4; i++) u_fill(8 + i * 78, 54, 70, 36, CL_DARK);
      for (int i = 0; i < 4; i++) { u_text(31 + i * 78, 64, nm[i], CL_WHITE, CL_DARK, 0, 3); char b[12]; snprintf(b, sizeof b, "%d", cnt[i]); u_text(39 + i * 78, 94, b, CL_YELLOW, 0, 4, 4); }
      all = false; lit = -1; t0 = millis(); fr = 0;
    }
    if (lit >= 0 && millis() - tl_ > 120) { u_fill(8 + lit * 78, 54, 70, 10, CL_DARK); u_fill(8 + lit * 78, 80, 70, 10, CL_DARK); u_text(31 + lit * 78, 64, nm[lit], CL_WHITE, CL_DARK, 0, 3); lit = -1; }
    if (millis() - tf >= 40) {                 /* бегущая волна: 304 столбика, как будет при просмотре записи */
      tf = millis(); ph++;
      uint8_t c[152 * 2];
      for (int h = 0; h < 2; h++) {
        for (int i = 0; i < 152; i++) { int x = i + h * 152 + ph * 3, a = 27 + sinT(x) * 25 / 100, b = 27 + sinT(x + 1) * 25 / 100; if (a > b) { int t = a; a = b; b = t; } c[i * 2] = a; c[i * 2 + 1] = b + 1; }
        uint32_t *p = u_get(4 + 76); p[0] = OP_COLS | 80 << 8 | 152u << 16; p[1] = (8 + h * 152) | 137 << 16; p[2] = 56; p[3] = CL_GREEN; memcpy(p + 4, c, 304);
      }
      u_flush(); fr++;
      if (millis() - t0 > 1000) { fps = fr * 1000 / (millis() - t0); fr = 0; t0 = millis(); char b[60]; snprintf(b, sizeof b, "Кадров в секунду: %u", UU(fps)); u_text(8, 197, b, CL_CYAN, 0, 38, 38); }
    }
    int k = u_key(5);
    if (k == K_LOST) return -2;
    if (k == K_REDRAW) { all = true; continue; }
    if (k == (KEY_SEL | EV_LONG << 8)) break;
    if (k && k >> 8 == EV_PRESS) for (int i = 0; i < 4; i++) if (k & 1 << i) {
      u_fill(8 + i * 78, 54, 70, 10, CL_YELLOW); u_fill(8 + i * 78, 80, 70, 10, CL_YELLOW); u_text(31 + i * 78, 64, nm[i], CL_YELLOW, CL_DARK, 0, 3);
      uint32_t m = 1 << 8 | OP_MARK; memcpy(u_get(1), &m, 4); u_flush();
      cnt[i]++; lit = i; tl_ = millis();
      delay(4); uint32_t v = 0; lk_get(MOFF(mark), &v); v /= 100;
      n++; sum += v; if (v > mx) mx = v;
      char b[90]; snprintf(b, sizeof b, "%d", cnt[i]); u_text(39 + i * 78, 94, b, CL_YELLOW, 0, 4, 4);
      snprintf(b, sizeof b, "Ответ %u.%u мс, самый долгий %u.%u мс", UU(v / 10), UU(v % 10), UU(mx / 10), UU(mx % 10)); u_text(8, 116, b, CL_WHITE, 0, 38, 38);
    }
  }
  rep_head("ЭКРАН И КНОПКИ");
  rep("Нажатий: SEL %d, - %d, + %d, OK %d", cnt[0], cnt[1], cnt[2], cnt[3]);
  if (n) rep("Ответ экрана: средний %u.%u мс, самый долгий %u.%u мс", UU(sum / n / 10), UU(sum / n % 10), UU(mx / 10), UU(mx % 10));
  rep("Кадров в секунду: %u", UU(fps));
  bool ok = cnt[0] && cnt[1] && cnt[2] && cnt[3] && mx < 500;
  rep("Итог: %s", ok ? "хорошо" : mx >= 500 ? "экран отвечает медленнее 50 мс" : "не все кнопки проверены");
  return 0;
}
/* ---------- меню «Тесты» ---------- */
static void rec_next(void)
{
  static const uint16_t v[] = { 60, 180, 600, 1800, 3600 }; int i = 0;
  while (i < 5 && v[i] != recSec) i++;
  recSec = v[(i + 1) % 5]; prefs.putInt("sec", recSec);
}
static const char *n_auto(int i, char *b, int n)
{
  uint32_t m = (at_est() + 59) / 60;
  if (i == 0) { if (m >= 60) snprintf(b, n, "Запустить, займёт %u ч %u мин", UU(m / 60), UU(m % 60)); else snprintf(b, n, "Запустить, займёт %u мин", UU(m)); }
  else if (i <= AT_N) snprintf(b, n, "[%c] %s", atMask >> (i - 1) & 1 ? 'x' : ' ', atName[i - 1]);
  else if (i == AT_N + 1) snprintf(b, n, "Время записи: %u мин", UU(recSec / 60));
  else snprintf(b, n, "Повторить, раз: %u", atReps);
  return b;
}
static int automenu(void)
{
  int at = 0;
  for (;;) {
    int r = menu("Автотест", AT_N + 3, n_auto, &at);
    if (r < 0) return r == -2 ? r : 0;
    if (!r) { if (!atMask) { if (say_screen("Автотест", "Отметь хотя бы один тест", CL_YELLOW)) return -2; continue; } return run_test(TJ_AUTO); }
    if (r <= AT_N) { atMask ^= 1 << (r - 1); prefs.putInt("am", atMask); }
    else if (r == AT_N + 1) rec_next();
    else { static const uint8_t v[] = { 1, 2, 3, 5, 10, 20 }; int i = 0; while (i < 6 && v[i] != atReps) i++; atReps = v[(i + 1) % 6]; prefs.putInt("ar", atReps); }
  }
}
static const char *n_tests(int i, char *b, int n)
{
  static const char *t[5] = { "Автотест, без кнопок", "Провода", "Экран и кнопки", "Запись с DSO на карту", "Проверка файла" };
  if (i < 5) return t[i];
  snprintf(b, n, "Время записи: %u мин", UU(recSec / 60)); return b;
}
static int tests(void)
{
  static int at = 0;
  for (;;) {
    int r = menu("Тесты", 6, n_tests, &at);
    if (r < 0) return r;
    int e = 0;
    if (r == 0) e = automenu();
    if (r == 1) e = run_test(TJ_WIRES);
    if (r == 2) e = keys_test();
    if (r == 3) e = run_test(TJ_REC);
    if (r == 4) e = run_test(TJ_VER);
    if (r == 5) rec_next();
    if (e == -2) return e;
  }
}
/* ---------- меню «Карта» ---------- */
static const char *n_files(int i, char *b, int n)
{
  file_t *f = &fl[i]; char z[20];
  if (f->dir) strcpy(z, "папка"); else if (f->kb > 9999) snprintf(z, sizeof z, "%u МБ", UU(f->kb / 1024)); else snprintf(z, sizeof z, "%u КБ", UU(f->kb));
  int c = u8len(f->name), k = 36 - u8len(z);
  if (c <= k - 1) snprintf(b, n, "%s%*s%s", f->name, k - c, "", z);
  else { int q = 0, m = 0; while (f->name[q] && !((f->name[q] & 0xC0) != 0x80 && m++ == k - 2)) q++; snprintf(b, n, "%.*s~ %s", q, f->name, z); }
  return b;
}
static const char *n_del(int i, char *, int) { return i ? "Удалить" : "Назад"; }
static int files(void)
{
  int at = 0;
  for (;;) {
    int e = run_test(TJ_DIR, true); if (e) return e;
    if (T.ok != 1) return 0;
    int r = menu("Файлы на карте", nfl, n_files, &at);
    if (r < 0) return r == -2 ? r : 0;
    int a = 0; snprintf(delName, sizeof delName, "%s", fl[r].name);
    e = menu(delName, 2, n_del, &a);
    if (e == -2) return e;
    if (e == 1) { e = run_test(TJ_DEL, true); if (e) return e; }
  }
}
static const char *n_fmt(int i, char *, int) { return i ? "Да, стереть всё и форматировать" : "Нет, назад"; }
static const char *n_card(int i, char *, int)
{
  static const char *t[5] = { "Что за карта, сколько свободно", "Файлы", "Скорость", "Форматировать", "Проверить новую карту, 13 мин" }; return t[i];
}
static int cardmenu(void)
{
  static int at = 0;
  for (;;) {
    int r = menu("Карта памяти", 5, n_card, &at), e = 0;
    if (r < 0) return r;
    if (r == 0) e = run_test(TJ_CARD);
    if (r == 1) e = files();
    if (r == 2) e = run_test(TJ_SPEED);
    if (r == 4) e = run_test(TJ_NEW);
    if (r == 3) { int a = 0; e = menu("Стереть всю карту?", 2, n_fmt, &a); if (e == 1) e = run_test(TJ_FORMAT); else if (e != -2) e = 0; }
    if (e == -2) return e;
  }
}
/* ---------- меню «Прошивки» ---------- */
/* дождаться конца работы прошивальщика. Пока он держит провода, экран DSO стоит, это нормально */
static int job_screen(const char *title, int j)
{
  if (T.run || !start(j)) return say_screen("Занято", "ESP сейчас занята, подожди и повтори", CL_YELLOW);
  bool all = true; char was[120] = ""; int p = -1;
  while (busy) {
    if (all) { u_clear(title, "Не выключай питание"); all = false; was[0] = 0; p = -1; }
    if (strcmp(was, step_)) { char t[120]; memcpy(t, step_, sizeof t); t[119] = 0; memcpy(was, t, sizeof was); u_fill(0, 60, 320, 60, 0); u_wrap(60, t, CL_WHITE); }
    if (p != pct) { p = pct; u_bar(p); }
    int k = u_key(150);
    if (k == K_REDRAW) all = true;
    if (k == K_LOST) delay(50);
  }
  return 0;
}
static int need_net(const char *ti = "Прошивки")                      /* 1 сеть есть, 0 нет, -2 связь с DSO пропала */
{
  uint32_t t0 = millis(); bool all = true;
  if (nnet == 0) return say_screen(ti, "Домашняя сеть Wi-Fi не записана. Один раз добавь её на странице ESP: сеть DSO-ESP, пароль 88888888, адрес 192.168.4.1, вкладка «Связь»", CL_YELLOW);
  wifiWant = true;
  while (WiFi.status() != WL_CONNECTED) {
    if (all) { u_clear(ti, "SEL назад"); u_text(8, 60, "Подключаюсь к домашнему Wi-Fi", CL_WHITE, 0, 0, 38); all = false; }
    u_bar((millis() - t0) / 450);
    int k = u_key(200);
    if (k == K_LOST) return -2; if (k == K_REDRAW) all = true;
    if (ISK(k, KEY_SEL)) return 0;
    if (millis() - t0 > 45000) return say_screen(ti, "Домашний Wi-Fi не отвечает. Проверь, что роутер включён", CL_RED);
  }
  if (millis() - t0 > 100) for (int i = 0; i < 15; i++) if (u_key(100) == K_LOST) return -2;   /* только вошли в сеть: дать ей опомниться */
  return 1;
}
static const char *n_fw(int i, char *b, int n)
{
  if (!i) { snprintf(b, n, "ESP: %s", strcmp(ghEsp.md5, myMd5) ? "есть новая, поставить" : "стоит последняя"); return b; }
  gh_t *g = &fw[i - 1]; snprintf(b, n, "DSO: %s  %s", g->ver, g->about); return b;
}
static int fwmenu_(void)
{
  int at = 0, r = need_net();
  if (r <= 0) return r;
  if ((r = job_screen("Прошивки", J_CHECK))) return r;
  if (result == 2) return say_screen("Прошивки", msg_, CL_RED);
  for (;;) {
    r = menu("Прошивки", nfw + 1, n_fw, &at);
    if (r < 0) return r;
    if (!r) {
      if (!strcmp(ghEsp.md5, myMd5)) continue;
      rep("Обновляю ESP"); r = job_screen("Обновляю ESP", J_OTA);
    } else {
      snprintf(pickMd5, sizeof pickMd5, "%s", fw[r - 1].md5);
      r = job_screen("Прошиваю DSO", J_DSO);
      if (result == 1) {                       /* в DSO теперь другая прошивка. Если в ней есть мост, показать итог */
        if (r || u_key(2500) == K_LOST) return -2;
        say_screen("Прошивка DSO", msg_, CL_GREEN); return -2;
      }
    }
    if (r) return r;
    if (result == 2 && (r = say_screen("Не получилось", msg_, CL_RED))) return r;
  }
}
/* Wi-Fi нужен только здесь: включается при входе, при выходе возвращается как было */
static int fwmenu(void)
{
  bool was = wifiWant;
  int r = fwmenu_();
  wifiWant = was;
  return r;
}
/* ---------- Wi-Fi ---------- */
static const char *n_wifi(int i, char *b, int n)
{
  bool on = WiFi.status() == WL_CONNECTED;
  switch (i) {
    case 0: return wifiWant ? "Выключить Wi-Fi и страницу" : "Включить Wi-Fi и страницу";
    case 1: if (wifiOn) snprintf(b, n, "Сеть " AP_NAME ", пароль " AP_PASS); else snprintf(b, n, "Сейчас всё выключено"); return b;
    case 2: if (wifiOn) return "Страница 192.168.4.1"; return "";
    case 3: if (!wifiOn) return ""; if (on) snprintf(b, n, "Дом: %s", WiFi.SSID().c_str()); else snprintf(b, n, nnet ? "Дом: подключаюсь" : "Дом: сеть не записана"); return b;
    case 4: if (on) snprintf(b, n, "Страница %s", WiFi.localIP().toString().c_str()); return b;
    default: snprintf(b, n, "Память %u, кусок %u, буфер %u+%u", UU(ram_free()), UU(ram_big()), UU(cD * CH / 1024), UU((cN - cD) * CH / 1024)); return b;
  }
}
static int wifimenu(void)
{
  int at = 0;
  for (;;) {
    int r = menu("Wi-Fi", 6, n_wifi, &at);
    if (r < 0) return r;
    if (r) continue;
    wifiWant = !wifiWant;
    uint32_t t = millis(); while (wifiOn != wifiWant && millis() - t < 4000) if (u_key(50) == K_LOST) return -2;
  }
}
/* ---------- отчёт на экране: + - листать ---------- */
static int report(void)
{
  int e = 0;
  if (!rpn) { e = run_test(TJ_CARD, true); if (e == -2) return e; }
  if (!rpn) return say_screen("Отчёты", "Отчётов пока нет. Запусти любой тест", CL_WHITE);
  int n = 0, o = 0, l = 0; static uint16_t at[400];
  const char *s = rp;                          /* разбить на экранные строки по 38 знаков */
  while (*s && n < 400) {                      /* перенос по словам */
    at[n++] = s - rp; int c = 0; const char *sp = NULL;
    if (n == 400) { memmove(at, at + 100, 300 * sizeof at[0]); n = 300; }
    while (*s && *s != '\n' && !((*s & 0xC0) != 0x80 && c++ == 38)) { if (*s == ' ') sp = s; s++; }
    if (*s && *s != '\n' && *s != ' ' && sp) s = sp;
    if (*s) s++;
  }
  o = n > 10 ? n - 10 : 0; bool all = true;
  /* открыть на начале последнего отчёта */
  for (int i = n - 1; i >= 0; i--) if (!strncmp(rp + at[i], "===", 3)) { if (i < o) o = i; break; }
  for (;;) {
    if (all) { u_clear("Отчёты", "+ - листать   SEL назад"); all = false; l = -1; }
    if (l != o) { l = o; for (int i = 0; i < 10; i++) { char t[160] = ""; if (o + i < n) { const char *q = rp + at[o + i]; int k = 0, z = (o + i + 1 < n ? at[o + i + 1] : rpn) - at[o + i]; while (k < z && k < 158 && q[k] != '\n') k++; memcpy(t, q, k); t[k] = 0; } u_text(8, 28 + i * 18, t, !strncmp(t, "===", 3) ? CL_YELLOW : !strncmp(t, "Итог: хорошо", 21) ? CL_GREEN : !strncmp(t, "Итог", 8) ? CL_RED : CL_WHITE, 0, 38, 38); } }
    int k = u_key(200);
    if (k == K_LOST) return -2; if (k == K_REDRAW) { all = true; continue; }
    if (ISR_(k, KEY_INC)) o = o > 5 ? o - 5 : 0;
    if (ISR_(k, KEY_DEC) && o + 10 < n) o = o + 15 < n ? o + 5 : n - 10;
    if (ISK(k, KEY_SEL) || ISK(k, KEY_OK)) return 0;
  }
}
static const char *n_main(int i, char *, int)
{
  static const char *t[6] = { "Тесты", "Карта памяти", "Прошивки", "Wi-Fi", "Отчёты", "Выход в осциллограф" }; return t[i];
}
static int main_menu(bool v2)                  /* до потери связи или выхода; v2: это «Сервис» версии 2 */
{
  int at = 0;
  for (;;) {
    bool ram = M.ver >> 8 & 1;                 /* мост запущен поверх осциллографа */
    int r = menu(v2 ? "Сервис" : ram ? "DSO138 и ESP32" : "DSO138 test", ram ? 6 : 5, n_main, &at, v2), e = 0;
    if (r == -1) return 0;
    if (r == 0) e = tests();
    if (r == 1) e = cardmenu();
    if (r == 2) e = fwmenu();
    if (r == 3) e = wifimenu();
    if (r == 4) e = report();
    if (r == 5) { at = 0; dso_reset(); return -2; }
    if (r == -2 || e == -2) return -2;
  }
}
#include "dso2.h"
static void ui_loop(void *)
{
  uint32_t hold = 0, stuck = 0, lastMs = 0;
  for (;;) {
    int r = lk_poll();
    if (r == LK_OK) {
      if (M.ms != lastMs) {                    /* мост живой */
        lastMs = M.ms; stuck = 0;
        uMs = M.ms; uMsAt = millis(); uEpoch = 0; uEv = M.evn; on_ = 0;
        if ((M.ver & 255) > 1) { if (M.ver & MV_SCOPE) scope_wait(); else rec_ui(); hold = 0; continue; }
        if (T.run && test_screen() == -2) continue;
        main_menu(false); hold = 0; delay(30);
        continue;
      }
      if (!stuck) stuck = millis();
      else if (millis() - stuck > 2000) { stuck = 0; if (!busy) dso_reset(); }
    }
    if (r == LK_OTHER && !busy) {              /* в DSO осциллограф: ждём SEL + OK три секунды */
      uint32_t v = 0; bool h = false;
      if (lk_get(0x40010C08, &v)) h = (~v >> 12 & 15) == (KEY_SEL | KEY_OK);
      if (!h) hold = 0; else if (!hold) hold = millis(); else if (millis() - hold > 3000) { hold = 0; most_load(); delay(300); }
    }
    delay(r == LK_NONE ? 300 : 60);
  }
}
