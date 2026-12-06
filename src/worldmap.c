// The world map, the wider map view and the wild animals: see worldmap.h.
#include "worldmap.h"

#include "cargo.h"
#include "font.h"
#include "game.h"
#include "genes.h"
#include "hmp.h"
#include "map.h"
#include "mp_internal.h"
#include "view.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int hmp_game_frames(uint32_t *out, uintptr_t *fp, int max); // hook.c
uintptr_t hmp_game_base(void);                               // hook.c

#define TILE 32.0f
#define VIEW_W 320.0f
#define WILD_MAX 600
#define THINGS_MAX 4096

// ---------------------------------------------------------------- the pure parts

uint32_t wm_tile_rgb(int kind, int sprite) {
  switch (kind) {
  case 6: return 0x30a2db;                                            // the sea
  case 0: return sprite == 68 || sprite == 69 ? 0x8a8a8a : 0xfdff7d;  // sand (grey round the flask)
  case 1:
  case 2: return 0xb1ff7d;                                            // grass
  case 3: return 0x26ad97;                                            // teal ground
  case 4: return 0xc142db;                                            // purple ground
  case 5: return 0x8f3636;                                            // red-brown ground
  case 7: return 0xc3c6c9;                                            // the highway
  case 8: return 0x9a5a1a;                                            // dirt roads
  case 9: return 0x5cc85a;                                            // trees
  case 14: return 0xc8c8a0;                                           // stones on sand
  case 15: return sprite == 9 ? 0x3c8cd7 : 0x6a6a6a;                  // water, dark rock
  case 17: return 0x8a8a8a;                                           // fences
  case 18: return 0x82d7ff;                                           // pale blue ground
  default: return 0xfdff7d;                                           // things on sand
  }
}

int wm_runs(const uint32_t *rgb, int w, int h, WmRun *out, int max) {
  int n = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w;) {
      int e = x + 1;
      while (e < w && rgb[y * w + e] == rgb[y * w + x]) e++;
      if (n == max) return n;
      out[n++] = (WmRun){(uint16_t)x, (uint16_t)e, (uint16_t)y, rgb[y * w + x]};
      x = e;
    }
  return n;
}

bool wm_rare(const char *kind, const char traits[][24], int ntraits, char *tag, size_t n) {
  if (n) tag[0] = 0;
  if (kind && kind[0] && strcmp(kind, "Horse")) { // not a horse at all
    snprintf(tag, n, "%s", kind);
    return true;
  }
  // a horse: a gene most horses do not have (the mild ones, which many wild horses
  // carry, do not count), or real speed
  static const char *const k_common[] = {"Short legs", "Weak legs", "Strong legs", "Small"};
  for (int i = 0; i < ntraits; i++) {
    if (!strncmp(traits[i], "Speed x", 7)) {
      if (atof(traits[i] + 7) >= 1.15) {
        snprintf(tag, n, "%s", traits[i]);
        return true;
      }
      continue;
    }
    bool common = false;
    for (size_t k = 0; k < sizeof k_common / sizeof k_common[0]; k++) common |= !strcmp(traits[i], k_common[k]);
    if (!common) {
      snprintf(tag, n, "%s", traits[i]);
      return true;
    }
  }
  return false;
}

bool wm_edge(float sx, float sy, float w, float h, float mx, float my, float *ex, float *ey) {
  *ex = sx, *ey = sy;
  if (sx >= mx && sx <= w - mx && sy >= my && sy <= h - my) return false;
  float cx = w / 2, cy = h / 2, dx = sx - cx, dy = sy - cy;
  float f = fminf(fabsf(dx) > 1e-3f ? (cx - mx) / fabsf(dx) : 1e9f, fabsf(dy) > 1e-3f ? (cy - my) / fabsf(dy) : 1e9f);
  if (f > 1) f = 1;
  *ex = cx + dx * f, *ey = cy + dy * f;
  return true;
}

// ---------------------------------------------------------------- the game's memory

#if defined(_WIN32)
// Horsey.exe (x64, the same Steam build): the game object has 16 more bytes before these
// fields, and the mouse's globals sit in another order. The build is checked by its link
// time stamp and size (game_build_known), as for the rest of the Windows offsets.
#define G_THINGS 0xb8
#define G_TILES 0x278 // then +0x280 width, +0x284 height
#define G_ZOOM 0x114
#define TILE_SIZE 0x28
#define THING_KIND 0x8
#define THING_ID 0xc
#define THING_XY 0x28
#define WILD_ANIMAL 0x80
#define WILD_VT 0x351410  // a wild animal's class (its vtable)
#define AN_KIND_AT 0x188  // the animal's kind ("Horse"), a short string kept in place
#define CLEAR_RA 0x7ebb9  // the screen clear (+7eb80) calls SDL_RenderClear...
#define MAPDRAW_RA 0x14eced // ... called first thing by the map's drawing (+14ec90)
#define MOUSE_X 0x45a0b8  // the mouse, in the game's 320 x 180 units (floats)
#define MOUSE_Y 0x45a0d8
#define RAW_X 0x45a0f8    // the mouse in window px (ints), as the game's events leave it...
#define RAW_Y 0x45a118
#define PAD_X 0x45a1a8    // ... which each frame (+aa100) become MOUSE_X, Y: px * (2 pad + 320) /
#define PAD_Y 0x45a1ac    //     the window's size - pad (the border, in the game's units, ints)
#define WIN_W 0x428068    // the window's size (ints)
#define WIN_H 0x42806c
static int g_ok = -1;

