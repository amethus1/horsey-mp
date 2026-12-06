// The other players on the map: see map.h.
//
// The player's truck (with its horse trailer) is drawn by one game function, from
// MAP_TRUCK (0x450c8): two draws, the body and the wheels, flipped by their vertices
// when it faces left. We copy those draws (vertices relative to the truck, texture by
// pixel hash) and send them with the truck's world position, read from the game:
// Crispr+1202e8 -> game, game+0x2f8 -> truck, truck+0x28 = x, y (its centre). The
// camera's top-left corner is game+0xfc, +0x100; the view is 320 world px wide.
// Other players' trucks are drawn right after ours, so they sit in the world under
// the game's UI, using our own copy of the same sprite sheet.
#include "map.h"

#include "font.h"
#include "game.h"
#include "hmp.h"
#include "worldmap.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int hmp_game_frames(uint32_t *out, uintptr_t *fp, int max); // hook.c
uintptr_t hmp_game_base(void);                               // hook.c
uint64_t hmp_tex_hash(const SDL_Texture *t);                 // hook.c
SDL_Texture *hmp_tex_by_hash(uint64_t hash);                 // hook.c

#define VIEW_W 320.0f
#define MAX_CALLS 4
#define MAX_VERTS 6
#define MAX_REMOTE 8
#define RING 8
#define INTERP_MS 100.0
#define TILE 32.0f

typedef struct {
  uint64_t tex;
  uint8_t nv;
  uint8_t rgba[4];
  float v[MAX_VERTS][4]; // dx, dy (world px from the truck's centre), u, v
} Call;

typedef struct {
  bool on_map;
  float x, y;
  int ncalls;
  Call call[MAX_CALLS];
} Look;

typedef struct {
  uint32_t t; // sender's clock, ms
  Look look;
} Sample;

typedef struct {
  uint32_t id;
  bool used, shown;
  char name[24], doing[64];
  Rgba col;
  double offset; // our ms - sender ms (the smallest seen, relaxed slowly)
  bool have_offset;
  Sample ring[RING];
  int ring_n, head;
} Remote;

#pragma pack(push, 1)
typedef struct {
  uint32_t t_ms;
  float x, y;
  uint8_t on_map, ncalls, pad[2];
} WireHdr;
typedef struct {
  uint64_t tex;
  uint8_t nv, rgba[4], pad[3];
} WireCall; // then nv x (dx, dy, u, v) floats
#pragma pack(pop)

static int g_ok = -1; // the game build has MAP_TRUCK where we expect it
static bool g_enabled = true;
static uint64_t g_cur_frame = ~0ull;
static float g_cam_x, g_cam_y, g_scale;
static bool g_cam_ok;
static float g_pos_x, g_pos_y; // my truck (world)
static bool g_pos_ok;
static Look g_me;      // this frame, being filled
static Look g_me_last; // the last frame it was seen on the map
static bool g_on_now;  // seen on the map in the last frame
static bool g_in_truck, g_drawn; // drawing our truck now; the others are in
static double g_moved_ms;
static float g_moved_x, g_moved_y;
static Remote g_rem[MAX_REMOTE];
static SDL_FRect g_box[MAX_REMOTE]; // each remote truck on screen this frame (w 0: not)
static float g_mx = -1, g_my = -1;  // the mouse, output px

static double ms_now(void) { return (double)SDL_GetTicksNS() / 1e6; }

static bool build_ok(void) {
#if defined(_WIN32)
  if (g_ok < 0) {
    g_ok = game_build_known();
    if (g_ok) hmp_log("map: game build recognised");
  }
  return g_ok == 1;
#elif !defined(__aarch64__)
  // the offsets are the Apple-silicon game's (one instruction is checked, which other
  // builds' code could match by chance): off on every other build
  if (g_ok < 0) hmp_log("map: the map offsets are for the Apple-silicon game, no trucks on the map");
  g_ok = 0;
  return false;
#endif
  if (g_ok >= 0) return g_ok == 1;
  uintptr_t base = hmp_game_base();
  uint32_t ins = 0;
  // a call (BL, or BLR: the truck is drawn through a virtual call)
  g_ok = base && scan_read(base + MAP_TRUCK - 4, &ins, 4) &&
         ((ins >> 26) == 0x25 || (ins & 0xfffffc1fu) == 0xd63f0000u);
  if (!g_ok) hmp_log("map: game build not recognised, no trucks on the map");
  return g_ok == 1;
}

