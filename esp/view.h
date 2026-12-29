/* Просмотр записи: масштаб, сдвиг, курсоры, метки. С карты читается только нужное: далеко из таблицы и обзоров,
   близко сами замеры */
#pragma once
#define VX 10
#define VY 22
#define VW 300
#define VH 138
enum { VM_PAN, VM_ZOOM, VM_CUR, VM_MARK, VM_VOLT, VM_FILT, VM_N };
typedef struct { uint32_t id, set; int32_t tb, stb, div, top; int64_t p, sp, cur[2]; uint8_t sv, curs, act, flt, fv, man, rs[2]; } vp_t;   /* где стояли в записи */
#define VPN 8                                  /* помним 8 последних просмотренных записей */
static struct view_t {                         /* память берётся только на время просмотра */
  int64_t N, p, span;                         /* всего байт; левый край и ширина окна */
  int mid;                                    /* середина того, что видно, мВ */
  int tb; uint8_t mode, act; bool curs;       /* tb: номер развёртки, -1 вся запись */
  int64_t cur[2];
  int mk;                                     /* текущая метка, -1 нет */
  uint8_t c[VW * 2];                          /* столбики: минимум, максимум; 255, 0 нет данных */
  uint8_t q[VW * 2];                          /* они же на экране */
  uint8_t flt, fv;                            /* сила фильтра, 0 выключен; что показывать: 0 записано, 1 чистый, 2 оба */
  bool clean;                                 /* сейчас в f лежит чистая линия */
  uint16_t f[VW];                             /* чистая линия, замер x64; 0xFFFF нет данных */
  int div, top;                               /* мВ на деление, мВ верхнего края */
  bool man, hgt;                              /* вольты выбраны вручную; + и - двигают по высоте */
  uint32_t kC, kG; bool bad;                  /* какой кусок в rb, какие пары в rL; карта не читается */
  int fx, fw;                                 /* рамка внизу */
  uint8_t strip[VW * 2];                      /* вся запись внизу */
  bool sv; int stb; int64_t sp;               /* место, куда вернуться с экрана «вся запись» */
  vp_t vp[VPN];
} *pV;
#define V (*pV)
/* ---------- чтение ---------- */
static const uint8_t *v_chunk(uint32_t fc)
{
  if (V.kC != fc) { V.kC = fc; if (!get(R.s0 + fc * SPC, rb, SPC)) { V.kC = 0xFFFFFFFF; V.bad = true; memset(rb, 0, CH); } }
  return rb;
}
static bool v_gap(uint32_t p) { for (uint32_t i = 0; i < R.h.ngap; i++) if (p - R.gp[i] < R.gl[i]) return true; return false; }
static int v_byte(int64_t p) { if (p < 0) p = 0; if (p >= V.N) p = V.N - 1; return v_chunk(fc_data(p / CH))[p % CH]; }
static bool v_none(int c) { return V.c[c * 2] > V.c[c * 2 + 1]; }
static void v_p64(uint32_t i, int *L, int *H)       /* пара по 64 байта */
{
  uint32_t d = i / 128; const uint8_t *o = v_chunk(fc_tail(d / SBD)) + 256 + d % SBD * 256 + i % 128 * 2;
  if (o[0] < *L) *L = o[0]; if (o[1] > *H) *H = o[1];
}
static void v_p4k(uint32_t i, int *L, int *H)       /* пара по 4 КБ; последние куски записи своего обзора не имеют */
{
  uint32_t g = i / (GRD * 2);
  if (g >= R.h.n / GRD) { for (int k = 0; k < 64; k++) v_p64(i * 64 + k, L, H); return; }
  if (V.kG != g) { V.kG = g; if (!get(R.s0 + fc_l2(g) * SPC, rL, 8)) { V.kG = 0xFFFFFFFF; V.bad = true; memset(rL, 0, 4096); } }
  const uint8_t *o = rL + i % (GRD * 2) * 2;
  if (o[0] < *L) *L = o[0]; if (o[1] > *H) *H = o[1];
}
static void v_read(void)
{
  int64_t bpc = V.span / VW, w = (int64_t)R.h.tk * 4096;
  V.bad = false;
  for (int c = 0; c < VW; c++) {
    int64_t a = V.p + V.span * c / VW, b = V.p + V.span * (c + 1) / VW; if (b <= a) b = a + 1;
    int L = 255, H = 0;
    if (b > V.N) b = V.N;
    if (a < V.N) {
      if (bpc >= w) for (int64_t i = a / w; i <= (b - 1) / w && i < R.h.tn; i++) { if (rT[i * 2] < L) L = rT[i * 2]; if (rT[i * 2 + 1] > H) H = rT[i * 2 + 1]; }
      else if (bpc >= 4096) for (int64_t i = a / 4096; i <= (b - 1) / 4096; i++) v_p4k(i, &L, &H);
      else if (bpc >= 64) for (int64_t i = a / 64; i <= (b - 1) / 64; i++) v_p64(i, &L, &H);
      else if (R.h.ngap && v_gap(a)) ;
      else if (R.h.mode < 2 && V.span < VW * 2) {              /* между замерами проводим линию */
        int64_t f = V.span * 256 * c / VW, g = V.span * 256 * (c + 1) / VW; int v[2]; int64_t q[2] = { f, g };
        for (int k = 0; k < 2; k++) { int64_t i = V.p + (q[k] >> 8); int r = q[k] & 255; v[k] = (v_byte(i) * (256 - r) + v_byte(i + 1) * r + 128) >> 8; }
        L = v[0] < v[1] ? v[0] : v[1]; H = v[0] < v[1] ? v[1] : v[0];
      } else {
        if (R.h.mode == 2) { a &= ~1; b = (b + 1) & ~1; }
        for (int64_t i = a; i < b; i++) { int v = v_byte(i); if (v < L) L = v; if (v > H) H = v; }
      }
    }
    V.c[c * 2] = L; V.c[c * 2 + 1] = H;
  }
}
/* ---------- вольты и время ---------- */
static uint32_t v_info(int64_t p) { uint32_t r = R.h.info; for (uint32_t i = 0; i < R.h.nch && R.chp[i] <= p; i++) r = R.chi[i]; return r; }
static int v_mv(int raw, uint32_t info) { return pt_mv(raw * 4 + 2 - 512 - R.h.ofs, info); }     /* + 2: середина ступеньки */
static int64_t v_pos(int c) { return V.p + V.span * c / VW; }
static double v_us(int64_t bytes) { return (double)bytes * 7 * R.h.div2 / 12; }
static double tb_us(int i) { static const uint8_t m[3] = { 1, 2, 5 }; double u = m[i % 3]; for (int k = i / 3; k; k--) u *= 10; return u; }
static int tb_min(void) { return R.h.mode == 0 ? 3 : R.h.mode == 1 ? 6 : 12; }       /* 10 мкс, 100 мкс, 10 мс на деление */
static int64_t tb_span(int i) { return (int64_t)(tb_us(i) * 10 * 12 / (7 * R.h.div2)); }
static const char *us_s(double u, char *b, int n)
{
  const char *e = " мкс"; double a = fabs(u);
  if (a >= 1e6) { u /= 1e6; e = " с"; } else if (a >= 1e3) { u /= 1e3; e = " мс"; }
  a = fabs(u); snprintf(b, n, a >= 100 ? "%.0f%s" : a >= 10 ? "%.1f%s" : "%.2f%s", u, e); return b;
}
static const char *tdiv_s(char *b, int n)
{
  double u = v_us(V.span) / 10;
  if (V.tb >= 0) { u = tb_us(V.tb); if (u >= 1e6) snprintf(b, n, "%.0f с", u / 1e6); else if (u >= 1e3) snprintf(b, n, "%.0f мс", u / 1e3); else snprintf(b, n, "%.0f мкс", u); return b; }
  if (u >= 60e6) snprintf(b, n, "%.1f мин", u / 60e6); else us_s(u, b, n);
  return b;
}
static const char *pos_s(int64_t p, bool fine, char *b, int n)
{
  uint64_t u = v_us(p); uint32_t s = u / 1000000, f = u % 1000000; char t[20];
  if (s >= 3600) snprintf(t, sizeof t, "%u:%02u:%02u", UU(s / 3600), UU(s / 60 % 60), UU(s % 60)); else snprintf(t, sizeof t, "%u:%02u", UU(s / 60), UU(s % 60));
  if (fine) snprintf(b, n, "%s.%03u %03u", t, UU(f / 1000), UU(f % 1000)); else snprintf(b, n, "%s.%03u", t, UU(f / 1000));
  return b;
}
/* ---------- фильтр: среднее за выбранное время вокруг каждой точки ----------
   Читаются все замеры окна, поэтому он есть только там, где это мгновенно */