static bool wm_ok(void) {
  if (g_ok >= 0) return g_ok == 1;
  if (!hmp_game_base()) return false;
  g_ok = game_build_known();
  hmp_log(g_ok ? "worldmap: game build recognised" : "worldmap: game build not recognised: no world map");
  return g_ok == 1;
}
#elif defined(__aarch64__) && defined(__APPLE__)
#define G_THINGS 0xa8
#define G_TILES 0x268 // then +0x270 width, +0x274 height
#define G_ZOOM 0x104
#define TILE_SIZE 0x28
#define THING_KIND 0x8
#define THING_ID 0xc
#define THING_XY 0x28
#define WILD_ANIMAL 0x80
#define WILD_VT 0x110c98  // a wild animal's class (its vtable, from the image)
#define AN_KIND_AT 0x180  // the animal's kind ("Horse"), a short string kept in place
#define CLEAR_RA 0x4c544  // the screen clear (+4c514) calls SDL_RenderClear...
#define MAPDRAW_RA 0x44d60 // ... called first thing by the map's drawing (+44d24)
#define MOUSE_X 0x11fc34  // the mouse, in the game's 320 x 180 units (floats)
#define MOUSE_Y 0x11fc54
#define RAW_X 0x11fbf4    // the mouse in window px (ints), as the game's events leave it...
#define RAW_Y 0x11fc14
#define PAD_X 0x11f2fc    // ... which each frame (+14c68) become MOUSE_X, Y: px * (2 pad + 320) /
#define PAD_Y 0x11f300    //     the window's size - pad (the border, in the game's units, ints)
#define WIN_W 0x11805c    // the window's size (ints)
#define WIN_H 0x118060
static const struct {
  uint32_t off, word;
} k_check[] = {
    {0x3bd84, 0xb9427009}, // the tile lookup: ldr w9, [x0, #0x270] (the width)
    {0x3bd90, 0xb9427408}, // ... ldr w8, [x0, #0x274] (the height)
    {0x3bd9c, 0xf9413408}, // ... ldr x8, [x0, #0x268] (the tiles)
    {0x44d24, 0xd10683ff}, // the map's drawing: sub sp, sp, #0x1a0
    {0x44d5c, 0x94001dee}, // ... bl +4c514 (the clear)
    {0x44d94, 0xbd410661}, // ... ldr s1, [x19, #0x104] (the zoom, for the camera)
    {0x44f54, 0xa94aa269}, // ... ldp x9, x8, [x19, #0xa8] (the things on the map)
    {0x4c540, 0x94028b1b}, // the clear: bl SDL_RenderClear
    {0x4470c, 0xbd010660}, // the update: str s0, [x19, #0x104] (the zoom, each update)
    {0x4475c, 0x97ffea1e}, // ... then bl +3efd4: what the mouse is over on the map
    {0x3f038, 0x9130d129}, // ... which reads the mouse: add x9, x9, #0xc34
    {0x3f050, 0x9131514a}, // ... add x10, x10, #0xc54
    {0x1f400, 0x912fd108}, // a click: its x to add x8, x8, #0xbf4
    {0x14bf4, 0xb9430129}, // the frame: ldr w9, [x9, #0x300] (the border's height)
    {0x14c00, 0xbd406141}, // ... ldr s1, [x10, #0x60] (the window's height)
    {0x14c14, 0xb942fd29}, // ... ldr w9, [x9, #0x2fc] (the border's width)
    {0x14c24, 0xbd405d41}, // ... ldr s1, [x10, #0x5c] (the window's width)
    {0x14c4c, 0x912fd129}, // ... add x9, x9, #0xbf4 (the mouse, window px)
    {0x14c54, 0x9130514a}, // ... add x10, x10, #0xc14
    {0x14c5c, 0x9130d16b}, // ... add x11, x11, #0xc34 (the mouse, the game's units)
    {0x14c64, 0x9131518c}, // ... add x12, x12, #0xc54
};
static int g_ok = -1;

static bool wm_ok(void) {
  if (g_ok >= 0) return g_ok == 1;
  uintptr_t b = hmp_game_base();
  if (!b) return false;
  g_ok = 1;
  for (size_t k = 0; g_ok && k < sizeof k_check / sizeof k_check[0]; k++) {
    uint32_t w = 0;
    if (!scan_read(b + k_check[k].off, &w, 4) || w != k_check[k].word) {
      hmp_log("worldmap: game build not recognised at +%x (%08x): no world map", k_check[k].off, w);
      g_ok = 0;
    }
  }
  if (g_ok) hmp_log("worldmap: game build recognised");
  return g_ok == 1;
}
#else
// other builds: the offsets are not known there (yet)
static bool wm_ok(void) {
  static bool said;
  if (!said && hmp_game_base()) {
    said = true;
    hmp_log("worldmap: not on this game build");
  }
  return false;
}
#endif

static uint64_t rd64(uint64_t a) {
  uint64_t v = 0;
  return a && scan_read(a, &v, 8) ? v : 0;
}

__attribute__((unused)) static uint64_t game_obj(void) {
  uintptr_t b = hmp_game_base();
  return b ? rd64(b + GAME_G) : 0;
}

static bool read_xy(const char *path, float *x, float *y) {
  uint64_t a;
  float v[2];
  if (!scan_resolve(path, &a) || !scan_read(a, v, 8) || !isfinite(v[0]) || !isfinite(v[1])) return false;
  *x = v[0], *y = v[1];
  return true;
}

static bool g_shown_live; // the wider zoom is in the game's memory now (till the frame's end)
static float g_shown;

float wm_zoom_now(void) {
  if (g_shown_live) return g_shown;
#if defined(G_ZOOM)
  float z = 0;
  uint64_t g = wm_ok() ? game_obj() : 0;
  if (g && scan_read(g + G_ZOOM, &z, 4) && z > 0.05f && z <= 4) return z;
#endif
  return 1;
}

// ---------------------------------------------------------------- wild animals

static bool g_open; // the world map is open

typedef struct {
  uint64_t animal;
  float x, y;
  bool rare, beast; // beast: not a horse
  char tag[24];
} Wild;
static Wild g_wild[WILD_MAX];
static int g_nwild;
static uint64_t g_wild_frame = ~0ull;

// what each animal is, worked out once (its genes do not change)
typedef struct {
  uint64_t animal;
  bool rare, beast;
  char tag[24];
} Memo;
#define MEMO_N 1024
static Memo g_memo[MEMO_N];
static int g_nmemo;

__attribute__((unused)) static const Memo *memo_of(uint64_t a) {
  unsigned h = (unsigned)((a >> 4) * 2654435761u) % MEMO_N;
  for (int i = 0; i < MEMO_N; i++, h = (h + 1) % MEMO_N) {
    if (g_memo[h].animal == a) return &g_memo[h];
    if (!g_memo[h].animal) break;
  }
  if (g_nmemo > MEMO_N * 3 / 4) { // full: start again
    memset(g_memo, 0, sizeof g_memo);
    g_nmemo = 0;
    h = (unsigned)((a >> 4) * 2654435761u) % MEMO_N;
  }
  Memo *m = &g_memo[h];
  m->animal = a;
  g_nmemo++;
  char kind[17] = "";
#if defined(AN_KIND_AT)
  scan_read(a + AN_KIND_AT, kind, 16);
#endif
  kind[16] = 0;
  for (char *c = kind; *c; c++)
    if ((unsigned char)*c < 32 || (unsigned char)*c > 126) *c = 0;
  CargoAnimal c;
  bool hungry, tired;
  char t[CARD_GENES][24];
  int nt = genes_ready() && cargo_animal(a, &c, &hungry, &tired) ? genes_traits(c.genes, t, CARD_GENES) : 0;
  m->rare = wm_rare(kind, (const char(*)[24])t, nt, m->tag, sizeof m->tag);
  m->beast = kind[0] && strcmp(kind, "Horse");
  return m;
}

