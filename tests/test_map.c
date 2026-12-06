// src/map.c: the truck codec (where my truck is on the map and how the game drew it).
// map_encode reads the truck map.c saw drawn, kept in its statics, so this file
// compiles map.c itself to reach them; nothing in map.c changes for it.
#include "../src/map.c"

#include "test.h"

#include <stdlib.h>

static uint8_t g_buf[4096];

static void make_look(Look *L, int ncalls) {
  memset(L, 0, sizeof *L);
  L->on_map = true;
  L->x = 1234.5f;
  L->y = -987.25f;
  L->ncalls = ncalls;
  for (int i = 0; i < ncalls; i++) {
    Call *c = &L->call[i];
    c->tex = 0x1122334455667788ull + (uint64_t)i;
    c->nv = (uint8_t)(3 + i % (MAX_VERTS - 2));
    c->rgba[0] = (uint8_t)(10 * i);
    c->rgba[3] = 255;
    for (int k = 0; k < c->nv; k++) {
      c->v[k][0] = -64.0f + 8.5f * (float)k;
      c->v[k][1] = 63.0f - (float)i;
      c->v[k][2] = (float)k / 6.0f;
      c->v[k][3] = 1.0f - (float)k / 2.5f;
    }
  }
}

static void reset_map(void) {
  memset(g_rem, 0, sizeof g_rem);
  memset(&g_me_last, 0, sizeof g_me_last);
  g_on_now = false;
}

static const Sample *latest(uint32_t id) {
  Remote *p = remote(id, false);
  return p && p->ring_n ? &p->ring[(p->head - 1 + RING) % RING] : NULL;
}

static bool same_look(const Look *a, const Look *b) {
  if (a->on_map != b->on_map || a->x != b->x || a->y != b->y || a->ncalls != b->ncalls) return false;
  for (int i = 0; i < a->ncalls; i++) {
    const Call *x = &a->call[i], *y = &b->call[i];
    if (x->tex != y->tex || x->nv != y->nv || memcmp(x->rgba, y->rgba, 4) ||
        memcmp(x->v, y->v, sizeof x->v[0] * x->nv))
      return false;
  }
  return true;
}

// encode my truck (as last seen) at sender time t
static int encode(const Look *L, uint32_t t) {
  g_me_last = *L;
  g_on_now = L->on_map;
  return map_encode(g_buf, (int)sizeof g_buf, t);
}

static void test_round_trip(void) {
  reset_map();
  Look L;
  CHECK_EQ_INT(map_encode(g_buf, (int)sizeof g_buf, 0), 0); // never seen on the map
  for (int n = 1; n <= MAX_CALLS; n++) {
    reset_map();
    make_look(&L, n);
    int len = encode(&L, 5000);
    int want = (int)sizeof(WireHdr);
    for (int i = 0; i < n; i++) want += (int)sizeof(WireCall) + 16 * L.call[i].nv;
    CHECK_EQ_INT(len, want);
    CHECK(map_decode(42, g_buf, len));
    const Sample *s = latest(42);
    CHECK(s && s->t == 5000 && same_look(&L, &s->look));
  }
  // off the map: the last place it was seen, marked so
  reset_map();
  make_look(&L, 2);
  g_me_last = L;
  g_on_now = false;
  int len = map_encode(g_buf, (int)sizeof g_buf, 7);
  CHECK(map_decode(9, g_buf, len));
  CHECK(latest(9) && !latest(9)->look.on_map && latest(9)->look.x == L.x);
}

static void test_short_buffers(void) {
  reset_map();
  Look L;
  make_look(&L, MAX_CALLS);
  int len = encode(&L, 100);
  int bad = 0;
  for (int cap = 0; cap < len; cap++) bad += map_encode(g_buf, cap, 100) != -1;
  CHECK_EQ_INT(bad, 0);
  len = encode(&L, 100);
  bad = 0;
  for (int n = 0; n < len; n++) {
    uint8_t *cut = malloc((size_t)(n ? n : 1));
    memcpy(cut, g_buf, (size_t)n);
    bad += map_decode(1, cut, n);
    free(cut);
  }
  CHECK_EQ_INT(bad, 0);
  CHECK(remote(1, false) == NULL || remote(1, false)->ring_n == 0);
}

// patch one float of a good packet and decode it
static bool decode_with(int call, int vert, int field, float v) {
  reset_map();
  Look L;
  make_look(&L, 2);
  int len = encode(&L, 100);
  size_t at;
  if (call < 0) {
    at = field == 0 ? offsetof(WireHdr, x) : offsetof(WireHdr, y);
  } else {
    at = sizeof(WireHdr);
    for (int i = 0; i < call; i++) at += sizeof(WireCall) + 16u * L.call[i].nv;
    at += sizeof(WireCall) + 16u * (size_t)vert + 4u * (size_t)field;
  }
  memcpy(g_buf + at, &v, 4);
  return map_decode(3, g_buf, len);
}