static bool finite_in(float v, float lim) { return isfinite(v) && fabsf(v) <= lim; }

static bool read_f2(const char *path, float *a, float *b) {
  uint64_t addr;
  float v[2];
  if (!scan_resolve(path, &addr) || !scan_read(addr, v, 8)) return false;
  if (!finite_in(v[0], 1e6f) || !finite_in(v[1], 1e6f)) return false;
  *a = v[0];
  *b = v[1];
  return true;
}

static void new_frame(SDL_Renderer *r) {
  g_on_now = g_me.on_map;
  if (g_me.on_map) {
    g_me_last = g_me;
    if (hypotf(g_me.x - g_moved_x, g_me.y - g_moved_y) > 0.5f) {
      g_moved_x = g_me.x;
      g_moved_y = g_me.y;
      g_moved_ms = ms_now();
    }
  }
  memset(&g_me, 0, sizeof g_me);
  g_in_truck = g_drawn = false;
  int w = 0, h = 0;
  SDL_GetCurrentRenderOutputSize(r, &w, &h);
  g_scale = w > 0 ? (float)w / VIEW_W * wm_zoom_now() : 0; // wider: the balloon's view, or the mod's
  g_cam_ok = g_scale > 0 && read_f2(PATH_CAMERA, &g_cam_x, &g_cam_y);
  g_pos_ok = read_f2(PATH_TRUCK_XY, &g_pos_x, &g_pos_y);
}

// ---------------------------------------------------------------- the others

static Remote *remote(uint32_t id, bool create) {
  for (int i = 0; i < MAX_REMOTE; i++)
    if (g_rem[i].used && g_rem[i].id == id) return &g_rem[i];
  if (!create) return NULL;
  for (int i = 0; i < MAX_REMOTE; i++)
    if (!g_rem[i].used) {
      memset(&g_rem[i], 0, sizeof g_rem[i]);
      g_rem[i].used = true;
      g_rem[i].id = id;
      return &g_rem[i];
    }
  return NULL;
}

// Where a player's truck is now (a little in the past, smoothed between packets).
static bool sample(const Remote *p, Look *out, bool *moving) {
  if (!p->ring_n || !p->have_offset) return false;
  double t = ms_now() - p->offset - INTERP_MS; // in the sender's clock
  const Sample *newer = NULL, *older = NULL;
  for (int i = 0; i < p->ring_n; i++) {
    const Sample *s = &p->ring[(p->head - 1 - i + 2 * RING) % RING];
    if ((double)s->t <= t) {
      older = s;
      break;
    }
    newer = s;
  }
  *moving = false;
  if (!older) {
    *out = newer->look;
    return true;
  }
  if (!newer) {
    *out = older->look;
    // still moving if it went somewhere in the last second
    for (int i = 1; i < p->ring_n; i++) {
      const Sample *s = &p->ring[(p->head - 1 - i + 2 * RING) % RING];
      if (t - (double)s->t > 1000) break;
      if (hypotf(s->look.x - older->look.x, s->look.y - older->look.y) > 0.5f) *moving = true;
    }
    return true;
  }
  *out = newer->look;
  float dx = newer->look.x - older->look.x, dy = newer->look.y - older->look.y;
  *moving = dx * dx + dy * dy > 0.01f;
  if (older->look.on_map && newer->look.on_map && dx * dx + dy * dy < 100.0f * 100.0f) {
    double span = (double)newer->t - (double)older->t;
    float a = span > 0 ? (float)((t - (double)older->t) / span) : 1.0f;
    out->x = older->look.x + dx * a;
    out->y = older->look.y + dy * a;
  }
  return true;
}

