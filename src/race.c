// The game's race screen, read from its own draw calls. See race.h.
//
// The game keeps frame pointers, so hmp_game_callers() tells which game function
// made each draw call. These are return addresses in Horsey Game build 27098912
// (offsets from the game's Mach-O header). race_check_build() refuses to run on a
// build where they no longer point just after a call instruction.
#include "race.h"

#include "font.h"
#include "cargo.h"
#include "game.h"
#include "genes.h"
#include "hmp.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <ctype.h>
#include <string.h>

#if defined(_WIN32)
// The Steam build for Windows (Horsey.exe, x64): return addresses from Horsey.exe's
// image base, found with the draw dumps the same way. The game's draw helpers come
// first in each chain, so the sites are the race screen's own calls. Its Win? button
// is drawn in two calls (body, then arrow tip), so it has two sites.
enum {
  S_LANE_LINE = 0xb88aa,
  S_START_LINE = 0xb8b2d,
  S_FINISH_POST = 0xb8be8, // the white finish line (the post's top is +b8c08)
  S_HORSES = 0xb8e37,
  S_LANE_NAME = 0xb911a,
  S_LANE_NAME2 = 0xb9182,
  S_WIN_BUTTON = 0xb9aac,
  S_WIN_ARROW = 0xb9aeb,
  S_PLACE_LABEL = 0xb96e4,
  S_TICKET = 0xba5a6,
  S_PRIZE = 0xba376, // the "Prize $500" box (own horse entered)
  S_BOOTH = 0xbab6a,
  S_RACE_BUTTON = 0xbb37f,
  S_CURSOR = 0xbed00,
  S_OLD_START = 0x2f4df,  // the Old Abandoned Track: its start line
  S_OLD_FINISH = 0x2f575, // its white finish line (the post's top is +2f598)
  S_OLD_HORSE = 0xfaedc,  // horses on the track or in the trailer (the Paddock's too)
  S_OLD_NAME = 0x2f7a4,
  S_OLD_BUTTON = 0xbebb4, // the screen's caller: the track's function jumps to the
                          // button code at its end, so its buttons show this frame
                          // right after S_BUTTON_BODY
  S_BUTTON_BODY = 0xee704,
  S_MAP_TILES = 0x14f05c,
  S_PADDOCK = 0x6d41e, // the Paddock screen's call of its corral fence
  S_HORSE_BODY_A = 0xe0080, // the horse function's two calls of its body function,
  S_HORSE_BODY_B = 0xe00f9, // with the horse object in rbx
  S_HORSE_COAT = 0xdf3db,
  S_HORSE_CLOTH = 0xdf68d,
  S_HORSE_DIGIT = 0xdf6f1,
  S_MAP_HORSE = 0, // test aid only (Mac)
};
#else
enum {
  S_LANE_LINE = 0x8310,    // race screen: the 4 yellow lane lines (2 triangles each)
  S_START_LINE = 0x8428,   // thick white start line
  S_FINISH_POST = 0x84ec,  // finish post
  S_HORSES = 0x8738,       // the loop that draws the 4 horses, lane 1 first
  S_LANE_NAME = 0x8a08,    // lane name labels (horse names), first line
  S_LANE_NAME2 = 0x8a88,   // second line of a long name (both in the game's UI font)
  S_WIN_BUTTON = 0x9288,   // pre-race "Win?" buttons (blue when chosen); with the
                           // player's own horse entered, one blue "Win" flag on its lane
  S_PLACE_LABEL = 0x95a8,  // "1st", "2nd", "3rd" next to the post (no label for 4th on)
  S_TICKET = 0x9b98,       // the bet ticket: on screen once a bet is chosen
  S_PRIZE = 0x9e0c,        // the "Prize $500" box: only in a race with the player's own
                           // horse (no booth, no ticket); it moves to the bottom when the
                           // race starts
  S_BOOTH = 0x9ff0,        // the betting booth, drawn only before a race starts
  S_RACE_BUTTON = 0xa570,  // the "Race!" button: drawn 1000 world units to the right
                           // while it is hidden. The same code draws the money box and
                           // the "Paddock" sign (left side), so only its bottom-right
                           // spot counts
  S_CURSOR = 0x55c14,      // the game's own mouse cursor (every screen)
  // The Old Abandoned Track (a practice track: no lane lines, no bookie). The player
  // drags their horses from the trailer onto the start, one below the other, and clicks
  // Race!; Restart (bottom left while it runs) sends them back to the trailer.
  S_OLD_START = 0x11fc8,   // its start line (also: we are on this track)
  S_OLD_FINISH = 0x1203c,  // its finish post
  S_OLD_HORSE = 0x603f4,   // its horses, on the track or in the trailer
  S_OLD_NAME = 0x12218,    // a horse's name, left of the start: only while the horse is
                           // on the track; its hooves stand 15.7 world units below the
                           // label's bottom (all the names are drawn before the horses)
  S_OLD_BUTTON = 0x12388,  // its buttons: Race!, Restart, MAP
  S_BUTTON_BODY = 0x5b69c, // a button's coloured body (green for Race! and Restart)
  S_MAP_TILES = 0x45488,   // the map's ground tiles: the player is on the map
  S_PADDOCK = 0x234bc,     // the Paddock's corral fence (also: we are in the Paddock). Its
                           // horses are drawn by the same code as the old track's
  S_HORSE_BODY_A = 0x3240c, // the horse function calling its body function, which
  S_HORSE_BODY_B = 0x32450, // keeps the horse object (the caller's x19) at fp - 8
  S_HORSE_COAT = 0x31e78,  // inside a horse: its coat, a grid of small squares (spotted
                           // horses only)
  S_HORSE_CLOTH = 0x321a0, // its saddle cloth, in the horse's colour
  S_HORSE_DIGIT = 0x321fc, // the lane number on the cloth (font texture)
  S_WIN_ARROW = S_WIN_BUTTON, // one call draws the whole button
  S_MAP_HORSE = 0x38670,      // a horse on the map (test aid only)
};
#endif

static const uint32_t k_sites[] = {S_LANE_LINE,  S_START_LINE,  S_FINISH_POST, S_HORSES,
                                   S_LANE_NAME,  S_WIN_BUTTON,  S_PLACE_LABEL, S_TICKET, S_PRIZE,
                                   S_BOOTH,      S_RACE_BUTTON, S_OLD_START,   S_OLD_FINISH,
                                   S_OLD_HORSE,  S_OLD_NAME,    S_OLD_BUTTON,  S_BUTTON_BODY,
                                   S_MAP_TILES,  S_PADDOCK,
                                   S_CURSOR,     S_HORSE_COAT,  S_HORSE_CLOTH, S_HORSE_DIGIT,
                                   S_HORSE_BODY_A, S_HORSE_BODY_B};

int hmp_game_frames(uint32_t *out, uintptr_t *fp, int max); // hook.c
uintptr_t hmp_game_base(void);                // hook.c
uint64_t hmp_game_rbx_at(uint32_t ra);        // hook.c (Windows)

static int g_build_ok = -1; // -1 unknown, 0 unsupported build, 1 ok

static bool race_check_build(void) {
#if defined(_WIN32)
  if (g_build_ok < 0) {
    g_build_ok = game_build_known();
    if (g_build_ok) hmp_log("race: game build recognised");
  }
  return g_build_ok == 1;
#elif !defined(__aarch64__)
  // the offsets are the Apple-silicon game's: off on every other build (Windows, Intel)
  if (g_build_ok < 0) hmp_log("race: the race offsets are for the Apple-silicon game; racing is off");
  g_build_ok = 0;
  return false;
#endif
  if (g_build_ok >= 0) return g_build_ok == 1;
  uintptr_t base = hmp_game_base();
  if (!base) return false;
  g_build_ok = 1;
  for (size_t i = 0; i < sizeof k_sites / sizeof k_sites[0]; i++) {
    uint32_t insn = 0;
    if (!scan_read(base + k_sites[i] - 4, &insn, 4) || (insn & 0xfc000000u) != 0x94000000u) {
      hmp_log("race: this game build is not supported (no call before +%x); racing is off",
              k_sites[i]);
      g_build_ok = 0;
      break;
    }
  }
  if (g_build_ok) hmp_log("race: game build recognised");
  return g_build_ok == 1;
}

static bool has(const uint32_t *ra, int n, uint32_t site) {
  for (int i = 0; i < n; i++)
    if (ra[i] == site) return true;
  return false;
}