static void test_bad_values(void) {
  const float bad_any[] = {NAN, INFINITY, -INFINITY};
  for (size_t i = 0; i < 3; i++) {
    CHECK(!decode_with(-1, 0, 0, bad_any[i]));
    CHECK(!decode_with(-1, 0, 1, bad_any[i]));
    for (int f = 0; f < 4; f++) CHECK(!decode_with(1, 2, f, bad_any[i]));
  }
  CHECK(!decode_with(-1, 0, 0, 2e6f));
  CHECK(decode_with(-1, 0, 1, -1e6f));
  CHECK(!decode_with(0, 0, 0, 64.5f)); // dx, dy within 64 of the truck
  CHECK(decode_with(0, 0, 1, -64.0f));
  CHECK(!decode_with(0, 1, 2, 2.01f)); // u, v within 2
  CHECK(decode_with(0, 1, 3, -2.0f));

  Look L;
  make_look(&L, 2);
  for (int on = 0; on < 4; on++) { // on_map is 0 or 1
    reset_map();
    int len = encode(&L, 100);
    g_buf[offsetof(WireHdr, on_map)] = (uint8_t)on;
    CHECK(map_decode(3, g_buf, len) == (on <= 1));
  }
  // call counts: up to MAX_CALLS, and every call's bytes there
  reset_map();
  make_look(&L, MAX_CALLS);
  int len = encode(&L, 100);
  g_buf[offsetof(WireHdr, ncalls)] = MAX_CALLS + 1;
  CHECK(!map_decode(3, g_buf, len));
  g_buf[offsetof(WireHdr, ncalls)] = 255;
  CHECK(!map_decode(3, g_buf, len));
  // more calls than a truck has, with every byte for them there
  const int many[] = {MAX_CALLS + 1, 64, 255};
  for (size_t m = 0; m < sizeof many / sizeof many[0]; m++) {
    int calls = many[m], bytes = (int)sizeof(WireHdr) + calls * ((int)sizeof(WireCall) + 3 * 16);
    uint8_t *big = calloc(1, (size_t)bytes);
    big[offsetof(WireHdr, ncalls)] = (uint8_t)calls;
    for (int i = 0; i < calls; i++)
      big[sizeof(WireHdr) + (size_t)i * (sizeof(WireCall) + 48) + offsetof(WireCall, nv)] = 3;
    reset_map();
    big[offsetof(WireHdr, ncalls)] = MAX_CALLS; // the same with MAX_CALLS is fine
    CHECK(map_decode(3, big, (int)sizeof(WireHdr) + MAX_CALLS * ((int)sizeof(WireCall) + 48)));
    big[offsetof(WireHdr, ncalls)] = (uint8_t)calls;
    CHECK(!map_decode(4, big, bytes));
    free(big);
  }
  // vertex counts 3 .. MAX_VERTS
  for (int nv = 0; nv < 12; nv++) {
    reset_map();
    make_look(&L, 1);
    L.call[0].nv = (uint8_t)(nv <= MAX_VERTS ? nv : MAX_VERTS);
    len = encode(&L, 100);
    g_buf[sizeof(WireHdr) + offsetof(WireCall, nv)] = (uint8_t)nv;
    if (nv > MAX_VERTS) len = (int)sizeof g_buf; // enough bytes after it either way
    CHECK(map_decode(3, g_buf, len) == (nv >= 3 && nv <= MAX_VERTS));
  }
}

static void test_ordering(void) {
  reset_map();
  Look L;
  make_look(&L, 1);
  int len = encode(&L, 5000);
  CHECK(map_decode(7, g_buf, len));
  // a late packet is skipped (but not an error)
  len = encode(&L, 4000);
  CHECK(map_decode(7, g_buf, len));
  CHECK_EQ_INT(remote(7, false)->ring_n, 1);
  CHECK_EQ_INT(latest(7)->t, 5000);
  len = encode(&L, 6000);
  CHECK(map_decode(7, g_buf, len));
  CHECK_EQ_INT(remote(7, false)->ring_n, 2);
  // a restarted game starts its clock again: the old samples go
  len = encode(&L, 10);
  t_ticks_ns += 120000000000ull;
  CHECK(map_decode(7, g_buf, len));
  len = encode(&L, 100000);
  CHECK(map_decode(7, g_buf, len));
  len = encode(&L, 20);
  CHECK(map_decode(7, g_buf, len));
  CHECK_EQ_INT(remote(7, false)->ring_n, 1);
  CHECK_EQ_INT(latest(7)->t, 20);
  // the ring keeps the last RING samples
  for (uint32_t t = 100; t < 100 + 3 * RING; t++) {
    len = encode(&L, t);
    CHECK(map_decode(7, g_buf, len));
  }
  CHECK_EQ_INT(remote(7, false)->ring_n, RING);
  CHECK_EQ_INT(latest(7)->t, 100 + 3 * RING - 1);
  // room for MAX_REMOTE players; more are refused
  reset_map();
  len = encode(&L, 1);
  for (uint32_t id = 1; id <= MAX_REMOTE; id++) CHECK(map_decode(id, g_buf, len));
  CHECK(!map_decode(MAX_REMOTE + 1, g_buf, len));
  CHECK(map_decode(1, g_buf, len));
}