static void draw_look(SDL_Renderer *r, const Look *L) {
  for (int c = 0; c < L->ncalls; c++) {
    const Call *k = &L->call[c];
    SDL_Texture *t = hmp_tex_by_hash(k->tex);
    if (!t) continue;
    float xy[MAX_VERTS * 2], uv[MAX_VERTS * 2];
    SDL_FColor col[MAX_VERTS];
    for (int v = 0; v < k->nv; v++) {
      xy[2 * v] = (L->x + k->v[v][0] - g_cam_x) * g_scale;
      xy[2 * v + 1] = (L->y + k->v[v][1] - g_cam_y) * g_scale;
      uv[2 * v] = k->v[v][2];
      uv[2 * v + 1] = k->v[v][3];
      col[v] = (SDL_FColor){k->rgba[0] / 255.0f, k->rgba[1] / 255.0f, k->rgba[2] / 255.0f,
                            k->rgba[3] / 255.0f * (L->on_map ? 1.0f : 0.55f)}; // parked: see-through
    }
    SDL_RenderGeometryRaw(r, t, xy, 8, col, (int)sizeof(SDL_FColor), uv, 8, k->nv, NULL, 0, 0);
  }
}

static void draw_trucks(SDL_Renderer *r) {
  g_drawn = true;
  if (!g_enabled || !g_cam_ok) return;
  Uint8 cr, cg, cb, ca;
  SDL_BlendMode blend;
  SDL_GetRenderDrawColor(r, &cr, &cg, &cb, &ca);
  SDL_GetRenderDrawBlendMode(r, &blend);
  int w = 0, h = 0;
  SDL_GetCurrentRenderOutputSize(r, &w, &h);
  for (int i = 0; i < MAX_REMOTE; i++) {
    const Remote *p = &g_rem[i];
    Look L;
    bool moving;
    g_box[i].w = 0;
    if (!p->used || !p->shown || !sample(p, &L, &moving) || !L.ncalls) continue;
    float sx = (L.x - g_cam_x) * g_scale, sy = (L.y - g_cam_y) * g_scale, m = 30 * g_scale;
    if (sx < -m || sx > (float)w + m || sy < -m || sy > (float)h + m) continue;
    draw_look(r, &L);
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    for (int c = 0; c < L.ncalls; c++)
      for (int v = 0; v < L.call[c].nv; v++) {
        float vx = (L.x + L.call[c].v[v][0] - g_cam_x) * g_scale, vy = (L.y + L.call[c].v[v][1] - g_cam_y) * g_scale;
        x0 = fminf(x0, vx), x1 = fmaxf(x1, vx), y0 = fminf(y0, vy), y1 = fmaxf(y1, vy);
      }
    g_box[i] = (SDL_FRect){x0, y0, x1 - x0, y1 - y0};
  }
  SDL_SetRenderDrawBlendMode(r, blend);
  SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
}

static float g_panel_px[4]; // the mod's panel: x0, y0, x1, y1 in output px, as drawn on frame g_panel_at
static uint64_t g_panel_at;
void map_panel_at(float x0, float y0, float x1, float y1) {
  g_panel_px[0] = x0, g_panel_px[1] = y0, g_panel_px[2] = x1, g_panel_px[3] = y1;
  g_panel_at = hmp_frame();
}

float map_dodge(float x, float w, float px0, float px1, float gap, float W) {
  if (px1 <= px0 || x >= px1 + gap || x + w <= px0 - gap) return x;
  float right = px1 + gap, left = px0 - gap - w;
  bool go_right = px0 + px1 < W; // the panel is on the left
  if (go_right && right + w > W - 2 && left >= 2) go_right = false;
  else if (!go_right && left < 2 && right + w <= W - 2) go_right = true;
  if (go_right) return right + w > W - 2 ? W - 2 - w : right;
  return left < 2 ? 2 : left;
}