// A button of the Old track's (Race!, Restart, MAP): its coloured body.
static bool old_button(const uint32_t *ra, int n) {
#if defined(_WIN32)
  // The track's function ends in a jump to the button code, so a button's body is
  // drawn with the scene's caller right after the body site.
  for (int i = 0; i + 1 < n; i++)
    if (ra[i] == S_BUTTON_BODY) return ra[i + 1] == S_OLD_BUTTON;
  return false;
#else
  return has(ra, n, S_OLD_BUTTON) && has(ra, n, S_BUTTON_BODY);
#endif
}

// ---------------------------------------------------------------- this frame

typedef struct {
  int ncalls, nverts;
  PoseCall call[POSE_MAX_CALLS];
  float xy[POSE_MAX_VERTS][2]; // output px
  float uv[POSE_MAX_VERTS][2];
  Rgba cloth;
  double coat_x, coat_y;
  int coat_n;
  float minx, maxx, miny, maxy;
  uint64_t key; // the game's object for this horse
} RawHorse;

static RawHorse g_raw[LOCAL_MAX_LANES];
static int g_horse = -1; // index of the horse being drawn, -1 before the first
static uint64_t g_horse_key; // the game's object for that horse
static bool g_seen_track, g_seen_ticket, g_seen_booth, g_seen_prize;
static float g_prize_y = 1e30f; // top of the Prize box (output px)
static float g_btn_x0[16], g_btn_y0[16]; // top-left of each draw from the Race! button's
static int g_nracebtn;                   // code (output px)
static int g_labels; // place labels seen in this race
static int g_since_btn; // frames since the race screen last drew Race! (shown or hidden)
// the Old Abandoned Track, this frame
static bool g_seen_old;
static bool g_seen_paddock;
// Name labels, one draw per letter in the game's UI font: the letters of a label share
// their bottom (y1). Old track: one per horse on the start line; race track: one or two
// lines per lane.
typedef struct {
  float y1;      // bottom (output px)
  float last_x1; // right edge of the last letter
  char text[24];
  int n;
} Label;
static Label g_old_lab[LOCAL_MAX_LANES], g_main_lab[16]; // unsorted
static int g_nold_lab, g_nmain_lab;
static int g_info_tick;
static uint64_t g_old_key[LOCAL_MAX_LANES]; // old track: the horse in each lane (kept while
                                           // a race runs)
static int g_lane_raw[LOCAL_MAX_LANES]; // the horse drawn in each lane: index in g_raw, -1
static float g_obtn[8][4];              // green button bodies (output px)
static bool g_seen_map;
static int g_nobtn;
typedef struct {
  uint64_t key;
  float x0, y0, x1, y1; // output px
} AnyHorse;
static AnyHorse g_any[64], g_any_last[64]; // horses (or parts) drawn this frame / last
static int g_nany, g_nany_last;
static float g_ticket_y; // top of the bet ticket: below the screen until a race starts
static bool g_have_lane, g_have_start, g_have_finish;
static float g_lane_x0, g_start_x, g_finish_x;
static float g_line_y[16]; // top of each lane line (output px), unsorted
static int g_nline;
static float g_place_y[16];
static int g_nplace;
static float g_btn_y[16]; // Win? buttons (centres, output px)
static bool g_btn_blue[16];
static int g_nbtn;

static bool g_hidden;
static SDL_Texture *g_cursor_tex;
static float g_cursor_xy[6][2], g_cursor_uv[6][2];
static SDL_FColor g_cursor_col[6];
static int g_cursor_nv;
static bool g_cursor_seen, g_cursor_now; // the game drew its cursor this frame

static LocalRace g_local = {.bet_lane = -1, .own_lane = -1, .finish_frame = {-1, -1, -1, -1, -1, -1, -1, -1}};
static HorsePose g_pose[LOCAL_MAX_LANES];

static Rgba to_rgba(const SDL_FColor *c) {
  Rgba o = {255, 255, 255, 255};
  if (!c) return o;
  float v[4] = {c->r, c->g, c->b, c->a};
  uint8_t *d = &o.r;
  for (int i = 0; i < 4; i++) {
    float x = v[i] < 0 ? 0 : (v[i] > 1 ? 1 : v[i]);
    d[i] = (uint8_t)lrintf(x * 255.0f);
  }
  return o;
}

static const float *vert(const float *xy, int stride, int i) {
  return (const float *)((const char *)xy + (size_t)i * (size_t)stride);
}

static void box_of(const float *xy, int stride, int nv, float *x0, float *y0, float *x1,
                   float *y1) {
  *x0 = *y0 = 1e30f;
  *x1 = *y1 = -1e30f;
  for (int i = 0; i < nv; i++) {
    const float *p = vert(xy, stride, i);
    if (p[0] < *x0) *x0 = p[0];
    if (p[0] > *x1) *x1 = p[0];
    if (p[1] < *y0) *y0 = p[1];
    if (p[1] > *y1) *y1 = p[1];
  }
}

// The horse a draw call belongs to: the object its body function was called with.
// 0 for calls the horse loop makes outside the body (dust), which follow their horse.
static uint64_t horse_key(const uint32_t *ra, const uintptr_t *fp, int n) {
#if defined(_WIN32)
  // no frame records on Windows: the horse function keeps the horse in rbx
  (void)fp;
  for (int i = 0; i < n; i++)
    if (ra[i] == S_HORSE_BODY_A || ra[i] == S_HORSE_BODY_B) return hmp_game_rbx_at(ra[i]);
  return 0;
#endif
  for (int i = 0; i < n; i++) {
    if ((ra[i] == S_HORSE_BODY_A || ra[i] == S_HORSE_BODY_B) && fp[i]) {
      uint64_t key;
      memcpy(&key, (const void *)(fp[i] - 8), 8); // our own stack, inside its bounds
      return key;
    }
  }
  return 0;
}

static void add_horse_call(const uint32_t *ra, const uintptr_t *fp, int n, const float *xy,
                           int xy_stride, const SDL_FColor *color, const float *uv, int uv_stride,
                           int nv) {
  bool coat = has(ra, n, S_HORSE_COAT);
  uint64_t key = horse_key(ra, fp, n);
  if (key && key != g_horse_key) { // horses come one after another, lane 1 first
    g_horse_key = key;
    g_horse++;
  }
  if (g_horse < 0 || g_horse >= LOCAL_MAX_LANES) return;
  RawHorse *h = &g_raw[g_horse];
  h->key = g_horse_key;
  if (h->ncalls >= POSE_MAX_CALLS || h->nverts + nv > POSE_MAX_VERTS) return;
  PoseCall *c = &h->call[h->ncalls++];
  c->first = (uint16_t)h->nverts;
  c->nv = (uint16_t)nv;
  c->col = to_rgba(color);
  c->kind = coat ? POSE_COAT : (has(ra, n, S_HORSE_DIGIT) && uv ? POSE_DIGIT : POSE_PLAIN);
  if (has(ra, n, S_HORSE_CLOTH)) h->cloth = c->col;
  for (int i = 0; i < nv; i++) {
    const float *p = vert(xy, xy_stride, i);
    h->xy[h->nverts][0] = p[0];
    h->xy[h->nverts][1] = p[1];
    if (c->kind == POSE_DIGIT) {
      const float *q = vert(uv, uv_stride, i);
      h->uv[h->nverts][0] = q[0];
      h->uv[h->nverts][1] = q[1];
    }
    if (coat) {
      h->coat_x += p[0];
      h->coat_y += p[1];
      h->coat_n++;
    }
    if (p[0] < h->minx) h->minx = p[0];
    if (p[0] > h->maxx) h->maxx = p[0];
    if (p[1] < h->miny) h->miny = p[1];
    if (p[1] > h->maxy) h->maxy = p[1];
    h->nverts++;
  }
}

