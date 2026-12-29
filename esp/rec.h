/* Запись настоящего сигнала. Файл RECnnnn.DSO лежит на карте одним куском и пишется только вперёд:
   кусок 0   заголовок head_t, метки (секторы 1..4), переключения вольт (сектор 5),
             пропавшие места (секторы 6, 7: номер байта, сколько байт)
   кусок 1   таблица всей записи: пары минимум, максимум, до 2048 штук
   дальше    блоки по 32 куска: 31 с данными и обзор (tail_t и пары минимум, максимум по 64 байта);
             после каждых 32 блоков ещё кусок с парами по 4096 байт.
   Пара 255, 0 значит «данных нет». Обзоры нужны, чтобы просмотр не читал гигабайты.
   Если питание пропало, длина находится по обзорам: в них номер записи и номер блока */
#pragma once
#define RMAGIC 0x4F534452u
#define TMAGIC 0x4C494154u
#define NMARK  512
#define NCHG   60
#define NGAP   128
#define NTAB   2048
#define NREC   40
#define SBD    31u                            /* кусков данных в блоке */
#define GRD    992u                           /* и в 32 блоках */
#define FMAX   524287u                        /* кусков в файле: предел FAT32 4 ГБ */
typedef struct {
  uint32_t magic, ver, id, state;             /* state: 1 идёт, 2 закрыта, 3 восстановлена после обрыва */
  uint32_t mode, div2;                        /* время байта в мкс = номер * 7 * div2 / 12 */
  uint32_t info; int32_t ofs, vpos;           /* делитель | вход << 8; нуль и сдвиг в точках экрана */
  uint32_t t0, n, lost, nm, nch, tn, tk;      /* время начала; кусков данных; потеряно посылок; меток; переключений; таблица: пар и по сколько 4 КБ в паре */
  uint32_t lo, hi, no, ngap, rsv[108];
} head_t;
typedef struct { uint32_t magic, id, sb, n, info, lost, nm, m0, m[56]; } tail_t;
static_assert(sizeof(head_t) == 512 && sizeof(tail_t) == 256, "rec");
static const uint16_t recDiv[3] = { 2, 16, 171 };
static uint8_t recMode = 0, recDur = 0;       /* настройки: режим; 0 до остановки, 1, 10, 60 минут */
static const uint8_t durMin[4] = { 0, 1, 10, 60 };
/* метки сами. Младший бит номера байта: 1 значит, что метка поставлена сама */
enum { AK_OFF, AK_HI, AK_LO, AK_OUT, AK_LOST };
static uint8_t aKind = AK_OFF, aPau = 1, aTmo = 2;   /* вид; номер паузы между метками; номер времени тишины */
static int aHi = 15000, aLo = 9000;           /* уровни, мВ; для «сигнал пропал» нужен один, aHi */
static const uint16_t auPau[5] = { 200, 1000, 5000, 10000, 30000 }, auTmo[7] = { 10, 20, 50, 100, 200, 500, 1000 };   /* мс */
static const uint16_t vs2[9] = { 500, 200, 100, 50, 20, 10, 5, 2, 1 };        /* вольт на деление, шаг 10 мВ */
static int k_vs(uint32_t info) { int k = (int)(info & 255) - 4; return k < 0 ? 0 : k > 8 ? 8 : k; }
/* поправка вольт. Для положений, которые не проверяли, берётся среднее по проверенным */
static struct { uint16_t g[9]; int16_t z[9]; uint32_t mask; } K;      /* множитель x10000, нуль в 1/16 точки, что проверено */
static int cal_g(int k)
{
  if (K.mask >> k & 1) return K.g[k];
  int s = 0, n = 0; for (int i = 0; i < 9; i++) if (K.mask >> i & 1) { s += K.g[i]; n++; }
  return n ? s / n : 10000;
}
static int cal_z(int k) { return K.mask >> k & 1 ? K.z[k] : 0; }
static int pt16_mv(int p, uint32_t info)      /* точки x16 от нуля в милливольты */
{
  int k = k_vs(info); int64_t v = (int64_t)(p - cal_z(k)) * 825 * vs2[k] * cal_g(k), d = 2048LL * 16 * 10000;
  return (v + (v < 0 ? -d : d) / 2) / d;
}
static int pt_mv(int pt, uint32_t info) { return pt16_mv(pt * 16, info); }
static int mv_pt(int mv, uint32_t info)
{
  int k = k_vs(info); int64_t d = 825LL * vs2[k] * cal_g(k), v = (int64_t)mv * 2048 * 10000 + d * cal_z(k) / 16;
  return (v + (v < 0 ? -d : d) / 2) / d;
}
static struct {
  volatile uint8_t st, stop;                  /* st: 0 нет, 1 пишем, 2 закрываем */
  volatile uint32_t nm, nch, total;
  uint32_t m[NMARK], chp[NCHG], chi[NCHG];
  uint32_t gp[NGAP], gl[NGAP], ng;            /* где данные пропали и сколько байт */
  head_t h;                                   /* открытая или последняя запись */
  char fn[20];
  uint32_t s0;                                /* первый сектор открытой записи */
  volatile uint32_t na;                       /* сколько меток поставлено само */
  uint8_t col[600];                           /* вся запись на 300 столбиков */
} R;
typedef struct { uint16_t no; uint8_t mode, st; uint32_t n, nm, t0; } rl_t;
static rl_t *rl; static volatile int nrl; static int openNo;