static bool look_sane(const Look *L) {
  if (L->ncalls < 0 || L->ncalls > MAX_CALLS || !isfinite(L->x) || !isfinite(L->y)) return false;
  for (int i = 0; i < L->ncalls; i++) {
    const Call *c = &L->call[i];
    if (c->nv < 3 || c->nv > MAX_VERTS) return false;
    for (int k = 0; k < c->nv; k++)
      for (int f = 0; f < 4; f++)
        if (!isfinite(c->v[k][f]) || fabsf(c->v[k][f]) > (f < 2 ? 64 : 2)) return false;
  }
  return true;
}

static void fuzz_map(void) {
  reset_map();
  Look L;
  make_look(&L, MAX_CALLS);
  static uint8_t good[4096];
  int glen = encode(&L, 1);
  memcpy(good, g_buf, (size_t)glen);
  int n = t_fuzz_iters(), accepted = 0, insane = 0;
  for (int it = 0; it < n; it++) {
    if (it % 500 == 0) memset(g_rem, 0, sizeof g_rem);
    int len;
    if (it % 2) {
      len = glen;
      memcpy(g_buf, good, (size_t)len);
      uint32_t t = (uint32_t)it;
      memcpy(g_buf, &t, 4);
      int flips = 1 + (int)t_below(4);
      for (int k = 0; k < flips; k++) g_buf[t_below((uint32_t)len)] = (uint8_t)t_rand();
      if (t_below(4) == 0) len = (int)t_below((uint32_t)len + 1);
    } else {
      len = (int)t_below(512);
      t_fill(g_buf, (size_t)len);
      if (len > 13 && t_below(2)) g_buf[12] = 0, g_buf[13] = (uint8_t)t_below(MAX_CALLS + 1);
    }
    uint8_t *copy = malloc((size_t)(len ? len : 1));
    memcpy(copy, g_buf, (size_t)len);
    accepted += map_decode(1 + t_below(MAX_REMOTE + 2), copy, len);
    free(copy);
    for (int i = 0; i < MAX_REMOTE; i++) {
      const Remote *p = &g_rem[i];
      if (!p->used) continue;
      if (p->ring_n < 0 || p->ring_n > RING || p->head < 0 || p->head >= RING || !isfinite(p->offset)) {
        insane++;
        continue;
      }
      for (int k = 0; k < p->ring_n; k++) insane += !look_sane(&p->ring[(p->head - 1 - k + 2 * RING) % RING].look);
    }
  }
  CHECK_EQ_INT(insane, 0);
  CHECK(accepted > 0);
}

// Boxes keep clear of the panel on whichever side it is not.
static void test_dodge(void) {
  // the panel on the left (10..314 of 1000): a box over it goes to its right
  CHECK(map_dodge(100, 50, 10, 314, 4, 1000) == 318);
  CHECK(map_dodge(400, 50, 10, 314, 4, 1000) == 400); // clear of it: stays
  CHECK(map_dodge(258, 50, 10, 314, 4, 1000) == 318); // just touching the gap
  // on the right (680..984): to its left
  CHECK(map_dodge(700, 50, 680, 984, 4, 1000) == 626);
  CHECK(map_dodge(600, 50, 680, 984, 4, 1000) == 600);
  // the panel in the middle, no room on its own side: the other side
  CHECK(map_dodge(300, 400, 200, 504, 6, 1000) == 510); // left of 200-6-400 is off screen
  CHECK(map_dodge(500, 400, 450, 754, 6, 1000) == 44);  // right of 760+400 is off screen
  // no room either side: kept on screen
  CHECK(map_dodge(100, 400, 300, 700, 6, 1000) == 2);
  // no panel
  CHECK(map_dodge(100, 50, 0, 0, 4, 1000) == 100);
}

void test_map(void) {
  test_dodge();
  test_round_trip();
  test_short_buffers();
  test_bad_values();
  test_ordering();
  fuzz_map();
  reset_map();
}