// The wild animals now (read again every few frames).
static void read_wild(void) {
  uint64_t f = hmp_frame();
  if (g_wild_frame != ~0ull && f - g_wild_frame < 4) return;
  g_wild_frame = f;
  g_nwild = 0;
#if defined(G_THINGS)
  uint64_t g = wm_ok() ? game_obj() : 0, v[2] = {0, 0};
  if (!g || !scan_read(g + G_THINGS, v, 16) || v[1] < v[0] || (v[1] - v[0]) % 8 || (v[1] - v[0]) / 8 > THINGS_MAX)
    return;
  int n = (int)((v[1] - v[0]) / 8);
  static uint64_t s_obj[THINGS_MAX];
  if (!scan_read(v[0], s_obj, (size_t)n * 8)) return;
  uintptr_t base = hmp_game_base();
  for (int i = 0; i < n && g_nwild < WILD_MAX; i++) {
    uint8_t o[0x88];
    if (!s_obj[i] || !scan_read(s_obj[i], o, sizeof o)) continue;
    uint64_t vt, an;
    int32_t kind;
    float xy[2];
    memcpy(&vt, o, 8);
    memcpy(&kind, o + THING_KIND, 4);
    memcpy(xy, o + THING_XY, 8);
    memcpy(&an, o + WILD_ANIMAL, 8);
    if (kind != 0 || vt - base != WILD_VT || !an || !isfinite(xy[0]) || !isfinite(xy[1])) continue;
    const Memo *m = memo_of(an);
    Wild *w = &g_wild[g_nwild++];
    w->animal = an;
    w->x = xy[0], w->y = xy[1];
    w->rare = m->rare;
    w->beast = m->beast;
    snprintf(w->tag, sizeof w->tag, "%s", m->tag);
  }
#endif
}

// The map view this frame: camera, output px per world px. False when not on the map.
static bool view_now(float *cx, float *cy, float *s) {
  if (!wm_ok() || !map_on_now() || game_scene() != -1 || !read_xy(PATH_CAMERA, cx, cy)) return false;
  *s = (float)g_out_w / VIEW_W * wm_zoom_now();
  return *s > 0;
}

// A wild animal's box on screen (its x, y are the top middle of what the game draws).
static void wild_box(const Wild *w, float cx, float cy, float s, float b[4]) {
  b[0] = (w->x - 15 - cx) * s, b[1] = (w->y - 4 - cy) * s;
  b[2] = (w->x + 13 - cx) * s, b[3] = (w->y + 26 - cy) * s;
}

uint64_t wm_wild_at(float px, float py, float box[4]) {
  float cx, cy, s;
  if (g_open || !view_now(&cx, &cy, &s)) return 0;
  read_wild();
  uint64_t best = 0;
  float bd = 1e30f;
  for (int i = 0; i < g_nwild; i++) {
    float b[4];
    wild_box(&g_wild[i], cx, cy, s, b);
    if (px < b[0] || px > b[2] || py < b[1] || py > b[3]) continue;
    float d = hypotf(px - (b[0] + b[2]) / 2, py - (b[1] + b[3]) / 2);
    if (d < bd) {
      bd = d;
      best = g_wild[i].animal;
      memcpy(box, b, sizeof b);
    }
  }
  return best;
}

// ---------------------------------------------------------------- the wider view

static int g_wider; // 0, 1: 1.5x, 2: 2x
#if defined(G_ZOOM)
static const float k_wider[3] = {1.0f, 1.5f, 2.0f};
static float g_base = 1, g_wrote = -1; // the game's zoom, and the one written over it
static uint64_t g_wide_frame = ~0ull;  // the last frame drawn wider
static void unmap_mouse(void);
#endif

int wm_wider(void) { return g_wider; }
void wm_set_wider(int k) { g_wider = k < 0 ? 0 : k > 2 ? 2 : k; }

void wm_on_clear(void) {
#if defined(G_ZOOM)
  unmap_mouse(); // the update is over: the drawing gets the real mouse
  if (!g_wider || !wm_ok()) return;
  uint32_t ra[3];
  int n = hmp_game_frames(ra, NULL, 3);
  if (n < 2 || ra[0] != CLEAR_RA || ra[1] != MAPDRAW_RA) return;
  uint64_t g = game_obj();
  float z = 0;
  if (!g || !scan_read(g + G_ZOOM, &z, 4) || !(z > 0.05f && z <= 4)) return;
  float base = g_shown_live && z == g_wrote ? g_base : z; // (cleared twice in a frame: already wider)
  // full width on the ground (the game's zoom 1), none high in the balloon (0.25, the
  // game's own widest), in between as it climbs or comes down
  float t = fminf(fmaxf((base - 0.25f) / 0.75f, 0), 1);
  float nz = base / (1 + (k_wider[g_wider] - 1) * t);
  int32_t bits;
  memcpy(&bits, &nz, 4);
  if (scan_write_i32(g + G_ZOOM, bits))
    g_base = base, g_wrote = nz, g_shown = nz, g_shown_live = true, g_wide_frame = hmp_frame();
#endif
}

// The game works out what the mouse points at on the map (the animal to lasso, where to
// throw it, where to drive) as mouse / zoom + camera, with its own zoom (+4470c) and the
// camera of the last drawing (+0xfc, the wider one). Each frame it first turns the
// mouse's window px (from its events) into its units (+14c68). So in a wider view, once
// it has read its events, the window px are scaled for it to point where the player
// points (by game zoom / wider zoom, from the top-left corner, as the camera is), and the
// real mouse is put back as the frame is drawn: the drawing shows the cursor and the
// tool bar from it. Not over the game's buttons (the tool bar, the balloon's, the menu).
#if defined(G_ZOOM)
static bool g_mapped;
static int32_t g_real[2], g_put[2]; // window px
static float g_conv[4];             // px to the game's units: x * [0] - [1], y * [2] - [3]
static unsigned g_nmapped;          // for mp wild

static bool over_buttons(float x, float y) {
  return x < 21 || (x < 41 && y < 18) || (x > 305 && y < 19) || (x < 103 && y > 164);
}

static bool read_conv(uintptr_t b, float c[4]) {
  int32_t px, py, w, h;
  if (!scan_read(b + PAD_X, &px, 4) || !scan_read(b + PAD_Y, &py, 4) || !scan_read(b + WIN_W, &w, 4) ||
      !scan_read(b + WIN_H, &h, 4) || w <= 0 || h <= 0 || px < 0 || py < 0 || px > 4000 || py > 4000)
    return false;
  c[0] = (2.0f * px + 320) / w, c[1] = (float)px, c[2] = (2.0f * py + 180) / h, c[3] = (float)py;
  return true;
}

static void put_f(uintptr_t a, float v) {
  int32_t bits;
  memcpy(&bits, &v, 4);
  scan_write_i32(a, bits);
}