static uint32_t rec_bps(int m) { return 12000000u / (7 * recDiv[m]); }
static uint32_t rec_ms(uint64_t bytes, uint32_t div2) { return bytes * 7 * div2 / 12000; }
static uint32_t fc_data(uint32_t d) { return 2 + d / GRD * 1025 + d % GRD / SBD * 32 + d % GRD % SBD; }
static uint32_t fc_tail(uint32_t sb) { return 2 + sb / 32 * 1025 + sb % 32 * 32 + 31; }
static uint32_t fc_l2(uint32_t g) { return 2 + g * 1025 + 1024; }
static uint32_t fc_size(uint32_t d) { return !d ? 2 : fc_tail((d - 1) / SBD) + 1 + (d % GRD == 0); }
static uint32_t d_fit(uint32_t f) { if (f < 34) return 0; uint32_t r = (f - 2) % 1025 / 32; return (f - 2) / 1025 * GRD + (r > 31 ? 31 : r) * SBD; }

/* Память под обзоры: блок rb (8 КБ), пары по 4 КБ и таблица (по 4 КБ). Мелкие берём из остатков, куда кусок буфера
   не помещается, блок из самого буфера. grow: буфер забирает ещё и то, что лежало про запас для карты: она уже
   подключена. Потом всё возвращается */