static SDL_FRect g_lab[MAX_REMOTE]; // labels drawn this frame, so the next go above
static int g_nlab;
static uint64_t g_lab_frame;

int map_edge_boxes(SDL_FRect *out, int max) {
  if (g_lab_frame != hmp_frame() || !out || max <= 0) return 0;
  int n = g_nlab < max ? g_nlab : max;
  memcpy(out, g_lab, sizeof out[0] * (size_t)n);
  return n;
}

// A label: a paper box with the name (and a swatch of the player's colour) and what
// they are doing under it. (cx, bottom) in output px.
static void label(SDL_Renderer *r, float cx, float bottom, const char *name, const char *doing,
                  Rgba col, bool edge) {
  float k = roundf(g_scale / 2);
  if (k < 1) k = 1;
  float pad = 3 * k, sw = 6 * k;
  float w1 = font_width(k, name) + sw + 3 * k, w2 = *doing ? font_width(k * 0.75f, doing) : 0;
  float w = (w1 > w2 ? w1 : w2) + 2 * pad, hgt = 10 * k + (*doing ? 8 * k : 0) + 2 * pad - k;
  float x = cx - w / 2, y = bottom - hgt;
  int ow = 0, oh = 0;
  SDL_GetCurrentRenderOutputSize(r, &ow, &oh);
  if (x < 2) x = 2;
  if (x + w > (float)ow - 2) x = (float)ow - 2 - w;
  if (y < 2) y = 2;
  if (y + hgt > (float)oh - 2) y = (float)oh - 2 - hgt;
  // a label at the window's edge stays clear of the open panel
  if (edge && g_panel_at + 2 >= hmp_frame() && y < g_panel_px[3] && y + hgt > g_panel_px[1])
    x = map_dodge(x, w, g_panel_px[0], g_panel_px[2], 4, (float)ow);
  // over another player's label (trucks parked together): go above it, or below it
  // when there is no room above
  float y_was = y;
  for (int dir = -1; dir <= 1; dir += 2) {
    y = y_was;
    for (int moved = 1, tries = 0; moved && tries < MAX_REMOTE; tries++) {
      moved = 0;
      for (int i = 0; i < g_nlab; i++) {
        const SDL_FRect *o = &g_lab[i];
        if (x < o->x + o->w && o->x < x + w && y < o->y + o->h && o->y < y + hgt) {
          y = dir < 0 ? o->y - hgt - k : o->y + o->h + k;
          moved = 1;
        }
      }
    }
    if (y >= 2) break;
  }
  bool pointer = !edge && y + hgt >= bottom - 1; // still right over the truck
  if (g_nlab < MAX_REMOTE) g_lab[g_nlab++] = (SDL_FRect){x, y, w, hgt};
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  // like the mod's other boxes: a warm shadow, a light face, an edge in their colour
  SDL_SetRenderDrawColor(r, 40, 30, 10, 70);
  SDL_FRect sh = {x + 2 * k, y + 2 * k, w, hgt};
  SDL_RenderFillRect(r, &sh);
  SDL_SetRenderDrawColor(r, 255, 253, 246, 248);
  SDL_FRect bg = {x, y, w, hgt};
  SDL_RenderFillRect(r, &bg);
  SDL_SetRenderDrawColor(r, col.r, col.g, col.b, 255);
  for (int i = 0; i < (k >= 2 ? 2 : 1); i++) {
    SDL_FRect e = {x + i, y + i, w - 2 * i, hgt - 2 * i};
    SDL_RenderRect(r, &e);
  }
  SDL_SetRenderDrawColor(r, col.r, col.g, col.b, 255);
  SDL_FRect s = {x + pad, y + pad + k, sw, sw};
  SDL_RenderFillRect(r, &s);
  static const uint8_t ink[4] = {30, 30, 30, 255}, dim[4] = {100, 100, 100, 255};
  font_draw(r, x + pad + sw + 3 * k, y + pad, k, ink, name);
  if (*doing) font_draw(r, x + pad, y + pad + 10 * k, k * 0.75f, dim, doing);
  // a little pointer under the box, or an arrow at its side
  SDL_SetRenderDrawColor(r, 255, 253, 246, 248);
  if (pointer) {
    for (int i = 0; i < 3; i++) {
      SDL_FRect t = {cx - (3 - i) * k, y + hgt + i * k, (float)(2 * (3 - i)) * k, k};
      SDL_RenderFillRect(r, &t);
    }
  }
}