static const uint16_t fltUs[7] = { 0, 10, 50, 200, 500, 1000, 5000 };
static const uint32_t fltMax[3] = { 20, 100, 1000 };                   /* до скольких мс на клетку, по режимам записи */
static bool f_can(void) { return v_us(V.span) <= fltMax[R.h.mode] * 10050.0; }
static bool f_on(void) { return V.flt && V.fv && f_can(); }
static void v_filter(void)
{
  V.clean = false; if (!f_on()) return;
  int64_t w = (int64_t)(fltUs[V.flt] * 12.0 / (7 * R.h.div2)), bpc = V.span / VW; if (w < bpc) w = bpc; if (w < 1) w = 1; if (R.h.mode == 2 && w < 2) w = 2;
  uint32_t *s0 = (uint32_t *)rL, *n0 = s0 + VW, S = 0, C_ = 0; V.kG = 0xFFFFFFFF;          /* суммы на левых краях окон */
  auto lft = [&](int c) { int64_t a = V.p + (V.span * (2 * c + 1) / VW - w) / 2; if (R.h.mode == 2) a &= ~(int64_t)1; return a; };
  auto rgt = [&](int c) { return lft(c) + w; };
  int a = 0, b = 0; int64_t x = lft(0); if (x < 0) x = 0;
  while (b < VW) {
    while (a < VW && lft(a) <= x) { s0[a] = S; n0[a] = C_; a++; }
    while (b < a && (rgt(b) <= x || x >= V.N)) { uint32_t n = C_ - n0[b]; V.f[b] = n && !v_none(b) ? (uint32_t)(((uint64_t)(S - s0[b]) * 64 + n / 2) / n) : 0xFFFF; b++; }
    if (x >= V.N) { while (a < VW) { s0[a] = S; n0[a] = C_; a++; } if (b >= a) break; continue; }
    if (b >= VW) break;
    int64_t e = (x / FR_DATA + 1) * FR_DATA; if (a < VW && lft(a) < e) e = lft(a); if (b < a && rgt(b) < e) e = rgt(b); if (e > V.N) e = V.N; if (e <= x) e = x + 1;
    if (!R.h.ngap || !v_gap(x)) { const uint8_t *q = v_chunk(fc_data(x / CH)) + x % CH; uint32_t t = 0; int n = e - x; for (int i = 0; i < n; i++) t += q[i]; S += t; C_ += n; }
    x = e;
  }
  V.clean = true;
}
static int v_fmv(int c) { return pt16_mv(V.f[c] + 32 - (512 + R.h.ofs) * 16, v_info(v_pos(c))); }
/* ---------- рисование ---------- */
static int v_y(int mv) { int64_t y = (int64_t)(V.top - mv) * 23 / V.div; return y < 0 ? 0 : y > VH - 1 ? VH - 1 : (int)y; }
static void v_scale(void)                      /* вольты на деление по тому, что видно: ряд 1, 2, 5 */
{
  int lo = 1 << 30, hi = -(1 << 30);
  bool cl = V.clean && V.fv == 1;
  for (int c = 0; c < VW; c++) if (!v_none(c)) {
    uint32_t f = v_info(v_pos(c)); int a, b; if (cl && V.f[c] != 0xFFFF) a = b = v_fmv(c); else { a = v_mv(V.c[c * 2], f); b = v_mv(V.c[c * 2 + 1], f); }
    if (a < lo) lo = a; if (b > hi) hi = b;
  }
  if (lo > hi) { lo = -1000; hi = 1000; }
  V.mid = (lo + hi) / 2;
  if (V.man) return;
  static const uint8_t m[3] = { 1, 2, 5 }; int d = 10;
  int mn = pt_mv(16, R.h.info) / 3; if (cl) mn /= 5; if (mn < 1) mn = 1;     /* мельче шума не растягивать */
  for (int i = 0; i < 15; i++) {
    d = m[i % 3]; for (int k = i / 3; k; k--) d *= 10;
    int top = (hi >= 0 ? (hi + d - 1) / d : -(-hi / d)) * d; if (top - hi < d / 8) top += d / 2 * 2 == d ? d : d;
    if (d >= mn && top - 6 * d <= lo - d / 8) { int spare = (lo - (top - 6 * d)) / d; V.top = top + spare / 2 * d; V.div = d; return; }
  }
  V.div = d; V.top = 3 * d;
}
static void v_send(int x, int n, int y, int h, int col, int bg, bool grid, const uint8_t *o)
{
  uint32_t *p = u_get(4 + (n * 2 + 3) / 4); p[4 + (n * 2 + 3) / 4 - 1] = 0;
  p[0] = OP_COLS | (uint32_t)(4 + (n * 2 + 3) / 4) << 8 | (uint32_t)n << 16; p[1] = x | y << 16; p[2] = h | (grid && feat ? 30 << 8 | 23 << 16 : 0); p[3] = col | (uint32_t)bg << 16;
  memcpy(p + 4, o, n * 2);
}
/* где сигнал ушёл за край экрана: красная черта */
static int v_out(int c)
{
  if (v_none(c)) return 0;
  int a, b; if (V.clean && V.fv == 1 && V.f[c] != 0xFFFF) a = b = v_fmv(c); else { uint32_t f = v_info(v_pos(c)); a = v_mv(V.c[c * 2], f); b = v_mv(V.c[c * 2 + 1], f); }
  return (b > V.top) | (a < V.top - 6 * V.div) << 1;
}
static void v_edge(int c, int n)
{
  for (int k = 0; k < 2; k++) for (int i = c, e; i < c + n; i = e) {
    bool o = v_out(i) >> k & 1; for (e = i + 1; e < c + n && (v_out(e) >> k & 1) == o; e++) ;
    if (o) u_fill(VX + i, k ? VY + VH - 2 : VY, e - i, 2, CL_RED);
  }
}
/* чистая линия поверх записанного */
static void v_over(int c, int n)
{
  if (!V.clean || V.fv != 2) return;
  int py = c && V.f[c - 1] != 0xFFFF ? v_y(v_fmv(c - 1)) : -1, x0 = 0, y0 = 0, h0 = 0, w0 = 0;
  for (int i = c; i <= c + n; i++) {
    int y = 0, h = 0;
    if (i < c + n && V.f[i] != 0xFFFF) { int v = v_y(v_fmv(i)), q = py < 0 ? v : py; y = v < q ? v : q; h = abs(v - q) + 1; py = v; } else py = -1;
    if (w0 && h == h0 && y == y0) { w0++; continue; }
    if (w0 && h0) u_fill(VX + x0, VY + y0, w0, h0, CL_YELLOW);
    x0 = i; y0 = y; h0 = h; w0 = 1;
  }
}
static void v_col(int c, int n)                /* столбики сигнала; там, где данных нет, пусто */
{
  int c0 = c, n0 = n;
  while (n > 0) {
    int k = 1; bool e = v_none(c); while (k < n && k < 100 && v_none(c + k) == e) k++;
    if (e) u_fill(VX + c, VY, k, VH, R.h.ngap && v_pos(c) < V.N ? CL_RED : 0);
    else v_send(VX + c, k, VY, VH, V.clean && V.fv == 2 ? CL_DGREEN : CL_GREEN, 0, true, V.q + c * 2);
    c += k; n -= k;
  }
  v_over(c0, n0); v_edge(c0, n0);
}
static void v_wave(void)
{
  v_read(); v_filter(); v_scale();
  int pa = -1, pb = -1;
  for (int c = 0; c < VW; c++) {
    if (v_none(c)) { pa = -1; continue; }
    uint32_t f = v_info(v_pos(c)); int a, b, h, g;
    if (V.clean && V.fv == 1 && V.f[c] != 0xFFFF) a = b = v_y(v_fmv(c)); else { a = v_y(v_mv(V.c[c * 2 + 1], f)); b = v_y(v_mv(V.c[c * 2], f)); }
    h = a; g = b;
    if (pa >= 0) { if (h > pb) h = pb; if (g < pa) g = pa; }       /* соединить с соседним */
    pa = a; pb = b; V.q[c * 2] = h; V.q[c * 2 + 1] = g;
  }
  v_col(0, VW);
  for (uint32_t i = 0; i < R.h.ngap; i++) {    /* пропавшие данные видно и издалека */
    int64_t a = R.gp[i], b = a + R.gl[i]; if (b <= V.p || a >= V.p + V.span) continue;
    int x = (a - V.p) * VW / V.span, y = (b - V.p) * VW / V.span; if (a < V.p) x = 0; if (y > VW) y = VW; if (y <= x) y = x + 1; if (y > VW) continue;
    u_fill(VX + x, VY, y - x, VH, CL_RED);
  }
  int z = v_y(0); bool vis = V.top >= 0 && V.top - 6 * V.div <= 0;
  u_fill(2, VY, 7, VH, 0); if (vis) { u_fill(2, VY + z, 7, 1, CL_YELLOW); u_fill(6, VY + z - (z > 0), 2, z > 0 && z < VH - 1 ? 3 : 2, CL_YELLOW); }   /* где ноль */
  int last = -9;
  for (uint32_t i = 0; i < R.h.nm; i++) {      /* метки сверху графика */
    int64_t m = R.m[i] & ~1u; if (m < V.p || m >= V.p + V.span) continue;
    int x = (m - V.p) * VW / V.span; if (x == last) continue; last = x;
    u_fill(VX + x, VY, 1, 12, R.m[i] & 1 ? CL_CYAN : CL_ORANGE);
  }
}
static int c_x(int k) { int64_t d = V.cur[k] - V.p; if (d < 0 || d >= V.span) return -1; return d * VW / V.span; }
/* курсор, который двигаешь: сплошной, буква на цветном фоне. Второй пунктиром, буква цветная на чёрном */
static int c_lx(int x) { return x > VW - 10 ? x - 9 : x + 2; }             /* где стоит буква */
static void v_curs(void)
{
  for (int i = 0; i < 2; i++) {
    int k = i ? V.act : !V.act, x = c_x(k), col = k ? CL_ORANGE : CL_CYAN; if (x < 0) continue;
    bool on = k == V.act && V.mode == VM_CUR;
    if (on) u_fill(VX + x, VY, 1, VH, col); else for (int y = 0; y < VH; y += 10) u_fill(VX + x, VY + y, 1, 5, col);
    u_text(VX + c_lx(x), VY + VH - 17, k ? "B" : "A", on ? CL_BLACK : col, on ? col : CL_BLACK, 0, 1);
  }
}
static void v_curs_off(void) { for (int k = 0; k < 2; k++) { int x = c_x(k); if (x < 0) continue; int a = c_lx(x) < x ? c_lx(x) : x, n = 11; if (a < 0) a = 0; if (a + n > VW) n = VW - a; v_col(a, n); } }
#define SY 167                                 /* полоска всей записи */
#define SH 24
#define vs_ V.strip
static void v_strip_col(int x, int n) { if (x < 0) { n += x; x = 0; } if (x + n > VW) n = VW - x; if (n > 0) v_send(VX + x, n, SY, SH, CL_TEAL, CL_BLACK, false, vs_ + x * 2); }
static void v_frame(bool draw)
{
  if (V.fw) { u_fill(VX - 1, SY - 2, VW + 2, 2, 0); u_fill(VX - 1, SY + SH, VW + 2, 2, 0); u_fill(VX - 1, SY - 1, 1, SH + 2, 0); u_fill(VX + VW, SY - 1, 1, SH + 2, 0); v_strip_col(V.fx - 1, 1); v_strip_col(V.fx + V.fw, 1); }
  V.fw = 0; if (!draw) return;
  V.fx = V.p * VW / V.N; V.fw = V.span * VW / V.N; if (V.fw < 1) V.fw = 1; if (V.fx + V.fw > VW) V.fw = VW - V.fx; if (V.fw < 1) { V.fx = VW - 1; V.fw = 1; }
  int a = VX + V.fx - 1; u_fill(a, SY - 2, V.fw + 2, 1, CL_YELLOW); u_fill(a, SY + SH + 1, V.fw + 2, 1, CL_YELLOW); u_fill(a, SY - 1, 1, SH + 2, CL_YELLOW); u_fill(a + V.fw + 1, SY - 1, 1, SH + 2, CL_YELLOW);
}
static void v_strip(void)
{
  int lo = R.h.lo, hi = R.h.hi, sp = hi - lo; if (sp < 4) sp = 4;
  for (int c = 0; c < VW; c++) { int L = R.col[c * 2], H = R.col[c * 2 + 1]; if (L > H) { vs_[c * 2] = vs_[c * 2 + 1] = SH - 1; continue; } vs_[c * 2] = (hi - H) * (SH - 1) / sp; vs_[c * 2 + 1] = (hi - L) * (SH - 1) / sp; }
  u_fill(0, SY - 6, 320, SH + 13, 0);
  for (int c = 0; c < VW; c += 100) v_strip_col(c, 100);
  int last = -9;
  for (uint32_t i = 0; i < R.h.nm; i++) { int x = (int64_t)(R.m[i] & ~1u) * VW / V.N; if (x > VW - 1) x = VW - 1; if (x == last) continue; last = x; u_fill(VX + x, SY - 6, 1, 4, R.m[i] & 1 ? CL_CYAN : CL_ORANGE); }
  for (uint32_t i = 0; i < R.h.ngap; i++) { int x = (int64_t)R.gp[i] * VW / V.N; u_fill(VX + (x > VW - 1 ? VW - 1 : x), SY, 1, SH, CL_RED); }
  V.fw = 0; v_frame(true);
}
static void v_readout(void)                    /* две строки под графиком вместо полоски */
{
  char a[40], b[120], c[40], d[40]; int mv[2]; bool ap[2], ok[2];
  for (int k = 0; k < 2; k++) {
    int x = c_x(k); ok[k] = x >= 0 && !v_none(x); if (!ok[k]) continue;
    int L = V.c[x * 2], H = V.c[x * 2 + 1]; uint32_t f = v_info(V.cur[k]); ap[k] = H - L > 3; mv[k] = (v_mv(L, f) + v_mv(H, f)) / 2;
    if (V.clean && V.f[x] != 0xFFFF) { ap[k] = false; mv[k] = v_fmv(x); }        /* фильтр включён: меряем чистую линию */
  }
  double dt = v_us(V.cur[1] - V.cur[0]), hz = dt ? 1e6 / fabs(dt) : 0;
  if (!dt) snprintf(d, sizeof d, "--"); else if (hz >= 1e3) snprintf(d, sizeof d, "%.2f кГц", hz / 1e3); else snprintf(d, sizeof d, hz >= 1 ? "%.2f Гц" : "%.4f Гц", hz);
  snprintf(b, sizeof b, "dt %s   1/dt %s", us_s(fabs(dt), a, sizeof a), d); u_text(8, 163, b, CL_WHITE, 0, 38, 38);
  if (ok[0]) snprintf(a, sizeof a, "%s", vstr(mv[0], c, sizeof c)); else strcpy(a, "--");
  if (ok[1]) snprintf(d, sizeof d, "%s", vstr(mv[1], c, sizeof c)); else strcpy(d, "--");
  for (int k = 0; k < 2; k++) {                /* активный: на цветном фоне */
    int col = k ? CL_ORANGE : CL_CYAN; bool on = k == V.act;
    snprintf(b, sizeof b, "%s%s%s", k ? "B" : "A", ok[k] && ap[k] ? "~" : " ", k ? d : a); u_text(8 + k * 88, 180, b, on ? CL_BLACK : col, on ? col : CL_BLACK, 10, 10);
  }
  if (ok[0] && ok[1]) snprintf(b, sizeof b, "dU%s%s", ap[0] || ap[1] ? "~" : " ", vstr(mv[1] - mv[0], c, sizeof c)); else strcpy(b, "dU --");
  u_text(184, 180, b, CL_WHITE, 0, 16, 16);
}
static void v_top(void)
{
  char a[40], b[60], c[30];
  double u = v_us(V.span) / 10;
  if (V.mode == VM_MARK && V.mk >= 0) snprintf(b, sizeof b, "%s %u/%u %s", R.m[V.mk] & 1 ? "Сама" : "Метка", UU(V.mk + 1), UU(R.h.nm), pos_s(R.m[V.mk] & ~1u, false, a, sizeof a));
  else if (V.mode == VM_MARK && !R.h.nm) snprintf(b, sizeof b, "Меток нет");
  else snprintf(b, sizeof b, "%s", pos_s(V.mode == VM_CUR ? V.cur[V.act] : V.p, u < 1000, a, sizeof a));
  u_text(8, 3, b, V.mode == VM_MARK && V.mk >= 0 && R.m[V.mk] & 1 ? CL_CYAN : CL_YELLOW, 0, 22, 22);
  if (V.div >= 1000) snprintf(c, sizeof c, "%d В", V.div / 1000); else snprintf(c, sizeof c, "%d мВ", V.div);
  if (V.div >= 1000 || V.div < 100) ; else snprintf(c, sizeof c, "0.%d В", V.div / 100);
  int n = u8len(c); u_text(184, 3, "", CL_CYAN, 0, 7, 7); u_text(184 + (7 - n) * 8, 3, c, V.man ? CL_YELLOW : CL_CYAN, 0, 0, 7);    /* вольты: жёлтые, если выбраны вручную */
  tdiv_s(a, sizeof a); n = u8len(a); u_text(240, 3, "", CL_CYAN, 0, 9, 9); u_text(240 + (9 - n) * 8, 3, a, CL_CYAN, 0, 0, 9);
}
static void v_tabs(void)
{
  static const char *const t[VM_N] = { "Сдвиг", "Масшт", "Курсор", "Метки", "Вольты", "Фильтр" }; static const int16_t x[VM_N] = { 4, 52, 100, 156, 204, 260 };
  static const char *const f[VM_N] = { "+ - листать  SEL режим  OK меню", "", "", "+ вперёд  - назад  OK меню", "", "" };
  char b[100], a[20];
  for (int i = 0; i < VM_N; i++) {
    bool on = i == V.mode, no = i == VM_FILT && !f_can(); int w = u8len(t[i]) * 8 + 4, fg = no ? CL_GRAY : on ? CL_BLACK : i == VM_FILT && f_on() ? CL_YELLOW : CL_WHITE, bg = on && !no ? CL_YELLOW : CL_DARK;
    u_fill(x[i], 198, w, 18, bg); u_text(x[i] + 2, 199, t[i], fg, bg, 0, 8); if (on && no) u_fill(x[i], 214, w, 2, CL_YELLOW);
  }
  if (V.mode == VM_FILT) {
    if (!f_can()) { if (fltMax[R.h.mode] >= 1000) snprintf(b, sizeof b, "Фильтр: до %u с на клетку", UU(fltMax[R.h.mode] / 1000)); else snprintf(b, sizeof b, "Фильтр: до %u мс на клетку", UU(fltMax[R.h.mode])); }
    else {
      static const char *const n[3] = { "записано", "чистый", "оба" }; uint32_t u = fltUs[V.flt];
      if (!u) snprintf(a, sizeof a, "выкл"); else if (u < 100) snprintf(a, sizeof a, "%u мкс", UU(u)); else if (u < 1000) snprintf(a, sizeof a, "0.%u мс", UU(u / 100)); else snprintf(a, sizeof a, "%u мс", UU(u / 1000));
      snprintf(b, sizeof b, "+ - сила: %s   OK вид: %s", a, V.flt ? n[V.fv] : n[0]);
    }
    u_foot(b); return;
  }
  if (V.mode == VM_ZOOM) { u_foot(V.tb >= 0 ? "+ ближе  - дальше  OK вся запись" : V.sv ? "OK назад на место  держать: забыть" : "+ ближе"); return; }
  u_foot(V.mode == VM_CUR ? (V.act ? "+ - двигать B   OK взять A" : "+ - двигать A   OK взять B")
       : V.mode == VM_VOLT ? (V.hgt ? "+ выше  - ниже   OK вольты" : V.man ? "+ - вольты  OK высота, держать: авто" : "Сейчас авто.  + - выбрать вольты") : f[V.mode]);
}
/* вольты на клетку вручную: масштаб больше не меняется сам */
static const uint16_t vdiv[11] = { 10, 20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000 };
static bool v_volt(int d)                      /* d: 1 крупнее, -1 мельче */
{
  int i = 0; while (i < 10 && vdiv[i] < V.div) i++;
  int o = i; i -= d; if (i < 0) i = 0; if (i > 10) i = 10;
  if (i == o && V.man) return false;
  int c = V.man && abs(V.mid - (V.top - 3 * V.div)) > 3 * V.div ? V.top - 3 * V.div : V.mid;     /* середина сигнала остаётся посередине */
  V.div = vdiv[i]; V.man = true; V.hgt = false;
  int q = c / V.div; if (c % V.div * 2 > V.div) q++; if (c % V.div * 2 < -V.div) q--;
  V.top = (q + 3) * V.div; return true;
}
/* ---------- положение ---------- */
static void v_set(int64_t p) { if (p > V.N - V.span) p = V.N - V.span; if (p < 0) p = 0; V.p = p; }
static int tb_all(void) { int i = tb_min(); while (tb_span(i) < V.N && i < 40) i++; return i; }   /* с этой развёртки видна вся запись */
static void v_tb(int i, int64_t mid, int part) /* mid остаётся на месте part из 300 */
{
  int mx = tb_all(); if (i < tb_min()) i = tb_min();
  if (i >= mx) { V.tb = -1; V.span = V.N; V.p = 0; return; }
  V.tb = i; V.span = tb_span(i); v_set(mid - V.span * part / VW);
}
static void v_whole(void) { V.tb = -1; V.span = V.N; V.p = 0; }
static void v_all(void) { if (V.tb >= 0) { V.sv = true; V.stb = V.tb; V.sp = V.p; } v_whole(); }      /* вся запись, место запомнить */
static void v_at(int tb, int64_t p) { if (tb < tb_min() || tb >= tb_all()) { v_whole(); return; } V.tb = tb; V.span = tb_span(tb); v_set(p); }
/* место в записи остаётся и после выхода, и после выключения */
static bool vp_our(const vp_t *a) { return a->set && a->id == R.h.id; }
static void vp_load(void)
{
  if (prefs.getBytes("vp", V.vp, sizeof V.vp) != sizeof V.vp) memset(V.vp, 0, sizeof V.vp);
  for (int i = 0; i < VPN; i++) if (vp_our(&V.vp[i])) {
    const vp_t *a = &V.vp[i]; v_at(a->tb, a->p); V.sv = a->sv; V.stb = a->stb; V.sp = a->sp;
    V.curs = a->curs; V.act = a->act & 1; V.cur[0] = a->cur[0]; V.cur[1] = a->cur[1]; V.flt = a->flt > 6 ? 0 : a->flt; V.fv = a->fv > 2 ? 2 : a->fv;
    if (a->div >= 10) { V.man = a->man; V.div = a->div; V.top = a->top; }
    return;
  }
}
static void vp_save(bool curs)       /* наша запись всегда первая, самая старая уходит */
{
  int i = 0; while (i < VPN - 1 && !vp_our(&V.vp[i])) i++;
  memmove(V.vp + 1, V.vp, i * sizeof(vp_t)); vp_t *a = V.vp; memset(a, 0, sizeof *a);
  a->id = R.h.id; a->set = 1; a->tb = V.tb; a->p = V.p; a->sv = V.sv; a->stb = V.stb; a->sp = V.sp;
  a->curs = curs; a->act = V.act; a->cur[0] = V.cur[0]; a->cur[1] = V.cur[1]; a->flt = V.flt; a->fv = V.fv; a->man = V.man; a->div = V.div; a->top = V.top;
  prefs.putBytes("vp", V.vp, sizeof V.vp);
}
static void v_mark(int i)                      /* метка на 2/5 экрана: видно, что было до неё */
{
  V.mk = i; int64_t m = R.m[i] & ~1u; int t = 17;                       /* 0.5 с на деление */
  if (V.tb < 0 || V.tb > t) V.tb = t;
  v_tb(V.tb, m, VW * 2 / 5);
}
static void v_info_scr(char *b, int n)
{
  const head_t *h = &R.h; char a[40], c[40], t[60] = "", z[20]; int lo = 1 << 30, hi = -(1 << 30);
  for (int i = 0; i < VW; i++) if (R.col[i * 2] <= R.col[i * 2 + 1]) { uint32_t f = v_info(V.N * i / VW); int x = v_mv(R.col[i * 2], f), y = v_mv(R.col[i * 2 + 1], f); if (x < lo) lo = x; if (y > hi) hi = y; }
  if (h->t0) { time_t q = h->t0; struct tm k; localtime_r(&q, &k); strftime(t, sizeof t, "Начата %d.%m.%Y %H:%M:%S\n", &k); }
  uint32_t self = 0; for (uint32_t i = 0; i < h->nm; i++) self += R.m[i] & 1;
  static const char *const cp[3] = { "DC", "AC", "GND" };
  int k = snprintf(b, n, "%sДлина %s, %s\n", t, dur_s(rec_ms((uint64_t)h->n * CH, h->div2), a, sizeof a), size_s(h->n, z, sizeof z));
  k += snprintf(b + k, n - k, "Режим %s\n", mdName[h->mode]);
  k += snprintf(b + k, n - k, "Мин %s, макс %s\n", vstr(lo, a, sizeof a), vstr(hi, c, sizeof c));
  k += snprintf(b + k, n - k, "Вход %s, делитель %s на клетку\n", cp[(h->info >> 8) % 3], vstr(vs2[k_vs(h->info)] * 10, a, sizeof a));
  k += snprintf(b + k, n - k, "Меток %u, из них сами %u\n", UU(h->nm), UU(self));
  k += snprintf(b + k, n - k, "Потеряно %u мс, мест %u\n", UU(rec_ms((uint64_t)h->lost * FR_DATA, h->div2)), UU(h->ngap));
  if (h->nch) k += snprintf(b + k, n - k, "Вольты или вход переключали: %u раз\n", UU(h->nch));
  if (h->state == 3) snprintf(b + k, n - k, "Питание пропадало, запись восстановлена");
}
static const char *n_vmenu(int i, char *, int) { static const char *t[4] = { "Назад к графику", "Показать всю запись", "Сведения о записи", "Удалить запись" }; return t[i]; }
static int viewer_(void)                       /* 0 выход, 1 удалить, -2 связь пропала */
{
  enum { ALL = 1, WAVE = 2, TOP = 4, CUR = 8, TABS = 16 }; int w = ALL, rp_ = 0; char t[60];
  memset(&V, 0, sizeof V); V.N = (int64_t)R.h.n * CH; V.kC = V.kG = 0xFFFFFFFF; V.mk = -1; V.mode = VM_ZOOM; V.fv = 2; v_whole(); vp_load();
  bool wc = V.curs; int zf = -1;
  bool can = f_can();
  for (;;) {
    int z = V.tb < 0 ? V.sv ? 2 : 1 : 0; if (z != zf) { zf = z; if (V.mode == VM_ZOOM) w |= TABS; }
    if (w & WAVE && can != f_can()) { can = !can; w |= TABS; }
    if (w & ALL) { u_fill(0, 0, 320, 240, 0); w = ALL | WAVE | TOP | TABS; }
    if (w & WAVE) { v_wave(); if (V.bad) { snprintf(t, sizeof t, "Карта не читается"); u_text(90, 84, t, CL_RED, 0, 0, 20); } if (V.curs) v_curs(); }
    if (V.mode == VM_CUR) { if (w & (ALL | TABS)) { u_fill(0, SY - 6, 320, SH + 13, 0); V.fw = 0; } if (w) v_readout(); }
    else if (w & (ALL | TABS)) { if (V.fw && !(w & ALL)) v_frame(true); else v_strip(); } else if (w & WAVE) v_frame(true);
    if (w & (TOP | WAVE | CUR)) v_top();
    if (w & TABS) v_tabs();
    w = 0;
    int k = u_key(200);
    if (k == K_LOST) { vp_save(V.curs); return -2; }
    if (k == K_REDRAW) { w = ALL; continue; }
    if (k == (KEY_SEL | EV_LONG << 8)) { vp_save(wc); return 0; }      /* само нажатие уже переключило вкладку, курсоры могли открыться зря */
    int d = ISR_(k, KEY_INC) ? 1 : ISR_(k, KEY_DEC) ? -1 : 0; rp_ = d && k >> 8 ? rp_ + 1 : 0;
    if (ISK(k, KEY_SEL)) {
      wc = V.curs; V.mode = (V.mode + 1) % VM_N; w = TABS | TOP; V.hgt = false;
      if (V.mode == VM_CUR) { for (int i = 0; i < 2; i++) if (c_x(i) < 0 || !V.curs) V.cur[i] = V.p + V.span * (i + 1) / 3; V.curs = true; w |= WAVE; }
      else if (V.curs && V.mode == VM_MARK) { V.curs = false; w |= WAVE; }
      if (V.mode == VM_MARK) { V.mk = -1; }
      continue;
    }
    bool ok = ISK(k, KEY_OK);
    if (V.mode == VM_ZOOM) {
      if (k == (KEY_OK | EV_LONG << 8)) { V.sv = false; v_whole(); w = WAVE | TOP; }      /* забыть место */
      else if (ok) { if (V.tb >= 0) v_all(); else if (V.sv) v_at(V.stb, V.sp); else continue; w = WAVE | TOP; }
      if (d) { int64_t m = V.p + V.span / 2; int o = V.tb; if (V.tb < 0) { if (d > 0) v_tb(tb_all() - 1, m, VW / 2); } else v_tb(V.tb - d, m, VW / 2); if (o != V.tb) w = WAVE | TOP; }
    } else if (V.mode == VM_CUR) {
      if (ok) { V.act ^= 1; v_curs_off(); v_curs(); w = CUR | TABS; }
      if (d) {
        v_curs_off();
        int64_t st = V.span / VW; if (st < 1) st = 1; if (rp_ > 3) st *= 4; if (rp_ > 15) st *= 3;
        int64_t c = V.cur[V.act] + d * st; if (c < V.p) c = V.p; if (c > V.p + V.span - 1) c = V.p + V.span - 1; if (c > V.N - 1) c = V.N - 1; V.cur[V.act] = c;
        v_curs(); w = CUR;
      }
    } else if (V.mode == VM_FILT) {
      if (!f_can()) continue;
      if (ok) { if (!V.flt) { V.flt = 3; V.fv = 2; } else V.fv = V.fv == 2 ? 0 : V.fv + 1; w = WAVE | TOP | TABS; }      /* записано, чистый, оба */
      if (d && k >> 8 == EV_PRESS) { int q = V.flt + d; if (q < 0 || q > 6) continue; if (!V.fv) V.fv = 2; V.flt = q; w = WAVE | TOP | TABS; }
    } else if (V.mode == VM_VOLT) {
      if (k == (KEY_OK | EV_LONG << 8)) { V.man = V.hgt = false; w = WAVE | TOP | TABS; }
      else if (ok && V.man) { V.hgt = !V.hgt; w = TABS; }
      if (d && V.hgt) { V.top -= d * V.div / 2; w = WAVE; }
      else if (d && k >> 8 == EV_PRESS && v_volt(d)) w = WAVE | TOP | TABS;
    } else {
      if (V.mode == VM_PAN && d) { int64_t o = V.p, st = V.span / 10 * (rp_ > 12 ? 5 : rp_ > 4 ? 2 : 1); if (st < 1) st = 1; v_set(V.p + d * st); if (o != V.p) w = WAVE | TOP; }
      if (V.mode == VM_MARK && d && R.h.nm) {
        int i = V.mk;
        if (i < 0) {                           /* первая от того места, где стоим */
          int64_t m = V.tb < 0 ? (d > 0 ? -1 : V.N) : V.p + V.span * 2 / 5;
          if (d > 0) { i = 0; while (i < (int)R.h.nm - 1 && (R.m[i] & ~1u) <= m) i++; } else { i = R.h.nm - 1; while (i > 0 && (R.m[i] & ~1u) >= m) i--; }
        } else { i += d; if (i < 0 || i >= (int)R.h.nm) continue; }
        v_mark(i); w = WAVE | TOP;
      }
      if (ok) {
        int a = 0; snprintf(t, sizeof t, "Запись %04u", UU(R.h.no)); int r = menu(t, 4, n_vmenu, &a);
        if (r == -2) { vp_save(V.curs); return r; } if (r == 3) { vp_save(V.curs); return 1; } if (r == 1) v_all();
        if (r == 2) { static char q[500]; v_info_scr(q, sizeof q); if (say_screen(t, q, CL_WHITE) == -2) return -2; }
        w = ALL;
      }
    }
  }
}
static int viewer(void)
{
  if (T.run || !(pV = (struct view_t *)malloc(sizeof *pV))) return say_screen("Просмотр", "Мало памяти. Выключи Wi-Fi и повтори", CL_YELLOW);
  if (!rb_take()) { free(pV); return say_screen("Просмотр", "Мало памяти. Выключи Wi-Fi и повтори", CL_YELLOW); }
  T.kind = TJ_OPEN; T.run = 1;                 /* карта занята просмотром */
  int r = get(R.s0 + SPC, rT, 8) ? viewer_() : 0;
  T.run = 0; rb_give(); free(pV);
  return r;
}
#undef V
#undef vs_