static uint8_t *rb, *rL, *rT; static uint8_t rbHow, grown;   /* rbHow: бит 0 rb из буфера, бит 1 rL и rT одним куском из буфера */
static uint8_t *dma_get(uint32_t n) { return (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_DMA); }
static void q_add(uint8_t *p) { for (int i = cN; i > cD; i--) { cq[i] = cq[i - 1]; cir[i] = cir[i - 1]; } cq[cD] = p; cir[cD] = false; cD++; cN++; }
static uint8_t *q_pop(void) { uint8_t *p = cq[--cD]; cN--; for (int i = cD; i < cN; i++) { cq[i] = cq[i + 1]; cir[i] = cir[i + 1]; } return p; }
static void rb_give(void)
{
  while (grown) { heap_caps_free(q_pop()); grown--; }
  if (rbHow & 2) q_add(rL); else { heap_caps_free(rL); heap_caps_free(rT); }
  if (rbHow & 1) q_add(rb); else heap_caps_free(rb);
  rb = rL = rT = NULL; rbHow = 0;
}
static bool rb_take(bool grow = false)
{
  static const uint16_t keep[] = { 4608, 4608, 3400, 2300, 1400, 1400 };       /* приём, его стек, файл и папка при закрытии */
  void *g[6] = { 0 };
  if (grow) { if (fl) { free(fl); fl = NULL; nfl = 0; } for (int i = 0; i < 6; i++) g[i] = heap_caps_malloc(keep[i], MALLOC_CAP_DMA); }
  rbHow = grown = 0;
  if (cD >= 3) { rb = q_pop(); rbHow = 1; } else rb = dma_get(CH);
  rL = dma_get(4096); rT = dma_get(4096);
  if (!rL || !rT) { heap_caps_free(rL); heap_caps_free(rT); rL = rT = NULL; if (cD >= 3) { rL = q_pop(); rT = rL + 4096; rbHow |= 2; } }
  if (!rb || !rL) { rL = rT = NULL; rb_give(); for (void *p : g) heap_caps_free(p); return false; }
  uint8_t *p; while (grow && cN < MAXN && (p = dma_get(CH))) { q_add(p); grown++; }
  for (void *p : g) heap_caps_free(p);
  return true;
}
static const char *size_s(uint32_t d, char *b, int n)
{
  uint32_t k = (uint64_t)fc_size(d) * CH / 1000;
  if (k < 1000) snprintf(b, n, "%u КБ", UU(k)); else if (k < 1000000) snprintf(b, n, "%u МБ", UU(k / 1000)); else snprintf(b, n, "%u.%u ГБ", UU(k / 1000000), UU(k / 100000 % 10));
  return b;
}
/* ---------- обзоры ---------- */
static uint32_t oD, oS0, oM0, oTc; static uint8_t oTl, oTh;   /* следующий кусок данных; первый сектор файла; метки в прошлом обзоре; набираемая пара таблицы */
#define oT  rb                                /* обзор блока */
#define oL2 rL                                /* пары по 4 КБ */
#define oTb rT                               /* таблица */
static void tab_push(uint8_t lo, uint8_t hi)  /* ещё 4 КБ записи */
{
  head_t *h = &R.h;
  if (lo < oTl) oTl = lo; if (hi > oTh) oTh = hi;
  if (lo <= hi) { if (lo < h->lo) h->lo = lo; if (hi > h->hi) h->hi = hi; }
  if (++oTc < h->tk) return;
  uint8_t *t = oTb;
  t[h->tn * 2] = oTl; t[h->tn * 2 + 1] = oTh; h->tn++; oTc = 0; oTl = 255; oTh = 0;
  if (h->tn < NTAB) return;
  for (int i = 0; i < NTAB / 2; i++) { uint8_t *p = t + i * 4; t[i * 2] = p[0] < p[2] ? p[0] : p[2]; t[i * 2 + 1] = p[1] > p[3] ? p[1] : p[3]; }
  h->tn = NTAB / 2; h->tk *= 2;
}
static void ov_begin(uint32_t s0)
{
  R.ng = 0; oD = oM0 = oTc = 0; oTl = 255; oTh = 0; oS0 = s0;
  R.h.tn = 0; R.h.tk = 1; R.h.lo = 255; R.h.hi = 0;
}
static void gap_add(uint32_t frame)           /* пропала посылка с этим номером */
{
  uint32_t p = frame * FR_DATA, n = R.ng;
  if (n && (R.gp[n - 1] + R.gl[n - 1] == p || n == NGAP)) R.gl[n - 1] = p + FR_DATA - R.gp[n - 1];   /* список полон: последнее место растягивается */
  else { R.gp[n] = p; R.gl[n] = FR_DATA; R.ng = n + 1; }
}
static bool ov_tail(uint32_t sb)              /* записать обзор блока */
{
  tail_t *t = (tail_t *)oT;
  t->magic = TMAGIC; t->id = R.h.id; t->sb = sb; t->n = (oD - 1) % SBD + 1; t->info = R.nch ? R.chi[R.nch - 1] : R.h.info; t->lost = R.h.lost;
  t->m0 = oM0; t->nm = R.nm; for (uint32_t i = 0; i < 56; i++) t->m[i] = oM0 + i < t->nm ? R.m[oM0 + i] : 0;
  oM0 = t->nm - oM0 > 56 ? oM0 + 56 : t->nm;
  return put(oS0 + fc_tail(sb) * SPC, oT, SPC);
}
static portMUX_TYPE rmx = portMUX_INITIALIZER_UNLOCKED;
static bool mark_add(uint32_t pos, bool self)   /* зовут из двух задач */
{
  bool ok = false;
  portENTER_CRITICAL(&rmx);
  uint32_t n = R.nm;
  if (n < (self ? NMARK - 64u : NMARK)) { R.m[n] = (pos & ~1u) | self; R.nm = n + 1; if (self) R.na = R.na + 1; ok = true; }   /* 64 места всегда остаются для ручных */
  portEXIT_CRITICAL(&rmx);
  return ok;
}
static void marks_sort(uint32_t *m, uint32_t n) { for (uint32_t i = 1; i < n; i++) { uint32_t v = m[i], j = i; for (; j && m[j - 1] > v; j--) m[j] = m[j - 1]; m[j] = v; } }
/* ---------- метки сами: проверяется каждый замер ---------- */
static struct { uint8_t kind; int th, tl; bool in, live; int8_t side; uint8_t ne; uint32_t hold, pause, tmo, last, info; } E;
static volatile bool auNew;                    /* уровень или вид поменяли во время записи */
static bool auDirty;                           /* запомнить их, когда запись закончится */
static void au_level(uint32_t info)           /* уровни в единицах замера */
{
  E.info = info;
  int h = (mv_pt(aHi, info) + 512 + R.h.ofs) / 4, l = (mv_pt(aLo, info) + 512 + R.h.ofs) / 4;
  E.th = E.kind == AK_LO ? 999 : h; E.tl = E.kind == AK_HI ? -1 : l;
}
static void au_begin(void)
{
  memset(&E, 0, sizeof E); E.kind = aKind; E.in = true; R.na = 0; auNew = false;
  uint32_t bps = rec_bps(R.h.mode); E.pause = (uint64_t)bps * auPau[aPau] / 1000; E.tmo = (uint64_t)bps * auTmo[aTmo] / 1000;
  au_level(R.h.info);
}
static void au_feed(uint32_t pos, const uint8_t *o, const volatile uint32_t *w)   /* 128 пар по 64 байта */
{
  uint32_t info = R.nch ? R.chi[R.nch - 1] : R.h.info;
  if (auNew) {                                 /* линию двигают: ещё секунду метки сами не ставятся */
    auNew = false; E.kind = aKind; au_level(info); E.in = true; E.live = false; E.ne = 0; E.side = 0; E.hold = pos + rec_bps(R.h.mode);
    if (!E.kind) return;
  }
  if (info != E.info) { au_level(info); E.in = true; E.live = false; E.ne = 0; E.hold = pos + rec_bps(R.h.mode) / 2; }   /* переключили вольты: щелчок не событие */
  for (int i = 0; i < 128; i++, o += 2, pos += 64) {
    int lo = o[0], hi = o[1];
    if (lo > hi) { E.last = pos; continue; }
    if (E.kind != AK_LOST) {
      if (hi <= E.th && lo >= E.tl) { E.in = false; continue; }
      if (!E.in && pos >= E.hold) {
        uint32_t k = 0; for (; k < 63; k++) { int v = w[(i * 64 + k) / 4] >> (k & 3) * 8 & 255; if (v > E.th || v < E.tl) break; }
        mark_add(pos + k, true);
      }
      E.in = true; E.hold = pos + 64 + E.pause;
      continue;
    }
    bool dn = lo <= E.th - 2, up = hi >= E.th + 2; int8_t s = dn && up ? 2 : dn ? -1 : up ? 1 : 0;
    bool edge = s == 2 || (s && E.side && E.side != 2 && s != E.side);
    if (s) E.side = s;
    if (edge) { if (pos - E.last > E.tmo) E.ne = 0; E.last = pos; if (E.ne < 200) E.ne++; if (E.ne >= 4) E.live = true; }
    else if (E.live && pos - E.last > E.tmo) { E.live = false; E.ne = 0; if (E.last >= E.hold) { mark_add(E.last + 64, true); E.hold = pos + E.pause; } }
  }
}
/* учесть кусок данных oD; src может быть в памяти программ, поэтому только словами. miss: каких посылок нет */
static bool ov_chunk(const uint8_t *src, uint8_t miss)
{
  uint32_t k = oD % SBD, g = oD % GRD; uint8_t *o = oT + 256 + k * 256;
  const volatile uint32_t *w = (const volatile uint32_t *)src;
  if (!k) memset(oT + 256, 0, CH - 256);
  for (int f = 0; f < 4; f++) if (miss >> f & 1) gap_add(oD * FPC + f);
  for (int j = 0; j < 2; j++) {
    uint32_t L = 255, H = 0;
    for (int i = 0; i < 64; i++, o += 2) {
      uint32_t lo = 255, hi = 0;
      if (!(miss >> (i / 32 + j * 2) & 1)) for (int q = 0; q < 16; q++) {
        uint32_t v = w[q], b;
        b = v & 255; if (b < lo) lo = b; if (b > hi) hi = b;
        b = v >> 8 & 255; if (b < lo) lo = b; if (b > hi) hi = b;
        b = v >> 16 & 255; if (b < lo) lo = b; if (b > hi) hi = b;
        b = v >> 24; if (b < lo) lo = b; if (b > hi) hi = b;
      }
      w += 16; o[0] = lo; o[1] = hi;
      if (lo < L) L = lo; if (hi > H) H = hi;
    }
    oL2[(g * 2 + j) * 2] = L; oL2[(g * 2 + j) * 2 + 1] = H; tab_push(L, H);
  }
  if (E.kind || auNew) au_feed(oD * CH, oT + 256 + k * 256, (const volatile uint32_t *)src);
  oD++;
  bool ok = true;
  if (oD % SBD == 0) ok = ov_tail(oD / SBD - 1);
  if (oD % GRD == 0) ok = put(oS0 + fc_l2(oD / GRD - 1) * SPC, oL2, SPC / 2) && ok;
  return ok;
}
static bool put_head(uint32_t s0)             /* заголовок, метки, переключения. Затирает oT */
{
  memset(oT, 0, 8 * 512);
  memcpy(oT, &R.h, 512); memcpy(oT + 512, R.m, R.h.nm * 4);
  for (uint32_t i = 0; i < R.h.nch; i++) { ((uint32_t *)(oT + 5 * 512))[i * 2] = R.chp[i]; ((uint32_t *)(oT + 5 * 512))[i * 2 + 1] = R.chi[i]; }
  for (uint32_t i = 0; i < R.h.ngap; i++) { ((uint32_t *)(oT + 6 * 512))[i * 2] = R.gp[i]; ((uint32_t *)(oT + 6 * 512))[i * 2 + 1] = R.gl[i]; }
  return put(s0, oT, 8);
}
/* закрыть запись: хвост, таблица, заголовок, лишнее место вернуть карте */
static const char *rec_close(int state)
{
  bool ok = true;
  marks_sort(R.m, R.nm);
  R.h.n = oD; R.h.nm = R.nm; R.h.nch = R.nch; R.h.ngap = R.ng; R.h.state = state;
  if (oD % SBD) { for (uint32_t i = 256 + oD % SBD * 256; i < CH; i += 2) { oT[i] = 255; oT[i + 1] = 0; } if (state == 2) ok = ov_tail(oD / SBD); }
  if (oTc) { uint32_t k = R.h.tk; R.h.tk = 1; tab_push(255, 0); if (R.h.tk == 1) R.h.tk = k; else R.h.tk = k * 2; }
  ok = put(oS0 + SPC, oTb, 8) && ok;
  ok = put_head(oS0) && ok;
  if (!ok) return cerr[0] ? cerr : "Карта не приняла конец записи";
  FRESULT x = f_open(&fil, R.fn, FA_WRITE | FA_OPEN_EXISTING), y;
  if (x) return "Файл не открывается";
  x = f_lseek(&fil, (uint64_t)fc_size(oD) * CH); if (!x) x = f_truncate(&fil);
  if (!x) { FATFS *fs = fil.obj.fs; fs->last_clst = fil.obj.sclust + ((uint64_t)fc_size(oD) * SPC + fs->csize - 1) / fs->csize - 1; }   /* следующий файл встанет сразу за этим */
  y = f_close(&fil);
  return x || y ? "Не удалось закрыть файл" : NULL;
}