void map_end_frame(SDL_Renderer *r) {
  if (!build_ok()) return;
  if (hmp_frame() % 1800 == 0) {
    char b[400];
    int k = snprintf(b, sizeof b, "map: me on=%d cam=%d pos=%d %.0f,%.0f calls=%d scale=%.2f;", g_me.on_map,
                     g_cam_ok, g_pos_ok, g_pos_x, g_pos_y, g_me.ncalls, (double)g_scale);
    for (int i = 0; i < MAX_REMOTE && k < 330; i++)
      if (g_rem[i].used) {
        const Sample *sm = &g_rem[i].ring[(g_rem[i].head - 1 + RING) % RING];
        k += snprintf(b + k, sizeof b - (size_t)k, " %s shown=%d n=%d at %.0f,%.0f on=%d calls=%d",
                      g_rem[i].name, g_rem[i].shown, g_rem[i].ring_n, sm->look.x, sm->look.y,
                      sm->look.on_map, sm->look.ncalls);
      }
    hmp_log("%s", b);
  }
  bool on = g_me.on_map;
  if (on && !g_drawn) draw_trucks(r);
  if (!on || !g_enabled || !g_cam_ok || !font_ready()) return;
  int w = 0, h = 0;
  SDL_GetCurrentRenderOutputSize(r, &w, &h);
  g_nlab = 0;
  g_lab_frame = hmp_frame();
  for (int i = 0; i < MAX_REMOTE; i++) {
    const Remote *p = &g_rem[i];
    Look L;
    bool moving;
    if (!p->used || !p->shown || !sample(p, &L, &moving) || !L.ncalls) continue;
    char doing[80];
    const SDL_FRect *b = &g_box[i];
    bool hover = b->w > 0 && g_mx >= b->x && g_mx < b->x + b->w && g_my >= b->y && g_my < b->y + b->h;
    if (hover) {
      snprintf(doing, sizeof doing, "click to trade");
      SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
      SDL_SetRenderDrawColor(r, 255, 200, 40, 255);
      SDL_FRect f = {b->x - 2, b->y - 2, b->w + 4, b->h + 4};
      SDL_RenderRect(r, &f);
    } else if (*p->doing) snprintf(doing, sizeof doing, "%s", p->doing);
    else snprintf(doing, sizeof doing, "%s", moving ? "driving" : "stopped");
    float top = 0;
    for (int c = 0; c < L.ncalls; c++)
      for (int v = 0; v < L.call[c].nv; v++)
        if (L.call[c].v[v][1] < top) top = L.call[c].v[v][1];
    float sx = (L.x - g_cam_x) * g_scale, sy = (L.y + top - g_cam_y) * g_scale - 3 * g_scale;
    if (sx >= 0 && sx <= (float)w && sy >= 0 && sy <= (float)h + 20 * g_scale) {
      label(r, sx, sy, p->name, doing, p->col, false);
    } else {
      // off screen: at the window's edge, towards them, with the distance in tiles
      float cx = (float)w / 2, cy = (float)h / 2, dx = sx - cx, dy = sy - cy;
      float mx = (float)w * 0.09f, my = (float)h * 0.1f;
      float f = fminf(fabsf(dx) > 1 ? (cx - mx) / fabsf(dx) : 1e9f, fabsf(dy) > 1 ? (cy - my) / fabsf(dy) : 1e9f);
      if (f > 1) f = 1;
      float ex = cx + dx * f, ey = cy + dy * f;
      float dist = g_pos_ok ? hypotf(L.x - g_pos_x, L.y - g_pos_y) / TILE : 0;
      const char *arrow = fabsf(dx) * 0.5625f >= fabsf(dy) ? (dx < 0 ? "<" : ">") : (dy < 0 ? "^" : "v");
      char nm[64];
      if (*arrow == '<' || *arrow == '^') snprintf(nm, sizeof nm, "%s %s  %.0f", arrow, p->name, dist);
      else snprintf(nm, sizeof nm, "%s  %.0f %s", p->name, dist, arrow);
      label(r, ex, ey, nm, doing, p->col, true);
    }
  }
}