static void unmap_mouse(void) {
  if (!g_mapped) return;
  g_mapped = false;
  uintptr_t b = hmp_game_base();
  int32_t now[2] = {0, 0};
  if (!b || !scan_read(b + RAW_X, &now[0], 4) || !scan_read(b + RAW_Y, &now[1], 4)) return;
  // the window px back, if no event has set its own since
  if (now[0] == g_put[0]) scan_write_i32(b + RAW_X, g_real[0]), now[0] = g_real[0];
  if (now[1] == g_put[1]) scan_write_i32(b + RAW_Y, g_real[1]), now[1] = g_real[1];
  // and the game's units as they would have been
  put_f(b + MOUSE_X, now[0] * g_conv[0] - g_conv[1]);
  put_f(b + MOUSE_Y, now[1] * g_conv[2] - g_conv[3]);
}
#endif

void wm_events_done(void) {
#if defined(G_ZOOM)
  if (g_mapped || !g_wider || g_wide_frame == ~0ull || hmp_frame() - g_wide_frame > 1 || !wm_ok()) return;
  if (!(g_wrote > 0) || g_base / g_wrote < 1.001f) return;
  uintptr_t b = hmp_game_base();
  int32_t r[2];
  float c[4];
  if (!b || !scan_read(b + RAW_X, &r[0], 4) || !scan_read(b + RAW_Y, &r[1], 4) || !read_conv(b, c)) return;
  float mx = r[0] * c[0] - c[1], my = r[1] * c[2] - c[3]; // the game's units
  if (over_buttons(mx, my) || mx > 320 || my > 180) return;
  float f = g_base / g_wrote;
  memcpy(g_conv, c, sizeof c);
  g_real[0] = r[0], g_real[1] = r[1];
  g_put[0] = (int32_t)lroundf((mx * f + c[1]) / c[0]);
  g_put[1] = (int32_t)lroundf((my * f + c[3]) / c[2]);
  scan_write_i32(b + RAW_X, g_put[0]);
  scan_write_i32(b + RAW_Y, g_put[1]);
  g_mapped = true;
  g_nmapped++;
#endif
}

// The game's own zoom back once the frame is drawn: its update must find it as it left
// it (the balloon only goes up or comes down when the zoom is exactly its own).
void wm_frame_end(void) {
#if defined(G_ZOOM)
  if (!g_shown_live) return;
  g_shown_live = false;
  uint64_t g = game_obj();
  float z = 0;
  int32_t bits;
  memcpy(&bits, &g_base, 4);
  if (g && scan_read(g + G_ZOOM, &z, 4) && z == g_wrote) scan_write_i32(g + G_ZOOM, bits);
#endif
}

// ---------------------------------------------------------------- the world map

bool g_wild_radar = true; // Options
static WmRun *g_runs;
static int g_nruns, g_tw, g_th;
static float g_bz = 1, g_bx, g_by; // the world map's zoom, and its centre (world px)
static bool g_lclick, g_rclick;
static float g_wclick_x, g_wclick_y; // output px
static bool g_wdown, g_wdrag;        // left-drag pan when zoomed in
static float g_wdown_x, g_wdown_y, g_wlast_x, g_wlast_y;
static bool g_way;
static float g_way_x, g_way_y;

bool wm_open(void) { return g_open; }
bool wm_available(void) { return wm_ok(); }

// The tiles, as runs of one colour (once per opening: the land does not change).
static bool read_tiles(void) {
#if defined(G_TILES)
  uint64_t g = game_obj();
  struct {
    uint64_t p;
    int32_t w, h;
  } t = {0, 0, 0};
  if (!g || !scan_read(g + G_TILES, &t, sizeof t) || !t.p || t.w <= 0 || t.h <= 0 || t.w > 2000 || t.h > 2000)
    return false;
  size_t row = (size_t)t.w * TILE_SIZE;
  uint8_t *buf = malloc(row);
  uint32_t *rgb = malloc((size_t)t.w * (size_t)t.h * 4);
  WmRun *runs = malloc((size_t)t.w * (size_t)t.h * sizeof *runs);
  bool ok = buf && rgb && runs;
  for (int y = 0; ok && y < t.h; y++) {
    ok = scan_read(t.p + (uint64_t)y * row, buf, row);
    for (int x = 0; ok && x < t.w; x++) {
      int32_t kind, sprite;
      memcpy(&kind, buf + (size_t)x * TILE_SIZE, 4);
      memcpy(&sprite, buf + (size_t)x * TILE_SIZE + 8, 4);
      rgb[y * t.w + x] = wm_tile_rgb(kind, sprite);
    }
  }
  if (ok) {
    free(g_runs);
    g_runs = runs;
    runs = NULL;
    g_nruns = wm_runs(rgb, t.w, t.h, g_runs, t.w * t.h);
    g_tw = t.w, g_th = t.h;
    hmp_log("worldmap: %dx%d tiles, %d runs", t.w, t.h, g_nruns);
  }
  free(buf);
  free(rgb);
  free(runs);
  return ok;
#else
  return false;
#endif
}

static void open_map(bool on) {
  if (on == g_open) return;
  if (on && !read_tiles()) {
    note("the world map is not known in this game build");
    return;
  }
  g_open = on;
  g_bz = 1;
  g_lclick = g_rclick = false;
  g_wdown = g_wdrag = false;
  if (!on) return;
  // what is out there, for the log
  g_wild_frame = ~0ull;
  read_wild();
  char tags[16][24], line[400];
  int count[16], nt = 0, rare = 0, k = 0;
  for (int i = 0; i < g_nwild; i++) {
    if (!g_wild[i].rare) continue;
    rare++;
    int j = 0;
    while (j < nt && strcmp(tags[j], g_wild[i].tag)) j++;
    if (j == nt && nt < 16) snprintf(tags[nt], 24, "%s", g_wild[i].tag), count[nt++] = 0;
    if (j < nt) count[j]++;
  }
  for (int j = 0; j < nt && k < 300; j++) k += snprintf(line + k, sizeof line - (size_t)k, " %s x%d", tags[j], count[j]);
  line[k] = 0;
  hmp_log("worldmap: open; %d wild animals, %d rare:%s", g_nwild, rare, line);
}

void wm_toggle(void) {
  if (!g_view_on && wm_ok()) open_map(!g_open);
}

bool wm_key(const SDL_Event *e) {
  if (e->type != SDL_EVENT_KEY_DOWN && e->type != SDL_EVENT_KEY_UP) return false;
  bool m = e->key.key == 'm', esc = e->key.scancode == 41;
  if (!(m || (esc && g_open)) || g_view_on || !wm_ok()) return false;
  if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) open_map(m ? !g_open : false);
  return true;
}