/* ---------- место под запись ---------- */
/* Сплошной кусок до want кусков по 8 КБ, *got сколько нашлось. Цепочка кластеров пишется сразу пачками:
   обычным способом 4 ГБ занимали бы полминуты. Буфер: rb */
static const char *rec_alloc(const char *fn, uint32_t want, uint32_t *got, uint32_t *s0)
{
  static char e[100]; FATFS *fs; DWORD fr;
  if (f_getfree("0:", &fr, &fs)) return "Таблица файлов карты не читается";
  uint32_t cs = fs->csize;
  if (fs->fs_type != FS_FAT32) {
    uint64_t mx = (uint64_t)fr * cs / SPC; if (want > mx) want = mx; if (want > 200000) want = 200000;
    *got = want; return want < 34 ? "На карте нет места" : make_file(fn, (uint64_t)want * CH, s0);
  }
  uint32_t need = ((uint64_t)want * SPC + cs - 1) / cs, end = fs->n_fatent, from = fs->last_clst, bs = 0, bn = 0;
  uint32_t *b = (uint32_t *)rb; const uint32_t bw = CH / 4;            /* записей в буфере */
  if (from < 2 || from >= end) from = 2;
  FRESULT x = f_open(&fil, fn, FA_WRITE | FA_CREATE_ALWAYS);
  if (!x) x = f_sync(&fil);
  if (x) { snprintf(e, sizeof e, "Файл не создаётся (код %d)", x); return e; }
  uint32_t al = 8192 / cs; if (!al) al = 1;                               /* начало на границе 4 МБ: так карте легче */
  uint32_t sh = (fs->database / cs) % al;                                 /* если сама область не кратна, просто кратно кластеру */
  for (int p = 0; p < 2 && bn < need; p++) {
    uint32_t c = p ? 2 : from, e_ = p ? from : end, rs = 0, rn = 0, have = 0xFFFFFFFF;
    if (p) { e_ = from + need < end ? from + need : end; }
    for (; c < e_ && bn < need; c++) {
      if (c / bw != have) { have = c / bw; if (!get(fs->fatbase + have * SPC, b, SPC)) { x = FR_DISK_ERR; break; } if (!(have & 31)) delay(1); }
      if (b[c % bw] & 0x0FFFFFFF) { rn = 0; continue; }
      if (!rn) { if ((c - 2 + sh) % al) continue; rs = c; }
      if (++rn > bn) { bn = rn; bs = rs; }
    }
    if (x) break;
  }
  if (bn > need) bn = need;
  *got = (uint64_t)bn * cs / SPC; if (*got > want) *got = want;
  if (x || *got < 34) { f_close(&fil); f_unlink(fn); return x ? "Таблица файлов карты не читается" : "Нет сплошного места: удали с карты лишнее или отформатируй её"; }
  for (uint32_t c = bs; c < bs + bn && !x; ) {                            /* цепочка в обе копии таблицы */
    uint32_t k = c / bw, o = c % bw, n = bw - o; if (n > bs + bn - c) n = bs + bn - c;
    if (n < bw && !get(fs->fatbase + k * SPC, b, SPC)) x = FR_DISK_ERR;
    for (uint32_t i = 0; i < n; i++) b[o + i] = (n < bw ? b[o + i] & 0xF0000000 : 0) | (c + i + 1 == bs + bn ? 0x0FFFFFFF : c + i + 1);
    uint32_t se = o / 128, sn = (o + n + 127) / 128 - se;
    for (int f = 0; f < fs->n_fats && !x; f++) if (!put(fs->fatbase + f * fs->fsize + k * SPC + se, (uint8_t *)b + se * 512, sn)) x = FR_DISK_ERR;
    c += n;
  }
  fs->winsect = (LBA_t)0 - 1;                                             /* копия сектора в памяти устарела */
  if (!x) {
    fil.obj.sclust = bs; fil.obj.objsize = (FSIZE_t)*got * CH; fil.flag |= 0x40;
    if (fs->free_clst <= fs->n_fatent - 2) fs->free_clst -= bn;
    fs->last_clst = bs + bn - 1; fs->fsi_flag |= 1;
    *s0 = file_sec();
  }
  FRESULT y = f_close(&fil);
  if (x || y) { snprintf(e, sizeof e, "Место под запись не выделилось (код %d)", x ? x : y); return e; }
  return NULL;
}
static int rec_scan(uint16_t *no, int max)    /* номера записей на карте, новые первыми */
{
  FF_DIR d; FILINFO *f = (FILINFO *)malloc(sizeof(FILINFO)); int n = 0;
  if (!f) return -1;
  if (f_opendir(&d, "0:/")) { free(f); return -1; }
  while (!f_readdir(&d, f) && f->fname[0]) {
    unsigned v; char c;
    if (sscanf(f->fname, "REC%4u.DS%c", &v, &c) != 2 || c != 'O') continue;
    int i = n < max ? n : max; while (i && no[i - 1] < v) i--;
    if (i >= max) continue;
    if (n < max) n++;
    memmove(no + i + 1, no + i, (n - 1 - i) * 2); no[i] = v;
  }
  f_closedir(&d); free(f);
  return n;
}
static void rec_name(int no) { snprintf(R.fn, sizeof R.fn, "0:/REC%04d.DSO", no); }

