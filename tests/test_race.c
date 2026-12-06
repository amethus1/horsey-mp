// src/race.c: the pose codec (a horse as drawn, sent every frame) and the horse-care
// option parser. Both are public, so race.c is linked as it is.
#include "test.h"

#include "../src/race.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static HorsePose g_a, g_b; // big (about 55 KB): kept off the stack
static uint8_t g_buf[16384];

// ---- building poses

static int add_call(HorsePose *h, int kind, Rgba col, int nv) {
  PoseCall *c = &h->call[h->ncalls++];
  c->first = (uint16_t)h->nverts;
  c->nv = (uint16_t)nv;
  c->col = col;
  c->kind = (uint8_t)kind;
  h->nverts += nv;
  return c->first;
}

// A coat square at (ox, oy) with edges (ax, ay), (bx, by), as the game draws it.
static void add_square(HorsePose *h, Rgba col, float ox, float oy, float ax, float ay, float bx,
                       float by) {
  int f = add_call(h, POSE_COAT, col, 6);
  float v[6][2] = {{ox, oy},           {ox + ax, oy + ay}, {ox + bx, oy + by},
                   {ox + ax, oy + ay}, {ox + bx, oy + by}, {ox + ax + bx, oy + ay + by}};
  memcpy(h->xy[f], v, sizeof v);
}

// A grid value: positions travel in 1/16 world units.
static float q16(int v) { return (float)v / 16.0f; }

static void sample_pose(HorsePose *h) {
  memset(h, 0, sizeof *h);
  h->valid = true;
  h->progress = 0.375f;
  h->cloth = (Rgba){200, 30, 40, 255};
  Rgba brown = {120, 70, 20, 255}, white = {255, 255, 255, 255}, black = {0, 0, 0, 200};
  int f = add_call(h, POSE_PLAIN, black, 3);
  float tri[3][2] = {{q16(-40), q16(3)}, {q16(17), q16(-200)}, {q16(1000), q16(-1000)}};
  memcpy(h->xy[f], tri, sizeof tri);
  for (int i = 0; i < 12; i++)
    add_square(h, i % 3 ? brown : white, q16(-64 + 16 * i), q16(-300 + 5 * i), 2.0f, 0.5f, -0.5f, 2.0f);
  f = add_call(h, POSE_DIGIT, white, 6);
  for (int k = 0; k < 6; k++) {
    h->xy[f + k][0] = q16(10 * k);
    h->xy[f + k][1] = q16(-7 * k);
    h->uv[f + k][0] = (float)k / 5.0f;
    h->uv[f + k][1] = 1.0f - (float)k / 7.0f;
  }
  f = add_call(h, POSE_PLAIN, h->cloth, 9);
  for (int k = 0; k < 9; k++) {
    h->xy[f + k][0] = q16(32767 - k);
    h->xy[f + k][1] = q16(-32768 + k);
  }
}

static bool same_pose(const HorsePose *a, const HorsePose *b) {
  if (a->ncalls != b->ncalls || a->nverts != b->nverts || a->progress != b->progress ||
      memcmp(&a->cloth, &b->cloth, 4))
    return false;
  for (int i = 0; i < a->ncalls; i++) {
    const PoseCall *x = &a->call[i], *y = &b->call[i];
    if (x->first != y->first || x->nv != y->nv || x->kind != y->kind || memcmp(&x->col, &y->col, 4))
      return false;
  }
  for (int v = 0; v < a->nverts; v++) {
    if (a->xy[v][0] != b->xy[v][0] || a->xy[v][1] != b->xy[v][1]) return false;
    if (fabsf(a->uv[v][0] - b->uv[v][0]) > 1e-4f || fabsf(a->uv[v][1] - b->uv[v][1]) > 1e-4f)
      return false;
  }
  return true;
}

// ---- hand-made packets

typedef struct {
  uint8_t *p;
  int n;
} W;
static void put(W *w, const void *d, int n) {
  memcpy(w->p + w->n, d, (size_t)n);
  w->n += n;
}
static void put8(W *w, int v) {
  uint8_t b = (uint8_t)v;
  put(w, &b, 1);
}
static void put16(W *w, int v) {
  uint16_t b = (uint16_t)v;
  put(w, &b, 2);
}
static void putf(W *w, float v) { put(w, &v, 4); }

