// src/worldmap.c: its pure parts (the game's memory is not there in the tests: the
// stubs give no game, so everything that reads it stays off).
#include "../src/worldmap.h"

#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static void test_colours(void) {
  CHECK_EQ_INT(wm_tile_rgb(6, 9), 0x30a2db);  // sea
  CHECK_EQ_INT(wm_tile_rgb(0, 1), 0xfdff7d);  // sand
  CHECK_EQ_INT(wm_tile_rgb(0, 69), 0x8a8a8a); // the grey round the flask
  CHECK_EQ_INT(wm_tile_rgb(1, 71), wm_tile_rgb(2, 93)); // grass, with or without things on it
  CHECK(wm_tile_rgb(15, 9) != wm_tile_rgb(15, 17));     // water, rock
  CHECK_EQ_INT(wm_tile_rgb(99, 0), 0xfdff7d);           // anything new: sand
  CHECK_EQ_INT(wm_tile_rgb(-1, -1), 0xfdff7d);
}

static void test_runs(void) {
  uint32_t g[3 * 5] = {1, 1, 2, 2, 2, /**/ 3, 3, 3, 3, 3, /**/ 1, 2, 1, 2, 1};
  WmRun r[32];
  int n = wm_runs(g, 5, 3, r, 32);
  CHECK_EQ_INT(n, 2 + 1 + 5);
  CHECK(r[0].x0 == 0 && r[0].x1 == 2 && r[0].y == 0 && r[0].rgb == 1);
  CHECK(r[1].x0 == 2 && r[1].x1 == 5 && r[1].rgb == 2);
  CHECK(r[2].x0 == 0 && r[2].x1 == 5 && r[2].y == 1 && r[2].rgb == 3);
  CHECK(r[7].x0 == 4 && r[7].x1 == 5 && r[7].y == 2);
  CHECK_EQ_INT(wm_runs(g, 5, 3, r, 4), 4); // no further than max
  // random grids: the runs cover every cell once, in order, each one colour
  enum { W = 37, H = 11 };
  static uint32_t c[W * H];
  static WmRun rr[W * H];
  for (int it = 0; it < 200; it++) {
    for (int i = 0; i < W * H; i++) c[i] = t_below(it % 4 + 1);
    int m = wm_runs(c, W, H, rr, W * H);
    int cells = 0;
    bool ok = true;
    for (int i = 0; i < m; i++) {
      ok &= rr[i].x0 < rr[i].x1 && rr[i].x1 <= W && rr[i].y < H;
      for (int x = rr[i].x0; x < rr[i].x1; x++) ok &= c[rr[i].y * W + x] == rr[i].rgb;
      if (i && rr[i].y == rr[i - 1].y) ok &= rr[i].x0 == rr[i - 1].x1 && rr[i].rgb != rr[i - 1].rgb;
      cells += rr[i].x1 - rr[i].x0;
    }
    CHECK(ok);
    CHECK_EQ_INT(cells, W * H);
  }
}

static void test_rare(void) {
  char tag[24];
  const char none[1][24] = {""};
  CHECK(wm_rare("Giraffe", none, 0, tag, sizeof tag) && !strcmp(tag, "Giraffe"));
  CHECK(!wm_rare("Horse", none, 0, tag, sizeof tag) && !tag[0]);
  CHECK(!wm_rare("", none, 0, tag, sizeof tag)); // kind not known: a horse's genes decide
  const char plain[3][24] = {"Speed x1.02", "Strong legs", "Short legs"};
  CHECK(!wm_rare("Horse", plain, 3, tag, sizeof tag)); // what many wild horses have
  const char fast[2][24] = {"Speed x1.18", "Weak legs"};
  CHECK(wm_rare("Horse", fast, 2, tag, sizeof tag) && !strcmp(tag, "Speed x1.18"));
  const char odd[3][24] = {"Speed x0.90", "Small", "Two legs"};
  CHECK(wm_rare("Horse", odd, 3, tag, sizeof tag) && !strcmp(tag, "Two legs"));
  char small[5];
  CHECK(wm_rare("Alligator", none, 0, small, sizeof small) && !strcmp(small, "Alli")); // cut to fit
}

static void test_edge(void) {
  float x, y;
  CHECK(!wm_edge(100, 50, 320, 180, 10, 10, &x, &y) && x == 100 && y == 50); // on screen
  CHECK(wm_edge(1000, 90, 320, 180, 10, 10, &x, &y));                       // far right
  CHECK(fabsf(x - 310) < 0.01f && fabsf(y - 90) < 0.01f);
  CHECK(wm_edge(160, -500, 320, 180, 10, 10, &x, &y)); // straight up
  CHECK(fabsf(x - 160) < 0.01f && fabsf(y - 10) < 0.01f);
  for (int i = 0; i < 2000; i++) { // anywhere off screen: on the inset edge, towards it
    float sx = (t_unit() - 0.5f) * 4000, sy = (t_unit() - 0.5f) * 4000;
    if (!wm_edge(sx, sy, 320, 180, 10, 10, &x, &y)) {
      CHECK(sx >= 10 && sx <= 310 && sy >= 10 && sy <= 170);
      continue;
    }
    CHECK(x >= 9.99f && x <= 310.01f && y >= 9.99f && y <= 170.01f);
    CHECK(fabsf(x - 10) < 0.01f || fabsf(x - 310) < 0.01f || fabsf(y - 10) < 0.01f || fabsf(y - 170) < 0.01f);
    CHECK((sx - 160) * (x - 160) >= -0.01f && (sy - 90) * (y - 90) >= -0.01f); // the same way
  }
}

static void test_off(void) {
  // no game: nothing to show, nothing taken
  float b[4];
  CHECK(!wm_open());
  CHECK(!wm_available());
  wm_toggle();
  CHECK(!wm_open());
  CHECK_EQ_INT(wm_wild_at(10, 10, b), 0);
  CHECK(wm_zoom_now() == 1.0f);
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.type = SDL_EVENT_KEY_DOWN;
  e.key.key = 'm';
  CHECK(!wm_key(&e)); // the game keeps its M
  CHECK(!wm_wheel(-1));
  wm_on_clear();
  wm_set_wider(5);
  CHECK_EQ_INT(wm_wider(), 2);
  wm_set_wider(-3);
  CHECK_EQ_INT(wm_wider(), 0);
}

void test_worldmap(void) {
  test_colours();
  test_runs();
  test_rare();
  test_edge();
  test_off();
}
