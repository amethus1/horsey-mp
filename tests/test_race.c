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

// A spotted coat of 128 squares on one grid, as the game draws it, and a leg.
static void grid_pose(HorsePose *h) {
  memset(h, 0, sizeof *h);
  h->valid = true;
  Rgba spot = {30, 30, 30, 255}, coat = {200, 150, 60, 255};
  float ax = 2.135f, ay = -0.0012f, bx = 0.0021f, by = 2.178f, ox = -17.089f, oy = -30.525f;
  for (int j = 0; j < 8; j++)
    for (int i = 0; i < 16; i++)
      add_square(h, (i + j) % 5 == 0 ? spot : coat, ox + i * ax + j * bx, oy + i * ay + j * by, ax, ay, bx, by);
  int f = add_call(h, POSE_PLAIN, coat, 6); // two triangles sharing an edge
  float leg[6][2] = {{1, 2}, {3, 2}, {3, 8}, {1, 2}, {3, 8}, {1, 8}};
  memcpy(h->xy[f], leg, sizeof leg);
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

// Header: format 3, progress, cloth, a palette of one colour, maybe the square grid
// (edges (1, 0) and (0, 1) from 0, 0), and npts corners (k, -k), then the call count.
static W head(int has_sq, int npts, int ncalls) {
  W w = {g_buf, 0};
  put8(&w, 3);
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
    put16(&w, 0);
    put16(&w, 0);
  }
  put16(&w, npts);
  for (int k = 0; k < npts; k++) {
    put8(&w, k ? 1 : 0); // each one step on from the last
    put8(&w, k ? -1 : 0);
  }
  put16(&w, ncalls);
  return w;
}
// A call of nv corners (numbers k % npts), in colour 0.
static void plain_call(W *w, int kind, int nv, int npts) {
  put8(w, kind << 5);
  put8(w, nv);
  for (int k = 0; k < nv; k++) {
    if (npts > 256) put16(w, k % npts);
    else put8(w, k % npts);
  }
  if (kind == POSE_DIGIT)
    for (int k = 0; k < nv; k++) {
      put16(w, 65535);
      put16(w, 0);
    }
}
// Squares on the grid at (i, j), (i+1, j) ... (more after the first).
static void square_run(W *w, int i, int j, int more) {
  put8(w, 3 << 5); // WIRE_SQUARE
  put8(w, i);
  put8(w, j);
  put8(w, more);
}
static void square_call(W *w) { square_run(w, 1, -1, 0); }

// ---- tests