// One letter of a name label: joined to the label with the same bottom, read from where
// its glyph is in the font texture (a gap wider than 2.5 font px is a space).
static void add_letter(Label *lab, int *nlab, int cap, const float *xy, int xy_stride, const float *uv,
                       int uv_stride, int nv) {
  float x0, y0, x1, y1;
  box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
  int k = 0;
  while (k < *nlab && fabsf(lab[k].y1 - y1) > 10.0f) k++;
  if (k == *nlab) {
    if (*nlab >= cap) return;
    memset(&lab[k], 0, sizeof lab[k]);
    lab[k].y1 = y1;
    lab[k].last_x1 = -1e30f;
    (*nlab)++;
  } else if (y1 > lab[k].y1) {
    lab[k].y1 = y1;
  }
  Label *L = &lab[k];
  if (!uv || nv < 3 || L->n >= (int)sizeof L->text - 2) return;
  float u0, v0, u1, v1;
  box_of(uv, uv_stride, nv, &u0, &v0, &u1, &v1);
  int gx = (int)lrintf(u0 * 128), gy = (int)lrintf(v0 * 128), gw = (int)lrintf((u1 - u0) * 128),
      gh = (int)lrintf((v1 - v0) * 128);
  int c = font_char_at(gx, gy, gw, gh);
  float k_px = gw > 0 ? (x1 - x0) / (float)gw : 1; // output px per font px
  if (L->n && x0 - L->last_x1 > 2.5f * k_px) L->text[L->n++] = ' ';
  L->text[L->n++] = c > 0 && c < 128 ? (char)c : '?';
  L->text[L->n] = 0;
  L->last_x1 = x1;
}

bool race_on_geometry(SDL_Texture *t, const float *xy, int xy_stride, const SDL_FColor *color,
                      int color_stride, const float *uv, int uv_stride, int nv) {
  (void)color_stride;
  if (!xy || nv <= 0 || !race_check_build()) return false;
  uint32_t ra[8];
  uintptr_t fp[8];
  int n = hmp_game_frames(ra, fp, 8);
  if (has(ra, n, S_CURSOR)) {
    if (nv <= 6) { // remember it, to draw it again over the mod's screens
      g_cursor_seen = true;
      g_cursor_tex = t;
      g_cursor_nv = nv;
      for (int i = 0; i < nv; i++) {
        const float *p = vert(xy, xy_stride, i);
        g_cursor_xy[i][0] = p[0];
        g_cursor_xy[i][1] = p[1];
        if (uv) {
          const float *q = vert(uv, uv_stride, i);
          g_cursor_uv[i][0] = q[0];
          g_cursor_uv[i][1] = q[1];
        }
        g_cursor_col[i] = color ? *(const SDL_FColor *)((const char *)color +
                                                        (size_t)i * (size_t)color_stride)
                                : (SDL_FColor){1, 1, 1, 1};
      }
    }
    return g_hidden;
  }
  float x0, y0, x1, y1;
  if (!g_seen_map && has(ra, n, S_MAP_TILES)) g_seen_map = true;
  bool ow = S_MAP_HORSE && has(ra, n, S_MAP_HORSE); // a horse on the map (test aid only)
  if (ow || has(ra, n, S_HORSE_BODY_A) || has(ra, n, S_HORSE_BODY_B)) { // any horse, any screen
    static uint64_t s_ow;
    uint64_t key = ow ? (1ull << 63) | ++s_ow : horse_key(ra, fp, n);
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    int k = 0;
    while (k < g_nany && g_any[k].key != key) k++;
    if (k == g_nany && g_nany < 64) {
      g_any[g_nany++] = (AnyHorse){key, x0, y0, x1, y1};
    } else if (k < g_nany) {
      AnyHorse *a = &g_any[k];
      if (x0 < a->x0) a->x0 = x0;
      if (y0 < a->y0) a->y0 = y0;
      if (x1 > a->x1) a->x1 = x1;
      if (y1 > a->y1) a->y1 = y1;
    }
  }
  if (has(ra, n, S_HORSES)) {
    g_seen_track = true;
    add_horse_call(ra, fp, n, xy, xy_stride, color, uv, uv_stride, nv);
  } else if (has(ra, n, S_OLD_HORSE)) {
    add_horse_call(ra, fp, n, xy, xy_stride, color, uv, uv_stride, nv);
  } else if (has(ra, n, S_PADDOCK)) {
    g_seen_paddock = true;
  } else if (has(ra, n, S_OLD_START)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_start_x = x0;
    g_have_start = g_seen_old = true;
  } else if (has(ra, n, S_OLD_FINISH)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_finish_x = x0;
    g_have_finish = true;
  } else if (has(ra, n, S_OLD_NAME)) {
    add_letter(g_old_lab, &g_nold_lab, LOCAL_MAX_LANES, xy, xy_stride, uv, uv_stride, nv);
  } else if (has(ra, n, S_LANE_NAME) || has(ra, n, S_LANE_NAME2)) {
    add_letter(g_main_lab, &g_nmain_lab, 16, xy, xy_stride, uv, uv_stride, nv);
  } else if (old_button(ra, n)) {
    Rgba c = to_rgba(color);
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    if (c.g > 200 && c.r < 100 && g_nobtn < 8) {
      g_obtn[g_nobtn][0] = x0;
      g_obtn[g_nobtn][1] = y0;
      g_obtn[g_nobtn][2] = x1;
      g_obtn[g_nobtn++][3] = y1;
    }
  } else if (has(ra, n, S_LANE_LINE)) {
    g_seen_track = true;
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    if (!g_have_lane || x0 < g_lane_x0) g_lane_x0 = x0;
    g_have_lane = true;
    bool known = false; // each line is two triangles
    for (int i = 0; i < g_nline; i++) known |= fabsf(g_line_y[i] - y0) < 1.0f;
    if (!known && g_nline < 16) g_line_y[g_nline++] = y0;
  } else if (has(ra, n, S_START_LINE)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_start_x = x0;
    g_have_start = true;
  } else if (has(ra, n, S_FINISH_POST)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_finish_x = x0;
    g_have_finish = true;
  } else if (has(ra, n, S_PLACE_LABEL)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    if (g_nplace < 16) g_place_y[g_nplace++] = (y0 + y1) / 2;
  } else if (has(ra, n, S_RACE_BUTTON)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    if (g_nracebtn < 16) {
      g_btn_x0[g_nracebtn] = x0;
      g_btn_y0[g_nracebtn++] = y0;
    }
  } else if (has(ra, n, S_PRIZE)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_seen_prize = true;
    if (y0 < g_prize_y) g_prize_y = y0;
  } else if (has(ra, n, S_BOOTH)) {
    g_seen_booth = true;
  } else if (has(ra, n, S_TICKET)) {
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    g_seen_ticket = true;
    g_ticket_y = y0;
  } else if (has(ra, n, S_WIN_BUTTON) || has(ra, n, S_WIN_ARROW)) {
    Rgba c = to_rgba(color);
    box_of(xy, xy_stride, nv, &x0, &y0, &x1, &y1);
    float cy = (y0 + y1) / 2;
    int k = 0; // the body and the arrow tip of one button share a centre
    while (k < g_nbtn && fabsf(g_btn_y[k] - cy) > 2.0f) k++;
    if (k == g_nbtn && g_nbtn < 16) {
      g_btn_y[g_nbtn] = cy;
      g_btn_blue[g_nbtn++] = false;
    }
    if (k < g_nbtn && c.b > 200 && c.r < 120) g_btn_blue[k] = true; // blue: bet chosen
  }
  return g_hidden;
}

bool race_on_texture(void) { return g_hidden; }

// The lane a point is in: the first lane whose ground line is below it.
static int lane_of_y(float y_px, float scale) {
  const LocalRace *L = &g_local;
  float y = y_px / scale;
  for (int i = 0; i < L->lanes; i++)
    if (y <= L->ground[i]) return i;
  return L->lanes > 0 ? L->lanes - 1 : 0;
}

static void build_pose(int lane, float scale, float start_w, float finish_w) {
  HorsePose *p = &g_pose[lane];
  int ri = g_lane_raw[lane];
  p->valid = ri >= 0 && g_raw[ri].ncalls > 0 && lane < g_local.lanes;
  if (!p->valid) return;
  RawHorse *h = &g_raw[ri];
  float ax = h->coat_n ? (float)(h->coat_x / h->coat_n) / scale : (h->minx + h->maxx) / 2 / scale;
  float ground = g_local.ground[lane];
  float span = finish_w - start_w;
  p->progress = span > 1 ? (ax - start_w) / span : 0;
  p->cloth = h->cloth;
  p->ncalls = h->ncalls;
  p->nverts = h->nverts;
  memcpy(p->call, h->call, sizeof(PoseCall) * (size_t)h->ncalls);
  for (int i = 0; i < h->nverts; i++) {
    p->xy[i][0] = h->xy[i][0] / scale - ax;
    p->xy[i][1] = h->xy[i][1] / scale - ground;
    p->uv[i][0] = h->uv[i][0];
    p->uv[i][1] = h->uv[i][1];
  }
}

static void care_for_horses(void); // horse care, below
static bool looks_like_horse(uint64_t obj, uint8_t f[4], int32_t *age, int32_t *max_age);