// Header: version 2, progress, cloth, a palette of one colour, and maybe the square edges.
static W head(int has_sq, int ncalls) {
  W w = {g_buf, 0};
  put8(&w, 2);
  putf(&w, 0.5f);
  put(&w, (uint8_t[]){1, 2, 3, 4}, 4);
  put8(&w, 1);
  put(&w, (uint8_t[]){9, 8, 7, 6}, 4);
  put8(&w, has_sq);
  if (has_sq) {
    putf(&w, 1);
    putf(&w, 0);
    putf(&w, 0);
    putf(&w, 1);
  }
  put16(&w, ncalls);
  return w;
}
static void plain_call(W *w, int kind, int nv) {
  put8(w, 0);
  put8(w, kind);
  put8(w, nv);
  for (int k = 0; k < nv; k++) {
    put16(w, k);
    put16(w, -k);
  }
  if (kind == POSE_DIGIT)
    for (int k = 0; k < nv; k++) {
      put16(w, 65535);
      put16(w, 0);
    }
}
static void square_call(W *w) {
  put8(w, 0);
  put8(w, 3); // WIRE_SQUARE
  put16(w, 16);
  put16(w, -16);
}

// ---- tests

static void test_round_trip(void) {
  sample_pose(&g_a);
  int len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(len > 0);
  CHECK(pose_decode(g_buf, len, &g_b));
  CHECK(g_b.valid);
  CHECK(same_pose(&g_a, &g_b));
  // the coat squares travel as their corner only
  CHECK(len < 400);
  CHECK_EQ_INT(g_b.call[1].kind, POSE_COAT);
  CHECK_EQ_INT(g_b.call[13].kind, POSE_DIGIT);

  // a pose of nothing, and one with no squares
  memset(&g_a, 0, sizeof g_a);
  g_a.progress = -1.5f;
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b) && same_pose(&g_a, &g_b));
  int f = add_call(&g_a, POSE_PLAIN, (Rgba){1, 2, 3, 4}, 3);
  g_a.xy[f + 2][0] = q16(5);
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b) && same_pose(&g_a, &g_b));

  // more than 64 colours: the extra ones are sent as the last of the palette
  memset(&g_a, 0, sizeof g_a);
  for (int i = 0; i < 70; i++) add_call(&g_a, POSE_PLAIN, (Rgba){(uint8_t)i, 0, 0, 255}, 3);
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b));
  CHECK_EQ_INT(g_b.ncalls, 70);
  CHECK_EQ_INT(g_b.call[63].col.r, 63);
  CHECK_EQ_INT(g_b.call[69].col.r, 63);

  // positions beyond the 1/16 grid's range are clamped, not wrapped
  memset(&g_a, 0, sizeof g_a);
  f = add_call(&g_a, POSE_PLAIN, (Rgba){0, 0, 0, 0}, 3);
  g_a.xy[f][0] = 1e9f;
  g_a.xy[f][1] = -1e9f;
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b));
  CHECK(g_b.xy[0][0] == 32767.0f / 16 && g_b.xy[0][1] == -2048.0f);
}

static void test_short_buffers(void) {
  sample_pose(&g_a);
  int len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  // encoding into too little room fails cleanly; exactly enough works
  static uint8_t small[16384];
  int bad = 0;
  for (int cap = 0; cap < len; cap++) bad += pose_encode(&g_a, small, cap) != -1;
  CHECK_EQ_INT(bad, 0);
  CHECK_EQ_INT(pose_encode(&g_a, small, len), len);
  // every truncation of a good packet is refused (copied, so ASan sees overreads)
  bad = 0;
  for (int n = 0; n < len; n++) {
    uint8_t *cut = malloc((size_t)(n ? n : 1));
    memcpy(cut, g_buf, (size_t)n);
    bad += pose_decode(cut, n, &g_b);
    CHECK(!g_b.valid);
    free(cut);
  }
  CHECK_EQ_INT(bad, 0);
}