static bool view_wheel(float dy);
typedef struct {
  float x, y, w, h; // the map's square, UI units
  float per;        // UI units per world px
  float ox, oy;     // world px at the square's top-left
} Frame;
static Frame frame_now(void);

bool wm_mouse(const SDL_Event *e, float px, float py) {
  if (!g_open) return false;
  if (e->type == SDL_EVENT_MOUSE_MOTION) {
    if (g_wdown && g_bz > 1) {
      if (!g_wdrag && hypotf(px - g_wdown_x, py - g_wdown_y) > 4.0f) g_wdrag = true;
      if (g_wdrag) {
        Frame f = frame_now();
        float k = ui_scale();
        if (k > 0 && f.per > 0) {
          g_bx -= (px - g_wlast_x) / (k * f.per);
          g_by -= (py - g_wlast_y) / (k * f.per);
        }
      }
      g_wlast_x = px;
      g_wlast_y = py;
    }
    return false;
  }
  if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
    if (e->button.button == SDL_BUTTON_LEFT) {
      Frame f = frame_now();
      float k = ui_scale();
      bool in_map = k > 0 && px / k >= f.x && px / k < f.x + f.w && py / k >= f.y && py / k < f.y + f.h;
      if (g_bz > 1 && in_map) {
        g_wdown = true;
        g_wdrag = false;
        g_wdown_x = g_wlast_x = px;
        g_wdown_y = g_wlast_y = py;
      } else {
        g_wdown = g_wdrag = false;
        g_lclick = true;
        g_wclick_x = px, g_wclick_y = py;
      }
    }
    if (e->button.button == SDL_BUTTON_RIGHT) {
      g_rclick = true;
      g_wclick_x = px, g_wclick_y = py;
    }
  } else if (e->type == SDL_EVENT_MOUSE_BUTTON_UP && e->button.button == SDL_BUTTON_LEFT && g_wdown) {
    if (!g_wdrag) {
      g_lclick = true;
      g_wclick_x = px, g_wclick_y = py;
    }
    g_wdown = g_wdrag = false;
  }
  return true; // the game under it sees no clicks
}

// The world map's square on screen (UI units) and its world px per UI unit.
static void map_rect(float *x, float *y, float *w, float *h) {
  float W = ui_width(), H = ui_height(), top = 22, bottom = 16;
  float aw = W - 24, ah = H - top - bottom - 12;
  float ar = (float)g_tw / (float)g_th;
  *w = fminf(aw, ah * ar), *h = *w / ar;
  *x = (W - *w) / 2, *y = top + 6 + (ah - *h) / 2;
}

// world px -> UI units on the world map

static Frame frame_now(void) {
  Frame f;
  map_rect(&f.x, &f.y, &f.w, &f.h);
  float ww = (float)g_tw * TILE, wh = (float)g_th * TILE;
  f.per = f.w / ww * g_bz;
  if (g_bz <= 1) {
    f.ox = f.oy = 0;
  } else {
    float vw = f.w / f.per, vh = f.h / f.per;
    if (g_bx < vw / 2) g_bx = vw / 2;
    if (g_bx > ww - vw / 2) g_bx = ww - vw / 2;
    if (g_by < vh / 2) g_by = vh / 2;
    if (g_by > wh - vh / 2) g_by = wh - vh / 2;
    f.ox = g_bx - vw / 2, f.oy = g_by - vh / 2;
  }
  return f;
}
static float fx(const Frame *f, float wx) { return f->x + (wx - f->ox) * f->per; }
static float fy(const Frame *f, float wy) { return f->y + (wy - f->oy) * f->per; }

bool wm_wheel(float dy) {
  if (!g_open) return view_wheel(dy);
  // zoom the world map in and out, keeping the point under the mouse where it is
  Frame f = frame_now();
  float k = ui_scale(), ux = g_mouse_x / k, uy = g_mouse_y / k;
  float wx = f.ox + (ux - f.x) / f.per, wy = f.oy + (uy - f.y) / f.per;
  float nz = dy > 0 ? fminf(g_bz * 2, 8) : fmaxf(g_bz / 2, 1);
  if (nz != g_bz) {
    float np = f.per / g_bz * nz;
    g_bz = nz;
    g_bx = wx - (ux - (f.x + f.w / 2)) / np;
    g_by = wy - (uy - (f.y + f.h / 2)) / np;
  }
  return true;
}

// The wheel over the map view: how wide it is.
static bool view_wheel(float dy) {
  float cx, cy, s;
  if (!view_now(&cx, &cy, &s) || !dy) return false;
  int k = g_wider + (dy < 0 ? 1 : -1);
  if (k < 0 || k > 2) return true;
  g_wider = k; // (mp.cfg keeps it)
  return true;
}

static void draw_land(SDL_Renderer *r, const Frame *f) {
  enum { Q = 1024 };
  static float xy[Q * 8];
  static SDL_FColor col[Q * 4];
  static int idx[Q * 6];
  float k = ui_scale();
  SDL_Rect clip = {(int)lrintf(f->x * k), (int)lrintf(f->y * k), (int)lrintf(f->w * k), (int)lrintf(f->h * k)};
  SDL_SetRenderClipRect(r, &clip);
  int q = 0;
  float t = TILE * f->per * k; // output px per tile
  for (int i = 0; i <= g_nruns; i++) {
    if (q == Q || (i == g_nruns && q)) {
      SDL_RenderGeometryRaw(r, NULL, xy, 8, col, (int)sizeof(SDL_FColor), NULL, 0, q * 4, idx, q * 6, 4);
      q = 0;
    }
    if (i == g_nruns) break;
    const WmRun *u = &g_runs[i];
    float x0 = fx(f, (float)u->x0 * TILE) * k, x1 = x0 + (float)(u->x1 - u->x0) * t;
    float y0 = fy(f, (float)u->y * TILE) * k, y1 = y0 + t;
    if (x1 < (float)clip.x || x0 > (float)(clip.x + clip.w) || y1 < (float)clip.y || y0 > (float)(clip.y + clip.h))
      continue;
    float *p = &xy[q * 8];
    p[0] = x0, p[1] = y0, p[2] = x1, p[3] = y0, p[4] = x1, p[5] = y1, p[6] = x0, p[7] = y1;
    SDL_FColor c = {(float)(u->rgb >> 16 & 255) / 255.0f, (float)(u->rgb >> 8 & 255) / 255.0f,
                    (float)(u->rgb & 255) / 255.0f, 1};
    for (int v = 0; v < 4; v++) col[q * 4 + v] = c;
    int *d = &idx[q * 6];
    d[0] = q * 4, d[1] = q * 4 + 1, d[2] = q * 4 + 2, d[3] = q * 4, d[4] = q * 4 + 2, d[5] = q * 4 + 3;
    q++;
  }
  SDL_SetRenderClipRect(r, NULL);
}