void race_end_frame(float scale) {
  g_cursor_now = g_cursor_seen; // (the game may hide its cursor: then so does the mod)
  g_cursor_seen = false;
  LocalRace *L = &g_local;
  bool was_running = L->running;
  L->on_map = g_seen_map && !g_seen_old && !g_seen_track;
  bool old = g_seen_old && scale > 0; // the Old Abandoned Track: one lane, no lines
  L->course = old ? COURSE_OLD : COURSE_MAIN;
  L->on_track = old || (g_seen_track && g_have_lane && scale > 0);
  // its buttons: Race! by the start line, Restart bottom left
  bool old_race = false, old_restart = false;
  for (int i = 0; i < g_nobtn && old; i++) {
    float cx = (g_obtn[i][0] + g_obtn[i][2]) / 2 / scale, cy = (g_obtn[i][1] + g_obtn[i][3]) / 2 / scale;
    if (cy < 140.0f && cx > 100.0f) {
      old_race = true;
      L->race_wx = cx;
      L->race_wy = cy;
    } else if (cy >= 140.0f && cx < 100.0f) {
      old_restart = true;
      L->restart_wx = cx;
      L->restart_wy = cy;
    }
  }
  if (!old) {
    L->race_wx = 280.0f; // the main track's Race!
    L->race_wy = 164.4f;
  }
  int nraw = g_horse + 1 < LOCAL_MAX_LANES ? g_horse + 1 : LOCAL_MAX_LANES;
  for (int i = 0; i < LOCAL_MAX_LANES; i++) g_lane_raw[i] = i < nraw ? i : -1;
  L->trailer_horse = false;
  L->in_paddock = g_seen_paddock && !old && scale > 0;
  L->paddock_entered = false;
  L->trailer_n = 0;
  if (L->in_paddock) {
    // a horse in the corral is entered; one standing in the trailer can be
    for (int k = 0; k < nraw; k++) {
      const RawHorse *h = &g_raw[k];
      if (!h->ncalls) continue;
      float cx = (h->minx + h->maxx) / 2 / scale, cy = (h->miny + h->maxy) / 2 / scale;
      if (cx >= PADDOCK_X0 && cx <= PADDOCK_X1 && cy >= PADDOCK_Y0 && cy <= PADDOCK_Y1) {
        L->paddock_entered = true;
      } else if (cx > PADDOCK_X1 + 20.0f) {
        if (!L->trailer_horse) {
          L->trailer_horse = true;
          L->trailer_wx = cx;
          L->trailer_wy = cy;
        }
        if (L->trailer_n < 4) {
          L->trailer_x[L->trailer_n] = cx;
          L->trailer_y[L->trailer_n++] = cy;
        }
      }
    }
  }
  if (old) {
    // a lane for each horse on the start line, top to bottom: the horse standing on the
    // ground under its name (while a race runs, the same horse as at the start)
    for (int a = 0; a < g_nold_lab; a++)
      for (int b = a + 1; b < g_nold_lab; b++)
        if (g_old_lab[b].y1 < g_old_lab[a].y1) {
          Label t = g_old_lab[a];
          g_old_lab[a] = g_old_lab[b];
          g_old_lab[b] = t;
        }
    L->lanes = g_nold_lab;
    bool taken[LOCAL_MAX_LANES] = {false};
    float start_w = g_have_start ? g_start_x / scale : 152.0f;
    for (int i = 0; i < L->lanes; i++) {
      L->ground[i] = g_old_lab[i].y1 / scale + 15.7f;
      snprintf(L->lane_name[i], sizeof L->lane_name[i], "%s", g_old_lab[i].text);
      g_lane_raw[i] = -1;
      if (L->running)
        for (int k = 0; k < nraw; k++)
          if (!taken[k] && g_old_key[i] && g_raw[k].key == g_old_key[i]) g_lane_raw[i] = k;
      if (g_lane_raw[i] < 0) {
        float best = 15.0f;
        for (int k = 0; k < nraw; k++) {
          const RawHorse *h = &g_raw[k];
          float d = fabsf(h->maxy / scale - L->ground[i]);
          bool at_start = (h->minx + h->maxx) / 2 / scale < start_w + 10.0f;
          if (taken[k] || !h->ncalls || d >= best || (!L->running && !at_start)) continue;
          best = d;
          g_lane_raw[i] = k;
        }
      }
      if (g_lane_raw[i] >= 0) {
        taken[g_lane_raw[i]] = true;
        g_old_key[i] = g_raw[g_lane_raw[i]].key;
      } else {
        g_old_key[i] = 0;
      }
    }
    for (int i = L->lanes; i < LOCAL_MAX_LANES; i++) {
      g_lane_raw[i] = -1;
      g_old_key[i] = 0;
    }
    // a horse in the trailer (to drag it to the start): one in no lane
    for (int k = 0; k < nraw && !L->running; k++) {
      const RawHorse *h = &g_raw[k];
      if (taken[k] || !h->ncalls) continue;
      L->trailer_horse = true;
      L->trailer_wx = (h->minx + h->maxx) / 2 / scale;
      L->trailer_wy = (h->miny + h->maxy) / 2 / scale;
      break;
    }
  } else if (L->on_track) { // lanes from the lane lines, top to bottom
    for (int a = 0; a < g_nline; a++)
      for (int b = a + 1; b < g_nline; b++)
        if (g_line_y[b] < g_line_y[a]) {
          float t = g_line_y[a];
          g_line_y[a] = g_line_y[b];
          g_line_y[b] = t;
        }
    L->lanes = g_nline < LOCAL_MAX_LANES ? g_nline : LOCAL_MAX_LANES;
    for (int i = 0; i < L->lanes; i++) {
      L->ground[i] = g_line_y[i] / scale;
      L->lane_name[i][0] = 0;
    }
    // the names, top line first (a long name has two)
    for (int a = 0; a < g_nmain_lab; a++)
      for (int b = a + 1; b < g_nmain_lab; b++)
        if (g_main_lab[b].y1 < g_main_lab[a].y1) {
          Label t = g_main_lab[a];
          g_main_lab[a] = g_main_lab[b];
          g_main_lab[b] = t;
        }
    for (int k = 0; k < g_nmain_lab; k++) {
      int lane = lane_of_y(g_main_lab[k].y1, scale);
      char *d = L->lane_name[lane];
      size_t len = strlen(d);
      snprintf(d + len, sizeof L->lane_name[lane] - len, "%s%s", len ? " " : "", g_main_lab[k].text);
    }
  }
  { // log the names when they change
    static char last[LOCAL_MAX_LANES * 17];
    char now[LOCAL_MAX_LANES * 17] = "";
    for (int i = 0; i < L->lanes && L->on_track; i++) {
      strcat(now, L->lane_name[i][0] ? L->lane_name[i] : "-");
      if (i + 1 < L->lanes) strcat(now, " | ");
    }
    if (strcmp(now, last)) {
      if (now[0]) hmp_log("race: lane names: %s", now);
      snprintf(last, sizeof last, "%s", now);
    }
  }
  // the lanes' horses' ages, now and then (a read of the game's memory each)
  if (L->on_track && ++g_info_tick >= 15) {
    g_info_tick = 0;
    for (int i = 0; i < LOCAL_MAX_LANES; i++) {
      int ri = g_lane_raw[i];
      int32_t age, max_age;
      uint8_t f[4];
      if (i < L->lanes && ri >= 0 && g_raw[ri].key && looks_like_horse(g_raw[ri].key, f, &age, &max_age)) {
        L->lane_age[i] = age;
        L->lane_max_age[i] = max_age;
        uint8_t ga[GENES_N], gb[GENES_N];
        if (genes_ready() && cargo_genes(g_raw[ri].key, ga, gb)) genes_card(ga, gb, L->lane_genes[i]);
        else memset(L->lane_genes[i], 0, sizeof L->lane_genes[i]);
      } else {
        L->lane_age[i] = L->lane_max_age[i] = -1;
        memset(L->lane_genes[i], 0, sizeof L->lane_genes[i]);
      }
    }
  }
  // A race of the game's horses: the ticket waits below the screen (world y 180) and
  // slides up once a bet is chosen; the betting booth goes away when the race starts
  // and stays away until the player leaves the finished race.
  // A race with the player's own horse has neither: its Prize box sits on the right
  // (top at world y 95) before the start, and slides to the bottom of the screen
  // (y 155) from the frame Race! is clicked.
  bool own_race = L->on_track && g_seen_prize;
  if (old)
    L->running = old_restart; // Restart shows from the click on Race!
  else if (own_race)
    L->running = !g_seen_booth && g_prize_y / scale > 100.0f;
  else
    L->running = L->on_track && !g_seen_booth && g_seen_ticket && g_ticket_y / scale < 175.0f;
  // The player's own horse is the one with the blue "Win" flag (the game draws one
  // flag only, on its lane). On the old track every horse is the player's.
  int own = -1, own_n = 0;
  if (old) {
    for (int i = 0; i < L->lanes; i++)
      if (g_lane_raw[i] >= 0) L->own_lanes[own_n++] = i;
    own = own_n ? L->own_lanes[0] : -1;
  } else if (own_race && g_nbtn > 0) {
    own = lane_of_y(g_btn_y[0], scale);
    for (int i = 1; i < g_nbtn; i++)
      if (lane_of_y(g_btn_y[i], scale) != own) own = -1;
    if (own >= 0) L->own_lanes[own_n++] = own;
  }
  if (own != L->own_lane || own_n != L->own_n) {
    if (own_n > 1) {
      hmp_log("race: %d horses of my own, in lanes 1 to %d", own_n, L->lanes);
    } else if (own >= 0) {
      int ri = g_lane_raw[own];
      hmp_log("race: my own horse is in lane %d (object %llx)", own + 1,
              ri >= 0 ? (unsigned long long)g_raw[ri].key : 0ull);
    } else {
      hmp_log("race: no horse of my own in this race");
    }
  }
  L->own_lane = own;
  L->own_n = own_n;
  // Race! goes away on the frame it is clicked, in both kinds of race, but the signs
  // above come later (the booth takes about 1.8 s to slide away): count the race's
  // frames from the click, so finish times compare across players.
  bool any_btn = false;
  for (int i = 0; i < g_nracebtn && scale > 0; i++)
    if (g_btn_x0[i] / scale >= 160.0f && g_btn_y0[i] / scale >= 140.0f) any_btn = true;
  if (old_race) any_btn = true;
  if (L->on_track && any_btn) g_since_btn = 0;
  else if (g_since_btn < 100000) g_since_btn++;
  if (L->running && !was_running) {
    L->frames = g_since_btn < 300 ? g_since_btn : 0;
    g_labels = 0;
    for (int i = 0; i < LOCAL_MAX_LANES; i++) L->finish_frame[i] = -1;
    hmp_log("race: local race started (%d frames after Race! went)", L->frames);
  } else if (L->running) {
    L->frames++;
  }
  float finish_w = 0;
  if (L->on_track && scale > 0) {
    float lane_w = g_lane_x0 / scale; // the lane lines start at track x 0
    float start_w = g_have_start ? g_start_x / scale : lane_w + TRACK_START_X;
    finish_w = g_have_finish ? g_finish_x / scale : lane_w + TRACK_FINISH_X;
    // the course's length: 400 world units for 8 furlongs (races are 4 to 8)
    if (g_have_start && g_have_finish) L->course_w = finish_w - start_w;
    else if (L->course_w <= 0) L->course_w = TRACK_FINISH_X - TRACK_START_X;
    for (int i = 0; i < LOCAL_MAX_LANES; i++) build_pose(i, scale, start_w, finish_w);
  } else {
    for (int i = 0; i < LOCAL_MAX_LANES; i++) g_pose[i].valid = false;
  }
  // Finishes. The game labels only 1st, 2nd and 3rd by the post: those finish on the
  // frame their label appears. Once the podium is full, any other horse finishes when
  // its nose reaches the post: the labels appear when the nose is 0.6 to 0.8 world
  // units short of the post's left edge.
  if (L->running && scale > 0) {
    for (int i = 0; i < g_nplace; i++) {
      int lane = lane_of_y(g_place_y[i], scale);
      if (L->finish_frame[lane] < 0) {
        L->finish_frame[lane] = L->frames;
        g_labels++;
        hmp_log("race: lane %d finished after %d frames (place label)", lane + 1, L->frames);
      }
    }
    for (int i = 0; i < L->lanes && (g_labels >= 3 || old); i++) { // old track: no labels
      if (L->finish_frame[i] >= 0 || g_lane_raw[i] < 0) continue;
      const RawHorse *h = &g_raw[g_lane_raw[i]];
      if (!h->ncalls) continue;
      if (h->maxx / scale >= finish_w - 0.7f) {
        L->finish_frame[i] = L->frames;
        hmp_log("race: lane %d finished after %d frames (at the post)", i + 1, L->frames);
      }
    }
  }
  L->bet_lane = -1;
  bool btn = false; // Race! sits bottom right (hidden: 1000 units further right)
  for (int i = 0; i < g_nracebtn && scale > 0; i++) {
    float bx = g_btn_x0[i] / scale, by = g_btn_y0[i] / scale;
    if (bx >= 160.0f && bx < 320.0f && by >= 140.0f) btn = true;
  }
  if (old) btn = old_race && own_n > 0; // its Race! shows even with no horse out
  L->race_button = L->on_track && !L->running && btn;
  if (L->on_track && !L->running) {
    memset(L->win_y, 0, sizeof L->win_y);
    for (int i = 0; i < g_nbtn; i++) {
      int lane = lane_of_y(g_btn_y[i], scale);
      L->win_y[lane] = g_btn_y[i] / scale;
      if (g_btn_blue[i]) L->bet_lane = lane;
    }
  }

  // reset for the next frame
  for (int i = 0; i < LOCAL_MAX_LANES; i++) {
    RawHorse *h = &g_raw[i];
    h->ncalls = h->nverts = h->coat_n = 0;
    h->coat_x = h->coat_y = 0;
    h->minx = h->miny = 1e30f;
    h->maxx = h->maxy = -1e30f;
    h->cloth = (Rgba){255, 255, 255, 255};
  }
  memcpy(g_any_last, g_any, sizeof g_any);
  g_nany_last = g_nany;
  care_for_horses();
  g_nany = 0;
  g_horse = -1;
  g_horse_key = 0;
  g_seen_track = g_seen_ticket = g_seen_booth = g_seen_prize = false;
  g_prize_y = 1e30f;
  g_nracebtn = 0;
  g_seen_old = g_seen_map = g_seen_paddock = false;
  g_nold_lab = g_nmain_lab = 0;
  g_nobtn = 0;
  g_have_lane = g_have_start = g_have_finish = false;
  g_nplace = 0;
  g_nline = 0;
  g_nbtn = 0;
}