// ---------------------------------------------------------------- draw hook

void map_on_geometry(SDL_Renderer *r, SDL_Texture *t, const float *xy, int xy_stride,
                     const SDL_FColor *color, int color_stride, const float *uv, int uv_stride,
                     int nv) {
  if (!xy || nv <= 0 || !build_ok()) return;
  uint64_t f = hmp_frame();
  if (f != g_cur_frame) {
    g_cur_frame = f;
    new_frame(r);
  }
  uint32_t ra[8];
  int n = hmp_game_frames(ra, NULL, 8);
  bool truck = false;
  for (int i = 0; i < n; i++) truck |= ra[i] == MAP_TRUCK;
  if (!truck) {
    if (g_in_truck && !g_drawn) draw_trucks(r); // our truck is done: the others next
    g_in_truck = false;
    return;
  }
  g_in_truck = true;
  if (!g_cam_ok || !g_pos_ok || !t || !uv || nv > MAX_VERTS || g_me.ncalls >= MAX_CALLS) return;
  g_me.on_map = true;
  g_me.x = g_pos_x;
  g_me.y = g_pos_y;
  Call *c = &g_me.call[g_me.ncalls++];
  c->tex = hmp_tex_hash(t);
  c->nv = (uint8_t)nv;
  if (color) {
    c->rgba[0] = (uint8_t)(fminf(fmaxf(color->r, 0), 1) * 255);
    c->rgba[1] = (uint8_t)(fminf(fmaxf(color->g, 0), 1) * 255);
    c->rgba[2] = (uint8_t)(fminf(fmaxf(color->b, 0), 1) * 255);
    c->rgba[3] = (uint8_t)(fminf(fmaxf(color->a, 0), 1) * 255);
  } else {
    memset(c->rgba, 255, 4);
  }
  (void)color_stride;
  for (int i = 0; i < nv; i++) {
    const float *p = (const float *)((const char *)xy + (size_t)i * (size_t)xy_stride);
    const float *q = (const float *)((const char *)uv + (size_t)i * (size_t)uv_stride);
    c->v[i][0] = p[0] / g_scale + g_cam_x - g_pos_x;
    c->v[i][1] = p[1] / g_scale + g_cam_y - g_pos_y;
    c->v[i][2] = q[0];
    c->v[i][3] = q[1];
  }
}

void map_set_enabled(bool on) { g_enabled = on; }

int map_others(MapOther *out, int max) {
  int n = 0;
  for (int i = 0; i < MAX_REMOTE && n < max; i++) {
    const Remote *p = &g_rem[i];
    Look L;
    bool moving;
    if (!p->used || !p->shown || !sample(p, &L, &moving) || !(L.x > 0) || !(L.y > 0)) continue;
    snprintf(out[n].name, sizeof out[n].name, "%s", p->name);
    out[n].col = p->col;
    out[n].x = L.x, out[n].y = L.y;
    out[n].on_map = L.on_map;
    n++;
  }
  return n;
}