static void flag(float x, float y, float s, Rgba c) {
  ui_rect(x - 0.5f * s, y - 9 * s, 1.2f * s, 9 * s, rgb(60, 40, 20)); // the pole, standing on (x, y)
  ui_rect(x + 0.5f * s, y - 9 * s, 5 * s, 3.5f * s, c);
}

static void wm_set_zoom(float nz, const Frame *f) {
  nz = fmaxf(1.0f, fminf(8.0f, nz));
  if (nz == g_bz) return;
  if (g_bz <= 1) {
    g_bx = (float)g_tw * TILE * 0.5f;
    g_by = (float)g_th * TILE * 0.5f;
  } else {
    g_bx = f->ox + (f->w * 0.5f) / f->per;
    g_by = f->oy + (f->h * 0.5f) / f->per;
  }
  g_bz = nz;
}

static void draw_world(SDL_Renderer *r) {
  bool lclick = g_lclick, rclick = g_rclick;
  g_lclick = g_rclick = false;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, lclick, g_wclick_x, g_wclick_y);
  float W = ui_width(), H = ui_height(), k = ui_scale();
  float mx = g_mouse_x / k, my = g_mouse_y / k;
  ui_rect(0, 0, W, H, (Rgba){20, 24, 30, 215});
  Frame f = frame_now();
  float tx = 0, ty = 0;
  bool have_truck = read_xy(PATH_TRUCK_XY, &tx, &ty);
  ui_frame(f.x - 2, f.y - 2, f.w + 4, f.h + 4, 2, rgb(250, 246, 230));
  float tw_title = ui_text_shadow(f.x, 6, 10, rgb(255, 255, 255), "World map");
  if (g_bz > 1)
    tw_title += 6 + ui_text_shadow(f.x + tw_title + 6, 7, 8, rgb(255, 214, 60), "%.0fx", g_bz);
  float bx = f.x + f.w - 64;
  if (ui_button(bx, 4, 64, 14, "Close (M)", false, true)) {
    open_map(false);
    ui_end();
    return;
  }
  if (bx - 64 > f.x + tw_title + 8) {
    bx -= 20;
    if (ui_button(bx, 4, 16, 14, "+", false, g_bz < 8)) wm_set_zoom(g_bz * 2, &f);
    if (ui_hover(bx, 4, 16, 14)) ui_tooltip("Zoom in (mouse wheel).");
    bx -= 24;
    if (ui_button(bx, 4, 20, 14, "1x", g_bz <= 1, g_bz > 1)) wm_set_zoom(1, &f);
    if (ui_hover(bx, 4, 20, 14)) ui_tooltip("Show the whole world.");
    bx -= 20;
    if (ui_button(bx, 4, 16, 14, "-", false, g_bz > 1)) wm_set_zoom(g_bz / 2, &f);
    if (ui_hover(bx, 4, 16, 14)) ui_tooltip("Zoom out (mouse wheel).");
  }
  if (have_truck && bx - 32 > f.x + tw_title + 8) {
    bx -= 32;
    if (ui_button(bx, 4, 28, 14, "Me", false, true)) {
      if (g_bz < 2) g_bz = 2;
      g_bx = tx, g_by = ty;
      f = frame_now();
    }
    if (ui_hover(bx, 4, 28, 14)) ui_tooltip("Center the map on your truck.");
  }
  if (g_way && bx - 62 > f.x + tw_title + 8) {
    bx -= 62;
    if (ui_button(bx, 4, 58, 14, "Clear flag", false, true)) g_way = false;
    if (ui_hover(bx, 4, 58, 14)) ui_tooltip("Remove the waypoint flag.");
  }
  f = frame_now();
  draw_land(r, &f);
  bool inside = mx >= f.x && mx < f.x + f.w && my >= f.y && my < f.y + f.h;
  ui_clip(f.x, f.y, f.w, f.h);
  float dot = fmaxf(1.5f, fminf(4, 2 * g_bz));
  // wild animals: the rare ones bright
  read_wild();
  for (int i = 0; i < g_nwild; i++) {
    const Wild *w = &g_wild[i];
    if (!w->rare && g_bz < 2) continue;
    float x = fx(&f, w->x), y = fy(&f, w->y), d = w->rare ? dot : dot * 0.6f;
    ui_rect(x - d / 2, y - d / 2, d, d, w->rare ? (g_wild_radar ? rgb(255, 196, 0) : rgb(150, 110, 60)) : rgb(150, 110, 60));
  }
  // the places, and the one under the mouse
  int hot = -1;
  float hot_d = 8;
  float lab[40][4];
  int nlab = 0;
  for (int id = 0; id < 40; id++) {
    float wx, wy;
    char nm[28];
    if (!game_scene_xy(id, &wx, &wy) || !game_scene_name(id, nm, sizeof nm)) continue;
    float x = fx(&f, wx), y = fy(&f, wy), s = 3 + g_bz * 0.5f;
    ui_rect(x - s / 2 - 1, y - s / 2 - 1, s + 2, s + 2, rgb(255, 255, 255));
    ui_rect(x - s / 2, y - s / 2, s, s, rgb(110, 60, 30));
    float d = inside ? hypotf(mx - x, my - y) : 1e9f;
    if (d < hot_d) hot_d = d, hot = id;
  }
  // names where they fit, nearest the top first
  for (int id = 0; id < 40; id++) {
    float wx, wy;
    char nm[28];
    if (!game_scene_xy(id, &wx, &wy) || !game_scene_name(id, nm, sizeof nm)) continue;
    float x = fx(&f, wx), y = fy(&f, wy), tw = ui_text_w(7, nm);
    if (x < f.x || x > f.x + f.w || y < f.y || y > f.y + f.h) continue; // out of view
    float ly = y + 12 > f.y + f.h ? y - 13 : y + 3; // under it, or over it at the bottom edge
    if (x - tw / 2 < f.x) x = f.x + tw / 2 + 1;
    if (x + tw / 2 > f.x + f.w) x = f.x + f.w - tw / 2 - 1;
    float b[4] = {x - tw / 2 - 1, ly, x + tw / 2 + 1, ly + 9};
    bool clash = false;
    for (int j = 0; j < nlab && !clash; j++)
      clash = b[0] < lab[j][2] && b[2] > lab[j][0] && b[1] < lab[j][3] && b[3] > lab[j][1];
    if (clash || id == hot) continue;
    memcpy(lab[nlab++], b, sizeof b);
    ui_text_shadow(b[0] + 1, ly + 1, 7, rgb(255, 255, 255), "%s", nm);
  }
  // the waypoint, the others' trucks, mine
  if (g_way) flag(fx(&f, g_way_x), fy(&f, g_way_y), 1.0f, rgb(230, 40, 60));
  MapOther o[8];
  int no = map_others(o, 8);
  int hot_o = -1;
  float hot_od = 7;
  for (int i = 0; i < no; i++) {
    float x = fx(&f, o[i].x), y = fy(&f, o[i].y);
    ui_rect(x - 3, y - 3, 6, 6, rgb(255, 255, 255));
    ui_rect(x - 2, y - 2, 4, 4, o[i].col);
    ui_text_shadow(x + 5, y - 4, 7, o[i].col, "%s", o[i].name);
    float d = inside && hot < 0 ? hypotf(mx - x, my - y) : 1e9f;
    if (d < hot_od) hot_od = d, hot_o = i;
  }
  if (have_truck) {
    float x = fx(&f, tx), y = fy(&f, ty);
    ui_rect(x - 4, y - 4, 8, 8, rgb(255, 255, 255));
    ui_rect(x - 3, y - 3, 6, 6, rgb(220, 30, 40));
    ui_text_shadow(x + 6, y - 4, 7, rgb(255, 255, 255), "You");
  }
  // compact legend at the bottom-left inside the frame
  if (f.w >= 170) {
    float lw = 112 + (no ? 42 : 0) + (g_way ? 32 : 0);
    float lx = f.x + 4, ly = f.y + f.h - 13;
    ui_rect(lx, ly, lw, 10, (Rgba){20, 24, 30, 180});
    lx += 4;
    ui_rect(lx, ly + 2.5f, 5, 5, rgb(255, 255, 255));
    ui_rect(lx + 1, ly + 3.5f, 3, 3, rgb(110, 60, 30));
    lx += 7 + ui_text(lx + 7, ly + 1.5f, 7, rgb(235, 235, 235), "Place") + 6;
    ui_rect(lx, ly + 3, 4, 4, rgb(255, 196, 0));
    lx += 6 + ui_text(lx + 6, ly + 1.5f, 7, rgb(235, 235, 235), "Rare") + 6;
    ui_rect(lx, ly + 2.5f, 5, 5, rgb(255, 255, 255));
    ui_rect(lx + 1, ly + 3.5f, 3, 3, rgb(220, 30, 40));
    lx += 7 + ui_text(lx + 7, ly + 1.5f, 7, rgb(235, 235, 235), "You") + 6;
    if (no) {
      ui_rect(lx, ly + 2.5f, 5, 5, rgb(255, 255, 255));
      ui_rect(lx + 1, ly + 3.5f, 3, 3, o[0].col);
      lx += 7 + ui_text(lx + 7, ly + 1.5f, 7, rgb(235, 235, 235), "Friend") + 6;
    }
    if (g_way) {
      ui_rect(lx, ly + 2, 1, 6, rgb(220, 210, 190));
      ui_rect(lx + 1, ly + 2, 4, 3, rgb(230, 40, 60));
      ui_text(lx + 7, ly + 1.5f, 7, rgb(235, 235, 235), "Flag");
    }
  }
  ui_unclip();
  // what the mouse is over, and the clicks
  int here = game_scene();
  int hot_w = -1;
  char hint[140] = "";
  if (hot >= 0) {
    float wx, wy;
    char nm[28];
    game_scene_xy(hot, &wx, &wy);
    game_scene_name(hot, nm, sizeof nm);
    float x = fx(&f, wx), y = fy(&f, wy);
    ui_frame(x - 5, y - 5, 10, 10, 1, rgb(255, 210, 0));
    float tw = ui_text_w(8, nm);
    ui_rect(x - tw / 2 - 3, y + 6, tw + 6, 11, (Rgba){30, 30, 30, 220});
    ui_text(x - tw / 2, y + 7, 8, rgb(255, 210, 0), "%s", nm);
    snprintf(hint, sizeof hint, here == -1 ? "Click: go into %s.  Right-click: a waypoint there." : "Right-click: a waypoint at %s (fast travel works from the map).", nm);
    if (lclick && inside) {
      if (here != -1) {
        note("fast travel works from the map: leave this place first");
      } else if (game_enter_scene(hot)) {
        hmp_log("worldmap: went into %s", nm);
        open_map(false);
      } else {
        note("could not go there");
      }
    }
  } else if (hot_o >= 0) {
    float x = fx(&f, o[hot_o].x), y = fy(&f, o[hot_o].y);
    ui_frame(x - 5, y - 5, 10, 10, 1, rgb(255, 210, 0));
    snprintf(hint, sizeof hint, "%s (%s).  Right-click: a waypoint there.", o[hot_o].name,
             o[hot_o].on_map ? "driving" : "in a place");
  } else if (inside) {
    // closest wild animal under the mouse (generous 7-unit radius)
    float hot_wd = 7;
    for (int i = 0; i < g_nwild; i++) {
      const Wild *w = &g_wild[i];
      if (!w->rare && g_bz < 2) continue;
      float d = hypotf(fx(&f, w->x) - mx, fy(&f, w->y) - my);
      if (d < hot_wd) hot_wd = d, hot_w = i;
    }
    if (hot_w >= 0) {
      const Wild *w = &g_wild[hot_w];
      float x = fx(&f, w->x), y = fy(&f, w->y);
      ui_frame(x - 4, y - 4, 8, 8, 1, rgb(255, 214, 60));
      if (w->beast) snprintf(hint, sizeof hint, "A wild %s.  Right-click: a waypoint there.", w->tag);
      else if (w->rare) snprintf(hint, sizeof hint, "A wild horse: %s.  Right-click: a waypoint there.", w->tag);
      else snprintf(hint, sizeof hint, "A wild horse.  Right-click: a waypoint there.");
    }
    if (!hint[0])
      snprintf(hint, sizeof hint,
               g_bz > 1 ? "Drag to pan.  Right-click: a waypoint here.  The wheel zooms."
                        : "Right-click: a waypoint here.  The wheel zooms.");
  }
  if (rclick && inside) {
    float wx = f.ox + (g_wclick_x / k - f.x) / f.per, wy = f.oy + (g_wclick_y / k - f.y) / f.per;
    if (hot >= 0) game_scene_xy(hot, &wx, &wy);
    else if (hot_o >= 0) wx = o[hot_o].x, wy = o[hot_o].y;
    else if (hot_w >= 0) wx = g_wild[hot_w].x, wy = g_wild[hot_w].y;
    if (g_way && hypotf(wx - g_way_x, wy - g_way_y) * f.per < 6) {
      g_way = false; // right-click on it again: gone
    } else {
      g_way = true;
      g_way_x = wx, g_way_y = wy;
    }
  }
  ui_text_fit(f.x, f.y + f.h + 5, 8, rgb(235, 235, 235), f.w, "%s",
              hint[0] ? hint : "Click a place to go in.  Right-click: a waypoint.  The wheel zooms.  M: close.");
  ui_end();
}