const LocalRace *race_local(void) { return &g_local; }

const HorsePose *race_pose(int lane) {
  return lane >= 0 && lane < LOCAL_MAX_LANES ? &g_pose[lane] : NULL;
}

void race_set_hidden(bool hidden) { g_hidden = hidden; }

void race_draw_cursor(SDL_Renderer *r) {
  if (!g_cursor_nv || !g_cursor_now) return;
  SDL_RenderGeometryRaw(r, g_cursor_tex, &g_cursor_xy[0][0], 8, g_cursor_col, sizeof(SDL_FColor),
                        g_cursor_tex ? &g_cursor_uv[0][0] : NULL, 8, g_cursor_nv, NULL, 0, 0);
}

// ---------------------------------------------------------------- network form
//
// A horse as drawn, sent 30 times a second in a race (format 3):
//   u8 3, f32 progress, rgba cloth, u8 npal, npal x rgba (at most 32 colours),
//   u8 has_grid [f32 ax ay bx by: the coat squares' edges, i16 ox oy: the first
//       square's corner; the squares' corners lie on the grid o + i a + j b],
//   u16 npts: the corners of every other call, each once, in 1/16 world units: i8 dx,
//       dy from the one before (from 0, 0), or dx = -128 then i16 x, y,
//   u16 ncalls, then the calls, each starting u8 colour | kind << 5, and then (corner
//   numbers are u8, or u16 when npts > 256)
//     WIRE_SQUARE: i8 i, j: a coat square at grid point (i, j), and u8 more: the next
//                  `more` calls are squares of the same colour at (i+1, j), (i+2, j)...
//                  (i = -128: a square off the grid, i16 x, y of its corner follow)
//     WIRE_FAN:    u8 m, a centre and m + 1 rim corners: one plain call of m triangles
//                  (centre, rim k, rim k+1), like an eye
//     WIRE_FANS:   the same, as m plain calls of one triangle each (a quad is two)
//     else:        u8 nv, nv corners, and for the lane number's glyph nv x (u16 u, v).
// Corners shared by neighbouring triangles travel once, and a row of coat squares in
// four bytes: a big spotted horse takes about 800 bytes, a plain one about 550.