static void test_bad_numbers(void) {
  sample_pose(&g_a);
  int len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  static uint8_t good[16384];
  memcpy(good, g_buf, (size_t)len);
  int npal = good[9];
  int sq_at = 10 + npal * 4; // has_square, then ax ay bx by
  CHECK_EQ_INT(good[sq_at], 1);
  const float bad[] = {NAN, -NAN, INFINITY, -INFINITY, 1e30f, -1e30f, 1001.0f};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    for (int field = 0; field < 5; field++) {
      memcpy(g_buf, good, (size_t)len);
      int at = field == 0 ? 1 : sq_at + 1 + 4 * (field - 1);
      memcpy(g_buf + at, &bad[i], 4);
      CHECK(!pose_decode(g_buf, len, &g_b));
    }
  }
  // progress is checked tighter than the edges
  memcpy(g_buf, good, (size_t)len);
  float p = 101.0f;
  memcpy(g_buf + 1, &p, 4);
  CHECK(!pose_decode(g_buf, len, &g_b));
  p = -100.0f;
  memcpy(g_buf + 1, &p, 4);
  CHECK(pose_decode(g_buf, len, &g_b));
}

static void test_bad_structure(void) {
  W w;
  // a plain call and a digit call: fine
  w = head(0, 2);
  plain_call(&w, POSE_PLAIN, 3);
  plain_call(&w, POSE_DIGIT, 3);
  CHECK(pose_decode(g_buf, w.n, &g_b));
  CHECK(g_b.uv[3][0] == 1.0f && g_b.uv[3][1] == 0.0f);
  // the wrong version
  g_buf[0] = 3;
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  CHECK(!pose_decode(g_buf, 0, &g_b));
  // kinds: only plain, digit and the wire's square
  for (int kind = 0; kind < 256; kind++) {
    if (kind == POSE_PLAIN || kind == POSE_DIGIT || kind == 3) continue;
    w = head(1, 1);
    plain_call(&w, kind, 3);
    CHECK(!pose_decode(g_buf, w.n, &g_b));
  }
  // a square with no square edges sent
  w = head(0, 1);
  square_call(&w);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  w = head(1, 1);
  square_call(&w);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 6 && g_b.call[0].kind == POSE_COAT);
  // vertex counts must make whole triangles
  for (int nv = 1; nv < 12; nv++) {
    w = head(0, 1);
    plain_call(&w, POSE_PLAIN, nv);
    CHECK(pose_decode(g_buf, w.n, &g_b) == (nv % 3 == 0));
  }
  // too many vertices in all: 12 x 255 fit in POSE_MAX_VERTS, 13 do not
  w = head(0, 12);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 12 * 255);
  w = head(0, 13);
  for (int i = 0; i < 13; i++) plain_call(&w, POSE_PLAIN, 255);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // squares past the vertex limit: 12 x 255 + 23 x 6 fit, one more square does not
  w = head(1, 12 + 23);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255);
  for (int i = 0; i < 23; i++) square_call(&w);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 12 * 255 + 23 * 6);
  w = head(1, 12 + 24);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255);
  for (int i = 0; i < 24; i++) square_call(&w);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // too many calls
  w = head(1, POSE_MAX_CALLS);
  for (int i = 0; i < POSE_MAX_CALLS; i++) square_call(&w);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.ncalls == POSE_MAX_CALLS);
  w = head(1, POSE_MAX_CALLS + 1);
  for (int i = 0; i < POSE_MAX_CALLS + 1; i++) square_call(&w);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // more calls promised than sent
  w = head(0, 3);
  plain_call(&w, POSE_PLAIN, 3);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // a colour beyond the palette is drawn white
  w = head(0, 1);
  plain_call(&w, POSE_PLAIN, 3);
  g_buf[w.n - 3 * 4 - 3] = 7;
  CHECK(pose_decode(g_buf, w.n, &g_b));
  CHECK(g_b.call[0].col.r == 255 && g_b.call[0].col.a == 255);
}