// ---------------------------------------------------------------- over the map view

// the arrows drawn this frame (including map.c's player labels), so the next keeps clear
static float g_pills[16][4];
static int g_npills;

static void edge_pill(float sx, float sy, float W, float H, Rgba bg, Rgba fg, const char *what, float dist) {
  float ex, ey;
  wm_edge(sx, sy, W, H, 30, 24, &ex, &ey);
  float dx = sx - W / 2, dy = sy - H / 2;
  const char *arrow = fabsf(dx) * 0.5625f >= fabsf(dy) ? (dx < 0 ? "<" : ">") : (dy < 0 ? "^" : "v");
  char t[64];
  if (*arrow == '<' || *arrow == '^') snprintf(t, sizeof t, "%s %s %.0f", arrow, what, dist);
  else snprintf(t, sizeof t, "%s %.0f %s", what, dist, arrow);
  float w = ui_text_w(8, t) + 6, x = ex - w / 2, y = ey - 4;
  if (x < 2) x = 2;
  if (x + w > W - 2) x = W - 2 - w;
  x = panel_dodge(x, y - 2, w, 12, 4);
  for (int tries = 0; tries < 12; tries++) { // a free spot: down (or up at the bottom) a line at a time
    bool clash = false;
    for (int j = 0; j < g_npills && !clash; j++)
      clash = x < g_pills[j][2] && x + w > g_pills[j][0] && y - 2 < g_pills[j][3] && y + 10 > g_pills[j][1];
    if (!clash) break;
    y += y > H / 2 ? -12 : 12;
  }
  if (g_npills < 16) g_pills[g_npills][0] = x, g_pills[g_npills][1] = y - 2, g_pills[g_npills][2] = x + w,
                     g_pills[g_npills++][3] = y + 10;
  ui_pill(x, y, bg, fg, "%s", t);
}