/* ---------- сама запись ---------- */
static bool rec_real(void)
{
  uint16_t last[1]; uint32_t s0 = 0, got = 0, pmax = 0, bad = 0, buf, v; int64_t bt = 0;
  R.st = 0; R.stop = 0; R.nm = R.nch = 0;
  tclr("Запись");
  if (spd < 0) { tl(0, "Первый раз: проверяю провода"); if (!wires()) return false; tclr("Запись"); }
  bool mem = mem_ready();
  rep_head("ЗАПИСЬ СИГНАЛА");
  if (!mem) return recf("Мало памяти под буфер: свободно %u КБ", UU(ram_free()));
  tl(0, "Проверяю карту");
  if (!card_ready()) return recf("%s", card_why());
  int n = rec_scan(last, 1);
  if (n < 0) return recf("Список файлов не читается");
  int no = n ? last[0] + 1 : 1; if (no > 9999) return recf("Номера записей кончились: удали старые");
  rec_name(no);
  tl(0, "Готовлю место");
  if (!rb_take(true)) return recf("Мало памяти");
  werr = 0; cerr[0] = 0;
  uint32_t bps = rec_bps(recMode), want = FMAX;
  if (recDur) { want = fc_size(((uint64_t)bps * durMin[recDur] * 60 + CH - 1) / CH); if (want > FMAX) want = FMAX; }
  const char *e = rec_alloc(R.fn, want, &got, &s0);
  uint32_t D = d_fit(got); if (recDur && got == want) D = ((uint64_t)bps * durMin[recDur] * 60 + CH - 1) / CH;
  if (e || T.stop || !D) { rb_give(); if (T.stop && !e) f_unlink(R.fn); return e ? recf("%s", e) : false; }
  memset(&R.h, 0, sizeof R.h);
  R.h.magic = RMAGIC; R.h.ver = 1; R.h.id = esp_random(); R.h.state = 1; R.h.mode = recMode; R.h.div2 = recDiv[recMode]; R.h.no = no;
  if (lk_get(MOST2_ADDR, &v)) R.h.info = v;
  if (lk_get(MOST2_ADDR + offsetof(most2_t, ofs), &v)) R.h.ofs = (int32_t)v;
  if (lk_get(MOST2_ADDR + offsetof(most2_t, vpos), &v)) R.h.vpos = (int32_t)v;
  time_t t = time(NULL); R.h.t0 = t > 1700000000 ? (uint32_t)t : 0;
  ov_begin(s0); R.total = D; au_begin();
  if (!put_head(s0)) { rb_give(); return recf("%s", cerr); }
  buf = (cN - 1) * CH; head = 0; tail = 0;
  writer = xTaskGetCurrentTaskHandle(); ulTaskNotifyTake(pdTRUE, 0);
  rxDec = recMode; bool on = rx_open(SPD[spd], spha, 3, D); rxDec = 0;
  if (!on) { rx_close(); rb_give(); f_unlink(R.fn); return recf("Не запустился приём с DSO"); }
  int64_t t0 = NOW(); char why[80] = ""; int row = 0; bool gone = false; uint32_t clkd = 0;
  R.st = 1;
  for (;;) {
    uint32_t a = head - tail;
    if (R.stop && !clkd) { clkd = 1; if (X.n) X.total = X.cur + 1; else X.fin = 1; }   /* дописать начатый кусок */
    if (!a) {
      if (gone || X.fin) break;
      if (X.dead) { snprintf(why, sizeof why, "DSO перестал слать данные"); rx_close(); gone = true; ring_close(); continue; }
      ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(50)); continue;
    }
    if (a < 2 && !X.fin && !gone) { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20)); a = head - tail; }
    uint32_t k = tail % cN, d = cno[k], m = 1;
    bool ok = true;
    R.h.lost = X.gaps + X.dropb;
    while (oD < d) ok = ov_chunk(oT, 15) && ok;             /* пропущенные куски */
    bool ir = cir[k]; uint8_t *src = cq[k];
    while (m < (ir ? (uint32_t)bncN : 4) && m < a && k + m < (uint32_t)cN && d % SBD + m < SBD && cir[k + m] == ir && (ir || cq[k + m] == cq[k] + m * CH) && cno[k + m] == d + m) m++;
    if (ir) { for (uint32_t i = 0; i < m; i++) cp4(bnc + i * CH, cq[k + i], CH); src = bnc; }
    int64_t tm = NOW();
    ok = put(s0 + fc_data(d) * SPC, src, m * SPC) && ok;
    for (uint32_t i = 0; i < m; i++) ok = ov_chunk(src + i * CH, cms[k + i]) && ok;
    uint32_t us = NOW() - tm; bt += us; if (us > pmax) pmax = us;
    if (!ok) { bad += m; if (++row > 5) { snprintf(why, sizeof why, "Карта не принимает запись"); tail = tail + m; break; } } else row = 0;
    tail = tail + m; X.fnow = (head - tail) * CH;
  }
  uint32_t gaps = X.gaps, drop = X.dropb, sb = X.bad, sl = X.slips, fmax = X.fmax, ms = (NOW() - t0) / 1000;
  R.st = 2; R.h.lost = gaps + drop;
  if (!gone) rx_close();
  tl(0, "Закрываю файл");
  e = oD ? rec_close(2) : NULL;
  if (!oD) f_unlink(R.fn);
  rb_give(); R.st = 0;
  uint32_t len = rec_ms((uint64_t)oD * CH, R.h.div2), lost = rec_ms((uint64_t)R.h.lost * FR_DATA, R.h.div2);
  rep("Запись %04d, режим %u, длина %u.%u с, прошло %u.%u с, кусков %u", no, recMode, UU(len / 1000), UU(len % 1000 / 100), UU(ms / 1000), UU(ms % 1000 / 100), UU(oD));
  rep("Потеряно посылок: в DSO %u, в ESP %u; испорчено %u, добавок %u", UU(gaps), UU(drop), UU(sb), UU(sl));
  rep("Буфер: максимум %u из %u КБ. Карта %s %u МГц: самая долгая запись %u мс, ошибок %u", UU(fmax / 1024), UU(buf / 1024), sdm ? "SD" : "SPI", UU(cKhz / 1000), UU(pmax / 1000), UU(werr));
  if (cerr[0]) rep("%s", cerr);
  T.stop = 0; tclr("Запись закончена");
  if (!oD) return recf("%s", why[0] ? why : "Ничего не записано");
  tl(0, "Запись %04d", no);
  tl(1, "Длина %u:%02u.%u", UU(len / 60000), UU(len / 1000 % 60), UU(len % 1000 / 100));
  { char z[20]; tl(2, "Размер %s", size_s(oD, z, sizeof z)); }
  if (R.na) tl(3, "Меток: %u, из них сами: %u", UU(R.h.nm), UU(R.na)); else tl(3, "Меток: %u", UU(R.h.nm));
  tl(4, "%cПотеряно %u мс", R.h.lost ? 2 : 1, UU(lost));
  if (e) return recf("%s", e);
  if (why[0]) return recf("%s. Что успел, сохранил", why);
  if (bad) return recf("Карта приняла не всё: %u кусков с ошибкой", UU(bad));
  if (!R.stop && !recDur) { tl(6, "\3Место для этой записи кончилось"); }
  tl(8, R.h.lost ? "\3Сохранено, есть потери" : "\1Сохранено без потерь"); rep("Итог: %s", R.h.lost ? "сохранено с потерями" : "хорошо, без потерь");
  return true;
}