static void test_round_trip(void) {
  sample_pose(&g_a);
  int len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(len > 0);
  CHECK(pose_decode(g_buf, len, &g_b));
  CHECK(g_b.valid);
  CHECK(same_pose(&g_a, &g_b));
  // the coat squares travel as their corner only
  CHECK(len < 300);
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

  // a coat of squares on one grid, as the game draws it: rows go in a few bytes, and
  // every corner comes back within half a step of the 1/16 grid
  grid_pose(&g_a);
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(len > 0 && len < 300); // 128 squares (were 6 bytes each)

  // fans: an eye (one call of 16 triangles round its middle) and quads as two calls
  memset(&g_a, 0, sizeof g_a);
  f = add_call(&g_a, POSE_PLAIN, (Rgba){255, 255, 255, 255}, 48);
  for (int t = 0; t < 16; t++) {
    float a0 = (float)t * 0.3927f, a1 = (float)(t + 1) * 0.3927f;
    float tri[3][2] = {{q16(320), q16(-540)}, {q16(320 + lrintf(10 * cosf(a0))), q16(-540 + lrintf(10 * sinf(a0)))},
                       {q16(320 + lrintf(10 * cosf(a1))), q16(-540 + lrintf(10 * sinf(a1)))}};
    memcpy(g_a.xy[f + 3 * t], tri, sizeof tri);
  }
  for (int q = 0; q < 3; q++) {
    float x = q16(16 * q), quad[4][2] = {{x, 0}, {x + q16(30), 0}, {x + q16(30), q16(90)}, {x, q16(90)}};
    int t1 = add_call(&g_a, POSE_PLAIN, (Rgba){9, 9, 9, 255}, 3), t2 = add_call(&g_a, POSE_PLAIN, (Rgba){9, 9, 9, 255}, 3);
    memcpy(g_a.xy[t1], quad[0], 3 * sizeof quad[0]);
    float second[3][2] = {{quad[0][0], quad[0][1]}, {quad[2][0], quad[2][1]}, {quad[3][0], quad[3][1]}};
    memcpy(g_a.xy[t2], second, sizeof second);
  }
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b) && same_pose(&g_a, &g_b));
  CHECK(len < 140); // 54 vertices; one byte a vertex in the old form's calls alone

  // more than 32 colours: the extra ones are sent as the last of the palette
  memset(&g_a, 0, sizeof g_a);
  for (int i = 0; i < 70; i++) add_call(&g_a, POSE_PLAIN, (Rgba){(uint8_t)i, 0, 0, 255}, 3);
  len = pose_encode(&g_a, g_buf, (int)sizeof g_buf);
  CHECK(pose_decode(g_buf, len, &g_b));
  CHECK_EQ_INT(g_b.ncalls, 70);
  CHECK_EQ_INT(g_b.call[31].col.r, 31);
  CHECK_EQ_INT(g_b.call[69].col.r, 31);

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
  w = head(0, 4, 2);
  plain_call(&w, POSE_PLAIN, 3, 4);
  plain_call(&w, POSE_DIGIT, 3, 4);
  CHECK(pose_decode(g_buf, w.n, &g_b));
  CHECK(g_b.uv[3][0] == 1.0f && g_b.uv[3][1] == 0.0f);
  CHECK(g_b.xy[2][0] == 2.0f / 16 && g_b.xy[2][1] == -2.0f / 16);
  // the wrong format
  g_buf[0] = 2;
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  CHECK(!pose_decode(g_buf, 0, &g_b));
  // corner numbers past the corners sent
  w = head(0, 2, 1);
  plain_call(&w, POSE_PLAIN, 3, 3);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // more corners than a pose holds
  w = head(0, 4, 0);
  g_buf[w.n - 2 - 8 - 2] = (POSE_MAX_VERTS + 1) & 255;
  g_buf[w.n - 2 - 8 - 1] = (POSE_MAX_VERTS + 1) >> 8;
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // a corner sent whole (escape), then one step on from it
  w = head(0, 0, 0);
  w.n -= 4;
  put16(&w, 2);
  put8(&w, 0x80);
  put16(&w, 1000);
  put16(&w, -2000);
  put8(&w, 3);
  put8(&w, -3);
  put16(&w, 1);
  plain_call(&w, POSE_PLAIN, 3, 2);
  CHECK(pose_decode(g_buf, w.n, &g_b));
  CHECK(g_b.xy[0][0] == 1000.0f / 16 && g_b.xy[0][1] == -2000.0f / 16);
  CHECK(g_b.xy[1][0] == 1003.0f / 16 && g_b.xy[1][1] == -2003.0f / 16);
  // 257 corners: the numbers are two bytes
  w = head(0, 257, 1);
  plain_call(&w, POSE_PLAIN, 3, 257);
  CHECK(pose_decode(g_buf, w.n, &g_b));
  // every kind decodes; a square needs the grid
  for (int kind = 0; kind < 3; kind++) {
    w = head(0, 3, 1);
    plain_call(&w, kind, 3, 3);
    CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.call[0].kind == kind);
  }
  w = head(0, 0, 1);
  square_call(&w);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  w = head(1, 0, 1);
  square_call(&w);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 6 && g_b.call[0].kind == POSE_COAT);
  CHECK(g_b.xy[0][0] == 1.0f && g_b.xy[0][1] == -1.0f && g_b.xy[5][0] == 2.0f && g_b.xy[5][1] == 0.0f);
  // a run of squares: as many calls as it says, and no more than were promised
  w = head(1, 0, 4);
  square_run(&w, 0, 0, 3);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.ncalls == 4 && g_b.xy[18][0] == 3.0f);
  w = head(1, 0, 3);
  square_run(&w, 0, 0, 3);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // a square off the grid
  w = head(1, 0, 1);
  put8(&w, 3 << 5);
  put8(&w, 0x80);
  put16(&w, 40);
  put16(&w, -24);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.xy[0][0] == 2.5f && g_b.xy[0][1] == -1.5f);
  // vertex counts must make whole triangles
  for (int nv = 1; nv < 12; nv++) {
    w = head(0, 3, 1);
    plain_call(&w, POSE_PLAIN, nv, 3);
    CHECK(pose_decode(g_buf, w.n, &g_b) == (nv % 3 == 0));
  }
  // too many vertices in all: 12 x 255 fit in POSE_MAX_VERTS, 13 do not
  w = head(0, 3, 12);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255, 3);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 12 * 255);
  w = head(0, 3, 13);
  for (int i = 0; i < 13; i++) plain_call(&w, POSE_PLAIN, 255, 3);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // squares past the vertex limit: 12 x 255 + 23 x 6 fit, one more square does not
  w = head(1, 3, 12 + 23);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255, 3);
  square_run(&w, 0, 0, 22);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.nverts == 12 * 255 + 23 * 6);
  w = head(1, 3, 12 + 24);
  for (int i = 0; i < 12; i++) plain_call(&w, POSE_PLAIN, 255, 3);
  square_run(&w, 0, 0, 23);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // too many calls
  w = head(1, 0, POSE_MAX_CALLS);
  for (int i = 0; i < POSE_MAX_CALLS; i++) square_call(&w);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.ncalls == POSE_MAX_CALLS);
  w = head(1, 0, POSE_MAX_CALLS + 1);
  for (int i = 0; i < POSE_MAX_CALLS + 1; i++) square_call(&w);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // more calls promised than sent
  w = head(0, 3, 3);
  plain_call(&w, POSE_PLAIN, 3, 3);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // a colour beyond the palette is drawn white; more than 64 colours is refused
  w = head(0, 3, 1);
  plain_call(&w, POSE_PLAIN, 3, 3);
  g_buf[w.n - 3 - 2] = 7;
  CHECK(pose_decode(g_buf, w.n, &g_b));
  CHECK(g_b.call[0].col.r == 255 && g_b.call[0].col.a == 255);
  g_buf[9] = 33;
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  // kinds past the last
  for (int kind = 6; kind < 8; kind++) {
    w = head(0, 3, 1);
    plain_call(&w, kind, 3, 3);
    CHECK(!pose_decode(g_buf, w.n, &g_b));
  }
  // fans: a rim past the corners, more triangles than calls promised, none at all
  w = head(0, 3, 2);
  put8(&w, 5 << 5); // WIRE_FANS
  put8(&w, 2);
  put(&w, (uint8_t[]){0, 1, 2, 1}, 4);
  CHECK(pose_decode(g_buf, w.n, &g_b) && g_b.ncalls == 2 && g_b.nverts == 6);
  CHECK(g_b.xy[3][0] == 0 && g_b.xy[4][0] == 2.0f / 16 && g_b.xy[5][0] == 1.0f / 16);
  g_buf[w.n - 1] = 3;
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  w = head(0, 3, 1);
  put8(&w, 5 << 5);
  put8(&w, 2);
  put(&w, (uint8_t[]){0, 1, 2, 1}, 4);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
  w = head(0, 3, 1);
  put8(&w, 4 << 5); // WIRE_FAN
  put8(&w, 0);
  put(&w, (uint8_t[]){0, 1}, 2);
  CHECK(!pose_decode(g_buf, w.n, &g_b));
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
  static uint8_t good[2][16384];
  int glen[2];
  sample_pose(&g_a);
  glen[0] = pose_encode(&g_a, good[0], (int)sizeof good[0]);
  grid_pose(&g_a);
  glen[1] = pose_encode(&g_a, good[1], (int)sizeof good[1]);
  int n = t_fuzz_iters(), accepted = 0, insane = 0;
  for (int it = 0; it < n; it++) {
    int len;
    if (it % 2) { // a good packet, damaged
      len = glen[it % 4 / 2];
      memcpy(g_buf, good[it % 4 / 2], (size_t)len);
      int flips = 1 + (int)t_below(8);
      for (int k = 0; k < flips; k++) g_buf[t_below((uint32_t)len)] = (uint8_t)t_rand();
      if (t_below(4) == 0) len = (int)t_below((uint32_t)len + 1);
    } else { // noise, mostly with the right version
      len = (int)t_below(2048);
      t_fill(g_buf, (size_t)len);
      if (len && t_below(8)) g_buf[0] = 3;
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