static void draw_over_map(SDL_Renderer *r) {
  float cx, cy, s;
  if (!view_now(&cx, &cy, &s)) return;
  float tx = 0, ty = 0;
  bool truck = read_xy(PATH_TRUCK_XY, &tx, &ty);
  if (g_way && truck && hypotf(tx - g_way_x, ty - g_way_y) < 1.5f * TILE) {
    g_way = false;
    note("you are at the waypoint");
  }
  if (!g_way && !g_wild_radar) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, false, 0, 0);
  float k = ui_scale(), W = ui_width(), H = ui_height(), u = s / k; // UI units per world px
  g_npills = 0;
  SDL_FRect mbox[8];
  int nm = map_edge_boxes(mbox, 8);
  for (int i = 0; i < nm && g_npills < 16; i++) {
    g_pills[g_npills][0] = mbox[i].x / k;
    g_pills[g_npills][1] = mbox[i].y / k;
    g_pills[g_npills][2] = (mbox[i].x + mbox[i].w) / k;
    g_pills[g_npills][3] = (mbox[i].y + mbox[i].h) / k;
    g_npills++;
  }
  if (g_wild_radar) {
    read_wild();
    // rare ones in view: a ring and their word; near ones out of view: an arrow (the
    // nearest three, within 40 tiles)
    int near[3] = {-1, -1, -1};
    float nd[3] = {1e30f, 1e30f, 1e30f};
    float blink = 0.5f + 0.5f * sinf((float)hmp_frame() * 0.12f);
    for (int i = 0; i < g_nwild; i++) {
      const Wild *w = &g_wild[i];
      if (!w->rare) continue;
      float x = (w->x - 1 - cx) * u, y = (w->y + 11 - cy) * u;
      if (x >= 0 && x <= W && y >= 0 && y <= H) {
        float rr = 15 * u + 2 * blink;
        ui_frame(x - rr, y - rr, 2 * rr, 2 * rr, 1, (Rgba){255, 200, 0, 230});
        float tw = ui_text_w(7, w->tag);
        ui_rect(x - tw / 2 - 2, y - rr - 11, tw + 4, 10, (Rgba){30, 30, 30, 190});
        ui_text(x - tw / 2, y - rr - 10, 7, rgb(255, 214, 60), "%s", w->tag);
        continue;
      }
      float d = truck ? hypotf(w->x - tx, w->y - ty) / TILE : 1e9f;
      if (d > 40) continue;
      for (int j = 0; j < 3; j++)
        if (d < nd[j]) {
          for (int m = 2; m > j; m--) nd[m] = nd[m - 1], near[m] = near[m - 1];
          nd[j] = d, near[j] = i;
          break;
        }
    }
    for (int j = 0; j < 3; j++)
      if (near[j] >= 0) {
        const Wild *w = &g_wild[near[j]];
        edge_pill((w->x - cx) * u, (w->y - cy) * u, W, H, (Rgba){40, 34, 20, 210}, rgb(255, 214, 60), w->tag, nd[j]);
      }
  }
  if (g_way) {
    float x = (g_way_x - cx) * u, y = (g_way_y - cy) * u;
    float d = truck ? hypotf(g_way_x - tx, g_way_y - ty) / TILE : 0;
    if (x >= 0 && x <= W && y >= 0 && y <= H) flag(x, y, fmaxf(1, u * 2), rgb(230, 40, 60));
    else edge_pill(x, y, W, H, rgb(230, 40, 60), rgb(255, 255, 255), "Waypoint", d);
  }
  ui_end();
}

void wm_draw(SDL_Renderer *r) {
  if (g_view_on && g_open) open_map(false); // the race covers everything
  if (g_open) {
    draw_world(r);
    return;
  }
  if (!g_view_on) draw_over_map(r);
}

void wm_debug(void) {
  float cx, cy, sc;
  bool on = view_now(&cx, &cy, &sc);
  g_wild_frame = ~0ull;
  read_wild();
  hmp_log("worldmap: view %d cam %.0f,%.0f scale %.2f zoom %.3f mouse %.0f,%.0f; %d wild", on, cx, cy, sc,
          wm_zoom_now(), g_mouse_x, g_mouse_y, g_nwild);
#if defined(G_ZOOM)
  hmp_log("worldmap: mouse remapped %u times; last %d,%d -> %d,%d (window px)", g_nmapped, g_real[0], g_real[1],
          g_put[0], g_put[1]);
#endif
  if (!on) return;
  for (int i = 0; i < g_nwild; i++) {
    float x = (g_wild[i].x - cx) * sc, y = (g_wild[i].y - cy) * sc;
    if (x > -50 && y > -50 && x < g_out_w + 50 && y < g_out_h + 50)
      hmp_log("worldmap:   at %.0f,%.0f px (world %.0f,%.0f) %s%s", x, y, g_wild[i].x, g_wild[i].y,
              g_wild[i].rare ? "rare " : "", g_wild[i].tag);
  }
}