typedef struct {
  uint8_t *p, *end;
  bool ok;
} Wr;

static void w_bytes(Wr *w, const void *d, size_t n) {
  if (!w->ok || (size_t)(w->end - w->p) < n) {
    w->ok = false;
    return;
  }
  memcpy(w->p, d, n);
  w->p += n;
}
static void w_u8(Wr *w, uint8_t v) { w_bytes(w, &v, 1); }
static void w_u16(Wr *w, uint16_t v) { w_bytes(w, &v, 2); }
static void w_f32(Wr *w, float v) { w_bytes(w, &v, 4); }

static int16_t q16(float v) { // 1/16 unit fixed point, clamped
  float q = v * 16.0f;
  if (!(q == q)) return 0; // NaN
  return (int16_t)(q > 32767 ? 32767 : (q < -32768 ? -32768 : lrintf(q)));
}

static bool same_rgba(Rgba a, Rgba b) { return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a; }

static bool near2(const float *v, float x, float y) {
  return fabsf(v[0] - x) < 0.06f && fabsf(v[1] - y) < 0.06f;
}

// A coat square: a parallelogram (two triangles) with the given edge vectors.
static bool is_square(const HorsePose *h, const PoseCall *c, float ax, float ay, float bx,
                      float by) {
  if (c->kind != POSE_COAT || c->nv != 6) return false;
  const float(*q)[2] = &h->xy[c->first];
  float ox = q[0][0], oy = q[0][1];
  return near2(q[1], ox + ax, oy + ay) && near2(q[2], ox + bx, oy + by) &&
         near2(q[3], ox + ax, oy + ay) && near2(q[4], ox + bx, oy + by) &&
         near2(q[5], ox + ax + bx, oy + ay + by);
}

enum { WIRE_SQUARE = 3, WIRE_FAN, WIRE_FANS, WIRE_KINDS };
#define PAL_MAX 32

typedef struct {
  float ox, oy, ax, ay, bx, by;
} Grid;

// Grid point (i, j). Not inlined, so the sender (checking) and the receiver (drawing)
// work it out with the very same instructions.
__attribute__((noinline)) static void grid_pt(const Grid *g, int i, int j, float *x, float *y) {
  *x = g->ox + (float)i * g->ax + (float)j * g->bx;
  *y = g->oy + (float)i * g->ay + (float)j * g->by;
}

// The grid point within half a step of the 1/16 grid of (x, y), if there is one.
static bool on_grid(const Grid *g, float x, float y, int *i, int *j) {
  float det = g->ax * g->by - g->ay * g->bx;
  if (fabsf(det) < 1e-3f) return false;
  float dx = x - g->ox, dy = y - g->oy;
  float fi = (dx * g->by - dy * g->bx) / det, fj = (g->ax * dy - g->ay * dx) / det;
  if (!(fabsf(fi) < 127.4f && fabsf(fj) < 127.4f)) return false;
  *i = (int)lrintf(fi);
  *j = (int)lrintf(fj);
  float gx, gy;
  grid_pt(g, *i, *j, &gx, &gy);
  return fabsf(gx - x) <= 1.0f / 32 && fabsf(gy - y) <= 1.0f / 32;
}

// Corners, each once: a hash of the 1/16 positions seen in this pose.
#define PT_HASH 8192
static uint32_t g_pt_key[PT_HASH];
static uint16_t g_pt_val[PT_HASH], g_pt_gen[PT_HASH], g_gen;
static int16_t g_pt_x[POSE_MAX_VERTS], g_pt_y[POSE_MAX_VERTS];
static int g_npts;

static int pt_index(int16_t x, int16_t y) {
  uint32_t key = (uint32_t)(uint16_t)x << 16 | (uint16_t)y;
  uint32_t h = (key * 2654435761u) >> 19; // 13 bits
  for (;; h = (h + 1) & (PT_HASH - 1)) {
    if (g_pt_gen[h] != g_gen) { // free: a new corner
      g_pt_gen[h] = g_gen;
      g_pt_key[h] = key;
      g_pt_val[h] = (uint16_t)g_npts;
      g_pt_x[g_npts] = x;
      g_pt_y[g_npts] = y;
      return g_npts++;
    }
    if (g_pt_key[h] == key) return g_pt_val[h];
  }
}

int pose_encode(const HorsePose *h, uint8_t *buf, int cap) {
  Wr w = {buf, buf + cap, true};
  Rgba pal[PAL_MAX];
  int npal = 0;
  static uint8_t idx[POSE_MAX_CALLS];
  int ncalls = h->ncalls < 0 ? 0 : h->ncalls > POSE_MAX_CALLS ? POSE_MAX_CALLS : h->ncalls;
  for (int i = 0; i < ncalls; i++) {
    int k = 0;
    while (k < npal && !same_rgba(pal[k], h->call[i].col)) k++;
    if (k == npal && npal < PAL_MAX) pal[npal++] = h->call[i].col;
    idx[i] = (uint8_t)(k < npal ? k : npal - 1);
  }
  // the coat squares' grid: the first square's edges and corner
  Grid g = {0};
  bool has_grid = false;
  for (int i = 0; i < ncalls && !has_grid; i++) {
    const PoseCall *c = &h->call[i];
    if (c->kind != POSE_COAT || c->nv != 6) continue;
    const float(*q)[2] = &h->xy[c->first];
    g.ax = q[1][0] - q[0][0];
    g.ay = q[1][1] - q[0][1];
    g.bx = q[2][0] - q[0][0];
    g.by = q[2][1] - q[0][1];
    g.ox = (float)q16(q[0][0]) / 16.0f;
    g.oy = (float)q16(q[0][1]) / 16.0f;
    has_grid = is_square(h, c, g.ax, g.ay, g.bx, g.by);
  }
  // each call: a square on the grid (sq 1, at gi gj), off it (2), or corners (0)
  static uint8_t sq[POSE_MAX_CALLS];
  static int8_t gi[POSE_MAX_CALLS], gj[POSE_MAX_CALLS];
  static uint16_t vi[POSE_MAX_VERTS]; // corner numbers, per vertex
  if (++g_gen == 0) {
    memset(g_pt_gen, 0, sizeof g_pt_gen);
    g_gen = 1;
  }
  g_npts = 0;
  for (int i = 0; i < ncalls; i++) {
    const PoseCall *c = &h->call[i];
    sq[i] = 0;
    if (has_grid && is_square(h, c, g.ax, g.ay, g.bx, g.by)) {
      int a, b;
      sq[i] = on_grid(&g, h->xy[c->first][0], h->xy[c->first][1], &a, &b) ? 1 : 2;
      gi[i] = (int8_t)(sq[i] == 1 ? a : 0);
      gj[i] = (int8_t)(sq[i] == 1 ? b : 0);
      continue;
    }
    int nv = c->nv > 255 ? 255 : c->nv;
    for (int k = 0; k < nv && c->first + k < POSE_MAX_VERTS; k++)
      vi[c->first + k] = (uint16_t)pt_index(q16(h->xy[c->first + k][0]), q16(h->xy[c->first + k][1]));
  }

  w_u8(&w, 3);
  w_f32(&w, h->progress);
  w_bytes(&w, &h->cloth, 4);
  w_u8(&w, (uint8_t)npal);
  w_bytes(&w, pal, (size_t)npal * 4);
  w_u8(&w, has_grid);
  if (has_grid) {
    w_f32(&w, g.ax);
    w_f32(&w, g.ay);
    w_f32(&w, g.bx);
    w_f32(&w, g.by);
    w_u16(&w, (uint16_t)q16(g.ox));
    w_u16(&w, (uint16_t)q16(g.oy));
  }
  w_u16(&w, (uint16_t)g_npts);
  int lx = 0, ly = 0;
  for (int k = 0; k < g_npts; k++) {
    int dx = g_pt_x[k] - lx, dy = g_pt_y[k] - ly;
    if (dx >= -127 && dx <= 127 && dy >= -128 && dy <= 127) {
      w_u8(&w, (uint8_t)(int8_t)dx);
      w_u8(&w, (uint8_t)(int8_t)dy);
    } else {
      w_u8(&w, 0x80);
      w_u16(&w, (uint16_t)g_pt_x[k]);
      w_u16(&w, (uint16_t)g_pt_y[k]);
    }
    lx = g_pt_x[k];
    ly = g_pt_y[k];
  }
  bool wide = g_npts > 256;
  w_u16(&w, (uint16_t)ncalls);
  for (int i = 0; i < ncalls; i++) {
    const PoseCall *c = &h->call[i];
    if (sq[i]) {
      w_u8(&w, (uint8_t)(idx[i] | WIRE_SQUARE << 5));
      if (sq[i] == 2) {
        w_u8(&w, 0x80);
        w_u16(&w, (uint16_t)q16(h->xy[c->first][0]));
        w_u16(&w, (uint16_t)q16(h->xy[c->first][1]));
        continue;
      }
      int more = 0; // the rest of the row, in the same colour
      while (more < 255 && i + more + 1 < ncalls && sq[i + more + 1] == 1 && idx[i + more + 1] == idx[i] &&
             gj[i + more + 1] == gj[i] && gi[i + more + 1] == gi[i] + more + 1)
        more++;
      w_u8(&w, (uint8_t)gi[i]);
      w_u8(&w, (uint8_t)gj[i]);
      w_u8(&w, (uint8_t)more);
      i += more;
      continue;
    }
    int kind = c->kind == POSE_DIGIT ? POSE_DIGIT : c->kind == POSE_COAT ? POSE_COAT : POSE_PLAIN;
    int nv = c->nv > 255 ? 255 : c->nv;
    if (kind == POSE_PLAIN && nv >= 3 && nv % 3 == 0) {
      const uint16_t *v = &vi[c->first];
      int m = nv / 3, calls = 1;
      bool fan = true; // one call of m triangles round a centre
      for (int t = 1; t < m && fan; t++) fan = v[3 * t] == v[0] && v[3 * t + 1] == v[3 * t - 1];
      if (nv == 3) { // or single triangles in a row of calls, each going on round v[0]
        m = 1;
        while (m < 255 && i + m < ncalls && !sq[i + m] && h->call[i + m].kind == POSE_PLAIN &&
               h->call[i + m].nv == 3 && idx[i + m] == idx[i] && vi[h->call[i + m].first] == v[0] &&
               vi[h->call[i + m].first + 1] == vi[h->call[i + m - 1].first + 2])
          m++;
        calls = m;
        fan = m > 1;
      }
      if (fan && m <= 255) {
        w_u8(&w, (uint8_t)(idx[i] | (calls > 1 ? WIRE_FANS : WIRE_FAN) << 5));
        w_u8(&w, (uint8_t)m);
        for (int k = 0; k <= m + 1; k++) { // centre, then the rim
          int at = calls > 1 ? (k == 0 ? h->call[i].first : k == 1 ? h->call[i].first + 1
                                                                    : h->call[i + k - 2].first + 2)
                             : (k == 0 ? c->first : k == 1 ? c->first + 1 : c->first + 3 * (k - 2) + 2);
          if (wide) w_u16(&w, vi[at]);
          else w_u8(&w, (uint8_t)vi[at]);
        }
        i += calls - 1;
        continue;
      }
    }
    w_u8(&w, (uint8_t)(idx[i] | kind << 5));
    w_u8(&w, (uint8_t)nv);
    for (int k = 0; k < nv; k++) {
      if (wide) w_u16(&w, vi[c->first + k]);
      else w_u8(&w, (uint8_t)vi[c->first + k]);
    }
    if (kind == POSE_DIGIT) {
      for (int k = 0; k < nv; k++) {
        w_u16(&w, (uint16_t)lrintf(h->uv[c->first + k][0] * 65535.0f));
        w_u16(&w, (uint16_t)lrintf(h->uv[c->first + k][1] * 65535.0f));
      }
    }
  }
  return w.ok ? (int)(w.p - buf) : -1;
}