uint32_t map_truck_at(float px, float py) {
  if (!g_on_now || !g_enabled) return 0;
  for (int i = 0; i < MAX_REMOTE; i++) {
    const SDL_FRect *b = &g_box[i];
    if (g_rem[i].used && g_rem[i].shown && b->w > 0 && px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
      return g_rem[i].id;
  }
  return 0;
}

void map_mouse(float px, float py) {
  g_mx = px;
  g_my = py;
}
bool map_on_now(void) { return g_on_now; }
bool map_moving(void) { return g_on_now && ms_now() - g_moved_ms < 1000; }

// ---------------------------------------------------------------- network

int map_encode(uint8_t *buf, int cap, uint32_t t_ms) {
  const Look *L = &g_me_last;
  if (!L->ncalls) return 0; // never seen on the map yet
  size_t o = 0;
  WireHdr h = {t_ms, L->x, L->y, (uint8_t)g_on_now, (uint8_t)L->ncalls, {0}};
  if ((int)sizeof h > cap) return -1;
  memcpy(buf, &h, sizeof h);
  o += sizeof h;
  for (int i = 0; i < L->ncalls; i++) {
    const Call *c = &L->call[i];
    WireCall wc;
    memset(&wc, 0, sizeof wc);
    wc.tex = c->tex;
    wc.nv = c->nv;
    memcpy(wc.rgba, c->rgba, 4);
    if (o + sizeof wc + (size_t)c->nv * 16 > (size_t)cap) return -1;
    memcpy(buf + o, &wc, sizeof wc);
    o += sizeof wc;
    memcpy(buf + o, c->v, (size_t)c->nv * 16);
    o += (size_t)c->nv * 16;
  }
  return (int)o;
}

// Everything here comes from the network: check every length and value.
bool map_decode(uint32_t id, const uint8_t *buf, int len) {
  WireHdr h;
  if (len < (int)sizeof h) return false;
  memcpy(&h, buf, sizeof h);
  if (h.on_map > 1 || h.ncalls > MAX_CALLS || !finite_in(h.x, 1e6f) || !finite_in(h.y, 1e6f))
    return false;
  Sample s;
  memset(&s, 0, sizeof s);
  s.t = h.t_ms;
  s.look.on_map = h.on_map;
  s.look.x = h.x;
  s.look.y = h.y;
  size_t o = sizeof h;
  for (int i = 0; i < h.ncalls; i++) {
    WireCall wc;
    if ((size_t)len < o + sizeof wc) return false;
    memcpy(&wc, buf + o, sizeof wc);
    o += sizeof wc;
    if (wc.nv < 3 || wc.nv > MAX_VERTS || (size_t)len < o + (size_t)wc.nv * 16) return false;
    Call *c = &s.look.call[i];
    c->tex = wc.tex;
    c->nv = wc.nv;
    memcpy(c->rgba, wc.rgba, 4);
    memcpy(c->v, buf + o, (size_t)wc.nv * 16);
    o += (size_t)wc.nv * 16;
    for (int k = 0; k < c->nv; k++)
      if (!finite_in(c->v[k][0], 64) || !finite_in(c->v[k][1], 64) || !finite_in(c->v[k][2], 2) ||
          !finite_in(c->v[k][3], 2))
        return false;
  }
  s.look.ncalls = h.ncalls;
  Remote *p = remote(id, true);
  if (!p) return false;
  if (p->ring_n) { // skip a late packet; a restarted game starts its clock again
    const Sample *last = &p->ring[(p->head - 1 + RING) % RING];
    if (s.t <= last->t && last->t - s.t < 60000) return true;
    if (s.t < last->t) p->ring_n = 0, p->have_offset = false;
  }
  double off = ms_now() - (double)s.t;
  if (!p->have_offset || off < p->offset) p->offset = off;
  else p->offset += 0.05; // drift up slowly in case the clocks drift apart
  p->have_offset = true;
  p->ring[p->head] = s;
  p->head = (p->head + 1) % RING;
  if (p->ring_n < RING) p->ring_n++;
  return true;
}

void map_begin_players(void) {
  for (int i = 0; i < MAX_REMOTE; i++) g_rem[i].shown = false;
}

void map_player(uint32_t id, const char *name, const char *doing, Rgba col) {
  Remote *p = remote(id, false);
  if (!p) return;
  p->shown = true;
  snprintf(p->name, sizeof p->name, "%s", name);
  snprintf(p->doing, sizeof p->doing, "%s", doing);
  p->col = col;
}