// Whatever pose_decode accepts must be safe to draw.
static bool pose_sane(const HorsePose *h) {
  if (h->ncalls < 0 || h->ncalls > POSE_MAX_CALLS || h->nverts < 0 || h->nverts > POSE_MAX_VERTS)
    return false;
  if (!isfinite(h->progress) || fabsf(h->progress) > 100) return false;
  for (int i = 0; i < h->ncalls; i++) {
    const PoseCall *c = &h->call[i];
    if (c->first + c->nv > h->nverts || c->kind > POSE_DIGIT) return false;
  }
  for (int v = 0; v < h->nverts; v++)
    for (int k = 0; k < 2; k++) {
      if (!isfinite(h->xy[v][k]) || fabsf(h->xy[v][k]) > 2048 + 2000) return false;
      if (!(h->uv[v][k] >= 0 && h->uv[v][k] <= 1)) return false;
    }
  return true;
}

static void fuzz_pose(void) {
  sample_pose(&g_a);
  static uint8_t good[16384];
  int glen = pose_encode(&g_a, good, (int)sizeof good);
  int n = t_fuzz_iters(), accepted = 0, insane = 0;
  for (int it = 0; it < n; it++) {
    int len;
    if (it % 2) { // a good packet, damaged
      len = glen;
      memcpy(g_buf, good, (size_t)len);
      int flips = 1 + (int)t_below(8);
      for (int k = 0; k < flips; k++) g_buf[t_below((uint32_t)len)] = (uint8_t)t_rand();
      if (t_below(4) == 0) len = (int)t_below((uint32_t)len + 1);
    } else { // noise, mostly with the right version
      len = (int)t_below(2048);
      t_fill(g_buf, (size_t)len);
      if (len && t_below(8)) g_buf[0] = 2;
    }
    uint8_t *copy = malloc((size_t)(len ? len : 1)); // exact size, for ASan
    memcpy(copy, g_buf, (size_t)len);
    if (pose_decode(copy, len, &g_b)) {
      accepted++;
      insane += !pose_sane(&g_b);
    }
    free(copy);
  }
  CHECK_EQ_INT(insane, 0);
  CHECK(accepted > 0); // the mutations reach past the header checks
}

static void test_care_parse(void) {
  const int ALL = CARE_FOOD | CARE_REST | CARE_AGE;
  CHECK_EQ_INT(race_care_parse(""), 0);
  CHECK_EQ_INT(race_care_parse("none"), 0);
  CHECK_EQ_INT(race_care_parse("0"), 0);
  CHECK_EQ_INT(race_care_parse("all"), ALL);
  CHECK_EQ_INT(race_care_parse("on"), ALL);
  CHECK_EQ_INT(race_care_parse("1"), ALL);
  CHECK_EQ_INT(race_care_parse("ALL"), ALL);
  CHECK_EQ_INT(race_care_parse("food"), CARE_FOOD);
  CHECK_EQ_INT(race_care_parse("rest"), CARE_REST);
  CHECK_EQ_INT(race_care_parse("sleep"), CARE_REST);
  CHECK_EQ_INT(race_care_parse("age"), CARE_AGE);
  CHECK_EQ_INT(race_care_parse("food,age"), CARE_FOOD | CARE_AGE);
  CHECK_EQ_INT(race_care_parse("Food Rest"), CARE_FOOD | CARE_REST);
  CHECK_EQ_INT(race_care_parse(" ,food,, rest ,"), CARE_FOOD | CARE_REST);
  CHECK_EQ_INT(race_care_parse("food,banana,age"), CARE_FOOD | CARE_AGE);
  CHECK_EQ_INT(race_care_parse("foods"), 0);
  CHECK_EQ_INT(race_care_parse("fo"), 0);
  // a long word is cut into pieces of 15 (never written past the parser's buffer)
  CHECK_EQ_INT(race_care_parse("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx,age"), CARE_AGE);
  CHECK_EQ_INT(race_care_parse("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"), 0);
  // random strings: only the three bits
  char s[64];
  int bad = 0;
  for (int it = 0; it < 2000; it++) {
    int n = (int)t_below(sizeof s);
    for (int k = 0; k < n; k++) s[k] = (char)(1 + t_below(255));
    s[n] = 0;
    bad += (race_care_parse(s) & ~ALL) != 0;
  }
  CHECK_EQ_INT(bad, 0);
}

void test_race(void) {
  test_round_trip();
  test_short_buffers();
  test_bad_numbers();
  test_bad_structure();
  test_care_parse();
  fuzz_pose();
}