/* ---------- список, открытие, восстановление ---------- */
static bool rd_sec(uint32_t s, void *b, uint32_t n) { return get(s, b, n); }
static bool rec_open_file(int no, uint32_t *s0, uint64_t *size)   /* заголовок в R.h, буфер rb уже взят */
{
  rec_name(no);
  if (f_open(&fil, R.fn, FA_READ)) return false;
  *s0 = file_sec(); *size = f_size(&fil); f_close(&fil);
  if (*size < 2 * CH || !rd_sec(*s0, oT, 1)) return false;
  memcpy(&R.h, oT, 512);
  return R.h.magic == RMAGIC && R.h.div2 && R.h.mode < 3;
}
static bool tail_ok(uint32_t s0, uint32_t sb) { tail_t *t = (tail_t *)oT; return rd_sec(s0 + fc_tail(sb) * SPC, t, 1) && t->magic == TMAGIC && t->id == R.h.id && t->sb == sb; }
/* питание пропало во время записи: найти, докуда дописано, и закрыть файл как положено */
static bool rec_fix(uint32_t s0, uint64_t size)
{
  uint32_t lo = 0, hi = d_fit(size / CH) / SBD;
  tl(1, "Запись %04u оборвалась, восстанавливаю", UU(R.h.no));
  while (lo < hi) { uint32_t m = (lo + hi) / 2; if (tail_ok(s0, m)) lo = m + 1; else hi = m; }
  uint32_t ns = lo, sb = 0;
  if (!ns) { f_unlink(R.fn); rep("Запись %04u пустая, удалена", UU(R.h.no)); return false; }
  tail_ok(s0, ns - 1); tail_t *t = (tail_t *)oT;
  uint32_t nm = t->nm, nn = t->n, inf = t->info, lost = t->lost;
  ov_begin(s0); R.nm = R.nch = 0; E.kind = 0;
  for (uint32_t g = 0; g < ns / 32; g++, sb += 32) {
    if (!rd_sec(s0 + fc_l2(g) * SPC, oL2, SPC / 2)) memset(oL2, 0, 4096);
    for (uint32_t i = 0; i < GRD * 2; i++) tab_push(oL2[i * 2], oL2[i * 2 + 1]);
    T.pct = 50ull * sb / ns;
  }
  for (; sb < ns; sb++) {
    if (!rd_sec(s0 + fc_tail(sb) * SPC, oT, SPC)) continue;
    uint32_t c = sb + 1 == ns ? nn : SBD;
    for (uint32_t i = 0; i < c * 2; i++) { uint8_t L = 255, H = 0, *p = oT + 256 + i * 128; for (int q = 0; q < 64; q++) { if (p[q * 2] < L) L = p[q * 2]; if (p[q * 2 + 1] > H) H = p[q * 2 + 1]; } tab_push(L, H); }
  }
  for (uint32_t i = 0; (nm || lost) && i < ns; i++) {                     /* метки и пропавшие места разложены по обзорам */
    if (lost && rd_sec(s0 + fc_tail(i) * SPC, oT, SPC)) for (uint32_t f = 0; f < (i + 1 == ns ? nn : SBD) * FPC; f++) {
      const uint8_t *q = oT + 256 + f * 64; int e = 0; while (e < 32 && q[e * 2] == 255 && !q[e * 2 + 1]) e++;
      if (e == 32) gap_add(i * SBD * FPC + f);
    }
    if (nm && tail_ok(s0, i)) for (uint32_t q = 0; q < 56 && t->m0 + q < t->nm && t->m0 + q < NMARK; q++) { R.m[t->m0 + q] = t->m[q]; if (t->m0 + q + 1 > R.nm) R.nm = t->m0 + q + 1; }
    if (R.nm >= nm && !lost) break;
    if (!(i & 63)) { T.pct = 50 + 50ull * i / ns; delay(1); }
  }
  if (inf != R.h.info) { R.nch = 1; R.chp[0] = 0; R.chi[0] = inf; }
  oD = (ns - 1) * SBD + nn; R.h.lost = lost;
  const char *e = rec_close(3);
  rep("Запись %04u оборвалась, восстановлено %u с. %s", UU(R.h.no), UU(rec_ms((uint64_t)oD * CH, R.h.div2) / 1000), e ? e : "");
  T.pct = -1; tl(1, "");
  return !e;
}
static bool job_list(void)
{
  uint16_t no[NREC]; uint32_t s0; uint64_t z;
  tclr("Просмотр"); tl(0, "Читаю список записей"); nrl = 0;
  if (!card_ready()) return recf("%s", card_why());
  if (!rl) rl = (rl_t *)malloc(sizeof(rl_t) * NREC);
  int n = rec_scan(no, NREC), k = 0;
  if (n < 0 || !rl) return recf("Список файлов не читается");
  if (!rb_take()) return recf("Мало памяти");
  werr = 0; cerr[0] = 0;
  for (int i = 0; i < n && !T.stop; i++) {
    if (!rec_open_file(no[i], &s0, &z)) continue;
    if (R.h.state == 1 && !rec_fix(s0, z)) continue;
    rl_t *r = &rl[k++]; r->no = no[i]; r->mode = R.h.mode; r->st = R.h.state; r->n = R.h.n; r->nm = R.h.nm; r->t0 = R.h.t0;
  }
  rb_give(); nrl = k;
  return true;
}
static bool job_open(void)
{
  uint32_t s0; uint64_t z;
  tclr("Просмотр"); tl(0, "Открываю запись");
  if (!card_ready()) return recf("%s", card_why());
  if (!rb_take()) return recf("Мало памяти");
  bool ok = rec_open_file(openNo, &s0, &z) && R.h.tn && R.h.tn <= NTAB && R.h.nm <= NMARK && R.h.nch <= NCHG && R.h.ngap <= NGAP && rd_sec(s0 + SPC, oTb, 8) && rd_sec(s0 + 1, oT, 7);
  R.s0 = s0;
  if (ok) {
    memcpy(R.m, oT, R.h.nm * 4); marks_sort(R.m, R.h.nm);
    for (uint32_t i = 0; i < R.h.nch; i++) { R.chp[i] = ((uint32_t *)(oT + 4 * 512))[i * 2]; R.chi[i] = ((uint32_t *)(oT + 4 * 512))[i * 2 + 1]; }
    for (uint32_t i = 0; i < R.h.ngap; i++) { R.gp[i] = ((uint32_t *)(oT + 5 * 512))[i * 2]; R.gl[i] = ((uint32_t *)(oT + 5 * 512))[i * 2 + 1]; }
    uint32_t tn = R.h.tn;
    for (uint32_t c = 0; c < 300; c++) {
      uint32_t a = c * tn / 300, b = (c + 1) * tn / 300; if (b <= a) b = a + 1;
      uint8_t L = 255, H = 0; for (; a < b; a++) { if (oTb[a * 2] < L) L = oTb[a * 2]; if (oTb[a * 2 + 1] > H) H = oTb[a * 2 + 1]; }
      R.col[c * 2] = L; R.col[c * 2 + 1] = H;
    }
  }
  rb_give();
  return ok || recf("Файл записи не читается");
}