typedef struct {
  const uint8_t *p, *end;
  bool ok;
} Rd;

static void r_bytes(Rd *r, void *d, size_t n) {
  if (!r->ok || (size_t)(r->end - r->p) < n) {
    r->ok = false;
    memset(d, 0, n);
    return;
  }
  memcpy(d, r->p, n);
  r->p += n;
}
static uint8_t r_u8(Rd *r) { uint8_t v; r_bytes(r, &v, 1); return v; }
static uint16_t r_u16(Rd *r) { uint16_t v; r_bytes(r, &v, 2); return v; }
static int16_t r_i16(Rd *r) { int16_t v; r_bytes(r, &v, 2); return v; }
static float r_f32(Rd *r) { float v; r_bytes(r, &v, 4); return v; }

static bool add_vert(HorsePose *h, float x, float y) {
  if (h->nverts >= POSE_MAX_VERTS) return false;
  h->xy[h->nverts][0] = x;
  h->xy[h->nverts][1] = y;
  h->uv[h->nverts][0] = h->uv[h->nverts][1] = 0;
  h->nverts++;
  return true;
}

static bool add_square(HorsePose *h, Rgba col, const Grid *g, float ox, float oy) {
  if (h->ncalls >= POSE_MAX_CALLS || h->nverts + 6 > POSE_MAX_VERTS) return false;
  PoseCall *c = &h->call[h->ncalls++];
  c->first = (uint16_t)h->nverts;
  c->nv = 6;
  c->kind = POSE_COAT;
  c->col = col;
  add_vert(h, ox, oy);
  add_vert(h, ox + g->ax, oy + g->ay);
  add_vert(h, ox + g->bx, oy + g->by);
  add_vert(h, ox + g->ax, oy + g->ay);
  add_vert(h, ox + g->bx, oy + g->by);
  add_vert(h, ox + g->ax + g->bx, oy + g->ay + g->by);
  return true;
}

bool pose_decode(const uint8_t *buf, int len, HorsePose *h) {
  Rd r = {buf, buf + len, true};
  memset(h, 0, offsetof(HorsePose, call));
  h->ncalls = h->nverts = 0;
  if (r_u8(&r) != 3) return false;
  h->progress = r_f32(&r);
  r_bytes(&r, &h->cloth, 4);
  int npal = r_u8(&r);
  if (npal > PAL_MAX) return false;
  Rgba pal[PAL_MAX];
  r_bytes(&r, pal, (size_t)npal * 4);
  Grid g = {0};
  bool has_grid = r_u8(&r) != 0;
  if (has_grid) {
    g.ax = r_f32(&r);
    g.ay = r_f32(&r);
    g.bx = r_f32(&r);
    g.by = r_f32(&r);
    g.ox = (float)r_i16(&r) / 16.0f;
    g.oy = (float)r_i16(&r) / 16.0f;
  }
  // from the network: numbers must be numbers (a NaN would stick in the camera)
  if (!isfinite(h->progress) || !isfinite(g.ax) || !isfinite(g.ay) || !isfinite(g.bx) || !isfinite(g.by) ||
      fabsf(h->progress) > 100.0f || fabsf(g.ax) > 1000.0f || fabsf(g.ay) > 1000.0f || fabsf(g.bx) > 1000.0f ||
      fabsf(g.by) > 1000.0f)
    return false;
  int npts = r_u16(&r);
  if (npts > POSE_MAX_VERTS) return false;
  static float px[POSE_MAX_VERTS], py[POSE_MAX_VERTS];
  int lx = 0, ly = 0;
  for (int k = 0; k < npts && r.ok; k++) {
    int8_t dx = (int8_t)r_u8(&r);
    if (dx == -128) {
      lx = r_i16(&r);
      ly = r_i16(&r);
    } else {
      lx += dx;
      ly += (int8_t)r_u8(&r);
    }
    px[k] = (float)lx / 16.0f;
    py[k] = (float)ly / 16.0f;
  }
  bool wide = npts > 256;
  int n = r_u16(&r);
  if (n > POSE_MAX_CALLS) return false;
  while (h->ncalls < n && r.ok) {
    int ck = r_u8(&r), ci = ck & 31, kind = ck >> 5;
    if (kind >= WIRE_KINDS) return false;
    Rgba col = ci < npal ? pal[ci] : (Rgba){255, 255, 255, 255};
    if (kind == WIRE_SQUARE) {
      if (!has_grid) return false;
      int8_t i = (int8_t)r_u8(&r);
      if (i == -128) {
        float ox = (float)r_i16(&r) / 16.0f, oy = (float)r_i16(&r) / 16.0f;
        if (!add_square(h, col, &g, ox, oy)) return false;
        continue;
      }
      int8_t j = (int8_t)r_u8(&r);
      int more = r_u8(&r);
      if (h->ncalls + 1 + more > n) return false;
      for (int m = 0; m <= more; m++) {
        float ox, oy;
        grid_pt(&g, i + m, j, &ox, &oy);
        if (fabsf(ox) > 2048 || fabsf(oy) > 2048 || !add_square(h, col, &g, ox, oy)) return false;
      }
      continue;
    }
    if (kind == WIRE_FAN || kind == WIRE_FANS) {
      int m = r_u8(&r), calls = kind == WIRE_FANS ? m : 1;
      if (m == 0 || h->ncalls + calls > n || h->nverts + 3 * m > POSE_MAX_VERTS) return false;
      int centre = wide ? r_u16(&r) : r_u8(&r), last = wide ? r_u16(&r) : r_u8(&r);
      if (centre >= npts || last >= npts) return false;
      for (int t = 0; t < m; t++) {
        if (t == 0 || calls > 1) {
          PoseCall *c = &h->call[h->ncalls++];
          c->first = (uint16_t)h->nverts;
          c->nv = (uint16_t)(calls > 1 ? 3 : 3 * m);
          c->kind = POSE_PLAIN;
          c->col = col;
        }
        int next = wide ? r_u16(&r) : r_u8(&r);
        if (next >= npts) return false;
        add_vert(h, px[centre], py[centre]);
        add_vert(h, px[last], py[last]);
        add_vert(h, px[next], py[next]);
        last = next;
      }
      continue;
    }
    int nv = r_u8(&r);
    if (h->nverts + nv > POSE_MAX_VERTS || nv % 3) return false;
    PoseCall *c = &h->call[h->ncalls++];
    c->first = (uint16_t)h->nverts;
    c->nv = (uint16_t)nv;
    c->kind = (uint8_t)kind;
    c->col = col;
    for (int k = 0; k < nv; k++) {
      int v = wide ? r_u16(&r) : r_u8(&r);
      if (v >= npts) return false;
      add_vert(h, px[v], py[v]);
    }
    if (kind == POSE_DIGIT) {
      for (int k = 0; k < nv; k++) {
        h->uv[c->first + k][0] = (float)r_u16(&r) / 65535.0f;
        h->uv[c->first + k][1] = (float)r_u16(&r) / 65535.0f;
      }
    }
  }
  h->valid = r.ok;
  return r.ok;
}

// ---------------------------------------------------------------- horse care

// A horse object (found under research, build 27098912): "Horse" at +0x180 (its kind,
// not the name the player gave it, which only its name label shows), its age
// in days (sleeps) at +0x1ec and the age it is too old to race at, +0x1f0; at +0x1f5 a
// byte set when it wakes up hungry (cleared by eating hay), at +0x1f6 one set when it
// has raced (cleared by sleeping; the game only lets a tired horse sleep).
#if defined(_WIN32) // Windows: an MSVC std::string (32 bytes) at +0x188, the rest +0x10
#define HORSE_NAME 0x188
#define HORSE_AGE 0x1fc
#define HORSE_MAX_AGE 0x200
#define HORSE_FLAGS 0x204
#else
#define HORSE_NAME 0x180
#define HORSE_AGE 0x1ec
#define HORSE_MAX_AGE 0x1f0
#define HORSE_FLAGS 0x1f4 // bytes: +1 hungry, +2 tired
#endif
static int g_care;

void race_set_care(int mask) {
  if (mask != g_care) hmp_log("care: food %s, rest %s, age %s", mask & CARE_FOOD ? "kept" : "game",
                              mask & CARE_REST ? "kept" : "game", mask & CARE_AGE ? "kept" : "game");
  g_care = mask;
}
int race_care(void) { return g_care; }

int race_care_parse(const char *s) {
  int m = 0;
  char w[16];
  int n = 0;
  for (const char *p = s;; p++) {
    if (*p && *p != ',' && *p != ' ' && n < 15) {
      w[n++] = (char)tolower((unsigned char)*p);
      continue;
    }
    w[n] = 0;
    if (!strcmp(w, "all") || !strcmp(w, "1") || !strcmp(w, "on")) m = CARE_FOOD | CARE_REST | CARE_AGE;
    else if (!strcmp(w, "food")) m |= CARE_FOOD;
    else if (!strcmp(w, "rest") || !strcmp(w, "sleep")) m |= CARE_REST;
    else if (!strcmp(w, "age")) m |= CARE_AGE;
    n = 0;
    if (!*p) break;
  }
  return m;
}

static bool looks_like_horse(uint64_t obj, uint8_t f[4], int32_t *age, int32_t *max_age) {
  char name[24];
  if (!scan_read(obj + HORSE_NAME, name, sizeof name) || !scan_read(obj + HORSE_AGE, age, 4) ||
      !scan_read(obj + HORSE_MAX_AGE, max_age, 4) || !scan_read(obj + HORSE_FLAGS, f, 4))
    return false;
  int n = 0;
  while (n < (int)sizeof name && name[n]) {
    if (name[n] < 32 || name[n] > 126) return false;
    n++;
  }
  return n >= 1 && n < (int)sizeof name && *age >= 0 && *age < 1000 && *max_age > 2 &&
         *max_age < 1000 && f[1] <= 1 && f[2] <= 1;
}

// Horse care with these needs (CARE_*), once, for the horses drawn now and those in the
// trailer and in this place, drawn or not. Returns how many horses it changed.
static int care_apply(int mask) {
  int changed = 0;
  // the horses drawn now, then those in the trailer and in this place, drawn or not
  uint64_t objs[64 + 128];
  int n = 0;
  for (int i = 0; i < g_nany_last && n < 64; i++) objs[n++] = g_any_last[i].key;
  int drawn = n;
  n += game_care_animals(objs + n, 128);
  for (int i = 0; i < n; i++) {
    uint64_t obj = objs[i];
    char kind[6];
    if (i >= drawn && (!scan_read(obj + HORSE_NAME, kind, sizeof kind) || memcmp(kind, "Horse", 6)))
      continue; // the trailer and places hold other animals too: horses only
    if (!obj || obj >> 63) continue; // map sprites have no object
    uint8_t f[4];
    int32_t age, max_age;
    if (!looks_like_horse(obj, f, &age, &max_age)) continue;
    uint8_t want1 = mask & CARE_FOOD ? 0 : f[1], want2 = mask & CARE_REST ? 0 : f[2];
    bool did = false;
    if (want1 != f[1] || want2 != f[2]) {
      f[1] = want1;
      f[2] = want2;
      int32_t v;
      memcpy(&v, f, 4);
      did = scan_write_i32(obj + HORSE_FLAGS, v);
    }
    if (mask & CARE_AGE && age > max_age - 2) did |= scan_write_i32(obj + HORSE_AGE, max_age - 2);
    changed += did;
  }
  return changed;
}

static void care_for_horses(void) {
  if (!g_care || hmp_frame() % 10) return;
  care_apply(g_care);
}

int race_care_now(int mask) {
  int n = care_apply(mask);
  hmp_log("care: once, %d horse%s", n, n == 1 ? "" : "s");
  return n;
}

void race_log_horses(void) {
  for (int i = 0; i < g_nany_last; i++) {
    const AnyHorse *a = &g_any_last[i];
    if (a->key >> 63) continue; // map sprites have no object
    hmp_log("horse object %llx at %.0f,%.0f..%.0f,%.0f px", (unsigned long long)a->key, a->x0,
            a->y0, a->x1, a->y1);
  }
}

uint64_t race_horse_at(float px, float py, float box[4]) {
  uint64_t key = 0;
  float best = 1e30f;
  for (int i = 0; i < g_nany_last; i++) {
    const AnyHorse *a = &g_any_last[i];
    if (!a->key || a->key >> 63) continue; // map sprites have no object
    const float m = 4; // a little room round its parts
    if (px < a->x0 - m || px > a->x1 + m || py < a->y0 - m || py > a->y1 + m) continue;
    float area = (a->x1 - a->x0) * (a->y1 - a->y0); // the smallest of horses one behind another
    if (area < best) {
      best = area;
      key = a->key;
      box[0] = a->x0, box[1] = a->y0, box[2] = a->x1, box[3] = a->y1;
    }
  }
  return key;
}

bool race_nearest_horse(float px, float py, float *cx, float *cy) {
  float best = 1e30f;
  for (int i = 0; i < g_nany_last; i++) {
    const AnyHorse *a = &g_any_last[i];
    float x = (a->x0 + a->x1) / 2, y = (a->y0 + a->y1) / 2;
    if (x < 0 || y < 0 || x > 2 * px || y > 2 * py) continue; // off screen (px, py: centre)
    float d = (x - px) * (x - px) + (y - py) * (y - py);
    if (d < best) {
      best = d;
      *cx = x;
      *cy = y;
    }
  }
  return best < 1e30f;
}
