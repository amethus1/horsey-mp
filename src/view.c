// What the mod draws itself: the shared race and the multiplayer panel's widgets.
// See view.h. The race copies the game's own race screen: the colours, sizes and
// positions below were read from the game's draw calls (build 27098912), and the
// grandstand, post and sign come from the game's own sprite sheet.
#include "view.h"

#include "font.h"
#include "hmp.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

SDL_Texture *hmp_tex_by_hash(uint64_t hash); // hook.c

#define SHEET_HASH 0x984a0e5122ac5556ull // 512x512 sprite sheet
#define FONT_HASH 0xe5558039e05255f7ull  // 128x128 font with the cloth numbers

static SDL_Renderer *g_r;
static float g_s;   // output px per world unit
static float g_cam; // track x of the left edge
static int g_lanes; // lanes in the race drawn

static SDL_FColor fcol(Rgba c) {
  return (SDL_FColor){c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f};
}
static Rgba rgbf(float r, float g, float b) {
  return (Rgba){(uint8_t)lrintf(r * 255), (uint8_t)lrintf(g * 255), (uint8_t)lrintf(b * 255), 255};
}

// A quad in world units (x scrolls with the camera unless fixed).
static void quad(SDL_Texture *t, float x0, float y0, float x1, float y1, float u0, float v0,
                 float u1, float v1, Rgba c, bool fixed) {
  float ox = fixed ? 0 : g_cam;
  float X0 = (x0 - ox) * g_s, X1 = (x1 - ox) * g_s, Y0 = y0 * g_s, Y1 = y1 * g_s;
  float xy[12] = {X0, Y0, X1, Y0, X0, Y1, X1, Y0, X0, Y1, X1, Y1};
  float uv[12] = {u0, v0, u1, v0, u0, v1, u1, v0, u0, v1, u1, v1};
  SDL_FColor col[6];
  for (int i = 0; i < 6; i++) col[i] = fcol(c);
  SDL_RenderGeometryRaw(g_r, t, xy, 8, col, sizeof(SDL_FColor), t ? uv : NULL, 8, 6, NULL, 0, 0);
}

static void rect(float x0, float y0, float x1, float y1, Rgba c) {
  quad(NULL, x0, y0, x1, y1, 0, 0, 0, 0, c, false);
}

static void sprite(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
                   Rgba c) {
  SDL_Texture *sheet = hmp_tex_by_hash(SHEET_HASH);
  if (sheet) quad(sheet, x0, y0, x1, y1, u0, v0, u1, v1, c, false);
  else rect(x0, y0, x1, y1, c);
}

// Text in output pixels: the game's own font when it is there, else SDL's 8x8 debug
// font; h = height of a capital in px.
static float text_px(float x, float y, float h, Rgba c, const char *s) {
  if (font_ready()) {
    uint8_t col[4] = {c.r, c.g, c.b, c.a};
    return font_draw(g_r, x, y, h / FONT_CAP, col, s);
  }
  float k = h / 8.0f;
  float sx, sy;
  SDL_GetRenderScale(g_r, &sx, &sy);
  SDL_SetRenderScale(g_r, k, k);
  SDL_SetRenderDrawColor(g_r, c.r, c.g, c.b, c.a);
  SDL_RenderDebugText(g_r, x / k, y / k, s);
  SDL_SetRenderScale(g_r, sx, sy);
  return (float)strlen(s) * h;
}

float view_track_x(float progress) {
  return TRACK_START_X + progress * (TRACK_FINISH_X - TRACK_START_X);
}

// A horse with its anchor at (ax, ground) output px, s output px per world unit, the
// number on its cloth shown as `number` (1..5; anything else: its own).
static void draw_pose(const HorsePose *h, float ax, float ground, float s, int number) {
  static float xy[POSE_MAX_VERTS * 2];
  static SDL_FColor col[POSE_MAX_VERTS];
  int n = 0;
  for (int i = 0; i < h->ncalls; i++) {
    const PoseCall *c = &h->call[i];
    if (c->kind == POSE_DIGIT) continue;
    SDL_FColor fc = fcol(c->col);
    for (int k = 0; k < c->nv && n < POSE_MAX_VERTS; k++, n++) {
      xy[n * 2] = ax + h->xy[c->first + k][0] * s;
      xy[n * 2 + 1] = ground + h->xy[c->first + k][1] * s;
      col[n] = fc;
    }
  }
  n -= n % 3;
  if (n) SDL_RenderGeometryRaw(g_r, NULL, xy, 8, col, sizeof(SDL_FColor), NULL, 0, n, NULL, 0, 0);

  // The number on the cloth: the game's glyph for this lane (the digits are one
  // column of the font, 12 px apart, "1" at v = 59/128).
  SDL_Texture *font = hmp_tex_by_hash(FONT_HASH);
  if (!font) return;
  for (int i = 0; i < h->ncalls; i++) {
    const PoseCall *c = &h->call[i];
    if (c->kind != POSE_DIGIT || c->nv > 12) continue;
    float vmin = 1;
    for (int k = 0; k < c->nv; k++)
      if (h->uv[c->first + k][1] < vmin) vmin = h->uv[c->first + k][1];
    int digit = (int)lrintf((vmin * 128.0f - 59.0f) / 12.0f) + 1;
    float dxy[24], duv[24];
    SDL_FColor dc[12];
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int k = 0; k < c->nv; k++) {
      dxy[k * 2] = ax + h->xy[c->first + k][0] * s;
      dxy[k * 2 + 1] = ground + h->xy[c->first + k][1] * s;
      x0 = fminf(x0, dxy[k * 2]);
      x1 = fmaxf(x1, dxy[k * 2]);
      y0 = fminf(y0, dxy[k * 2 + 1]);
      y1 = fmaxf(y1, dxy[k * 2 + 1]);
      dc[k] = fcol(c->col);
    }
    if (number > 5 && number <= 9 && font_ready()) {
      // the cloth font's digits end at 5: 6 to 9 in the UI font, in the digit's place
      char d[2] = {(char)('0' + number), 0};
      float k = (y1 - y0) / FONT_CAP * 0.8f;
      uint8_t col[4] = {c->col.r, c->col.g, c->col.b, c->col.a};
      font_draw(g_r, (x0 + x1) / 2 - font_width(k, d) / 2, y0 + (y1 - y0) * 0.1f, k, col, d);
      continue;
    }
    int want = number >= 1 && number <= 5 ? number : digit;
    float dv = (float)(want - digit) * 12.0f / 128.0f;
    for (int k = 0; k < c->nv; k++) {
      duv[k * 2] = h->uv[c->first + k][0];
      duv[k * 2 + 1] = h->uv[c->first + k][1] + dv;
    }
    SDL_RenderGeometryRaw(g_r, font, dxy, 8, dc, sizeof(SDL_FColor), duv, 8, c->nv, NULL, 0, 0);
  }
}

static void draw_horse(const HorsePose *h, int lane) {
  float ax = view_track_x(h->progress) - g_cam;
  draw_pose(h, ax * g_s, track_lane_ground(lane, g_lanes) * g_s, g_s, lane + 1);
}

void view_horse(SDL_Renderer *r, const HorsePose *h, float ax, float ground, float s, int number) {
  g_r = r;
  SDL_BlendMode blend;
  SDL_GetRenderDrawBlendMode(r, &blend);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  draw_pose(h, ax, ground, s, number);
  SDL_SetRenderDrawBlendMode(r, blend);
}

void view_lane_band(int lane, int lanes, float *top, float *bottom) {
  int n = lanes > 4 ? lanes : 4;
  *bottom = track_lane_ground(lane, n);
  *top = *bottom - track_lane_pitch(n);
}

static const char *place_str(int p) {
  static const char *s[] = {"", "1st", "2nd", "3rd", "4th", "5th", "6th", "7th", "8th"};
  return p >= 0 && p <= 8 ? s[p] : "";
}

static Rgba place_col(int p) {
  switch (p) {
  case 1: return rgbf(0.27f, 0.38f, 0.91f);
  case 2: return rgbf(0.91f, 0.23f, 0.34f);
  case 3: return rgbf(0.16f, 0.62f, 0.25f);
  default: return rgbf(0.45f, 0.45f, 0.45f);
  }
}

void view_race(SDL_Renderer *r, int out_w, int out_h, const RaceView *v) {
  g_r = r;
  g_s = (float)out_w / 320.0f;
  g_cam = v->cam_x;
  g_lanes = v->lanes > 4 ? v->lanes : 4;
  float view_w = 320.0f, view_h = (float)out_h / g_s;
  SDL_BlendMode blend;
  SDL_GetRenderDrawBlendMode(r, &blend);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);

  Rgba white = {255, 255, 255, 255};
  quad(NULL, 0, 0, view_w, 32, 0, 0, 0, 0, rgbf(0.51f, 0.84f, 1.00f), true); // sky
  quad(NULL, 0, 32, view_w, view_h, 0, 0, 0, 0, rgbf(0.69f, 1.00f, 0.49f), true); // grass
  for (int i = 0; i < g_lanes; i++) {
    float gy = track_lane_ground(i, g_lanes);
    rect(0, gy, 752, gy + 1, rgbf(0.85f, 0.86f, 0.19f));
  }
  rect(TRACK_START_X, 32, TRACK_START_X + 4, 152, white);
  sprite(84, 2, 173, 32, 0.7168f, 0.2383f, 0.8906f, 0.2969f, white); // grandstands
  sprite(484, 2, 573, 32, 0.7168f, 0.2383f, 0.8906f, 0.2969f, white);
  // "8 FURLONG" sign
  Rgba wood = rgbf(0.86f, 0.47f, 0.19f), leg = rgbf(0.48f, 0.25f, 0.00f);
  sprite(215, 22, 219, 29, 0.3984f, 0.2695f, 0.4062f, 0.2832f, wood);
  sprite(258, 22, 262, 29, 0.4062f, 0.2695f, 0.4141f, 0.2832f, wood);
  rect(218, 22, 259, 29, wood);
  rect(222, 29, 225, 32, leg);
  rect(251, 29, 254, 32, leg);
  sprite(218, 23, 222, 28, 0.3789f, 0.2695f, 0.3867f, 0.2793f, white);
  sprite(225, 23, 258, 28, 0.3984f, 0.2852f, 0.4629f, 0.2949f, white);
  rect(368, 32, 369, 152, white); // distance markers
  rect(480, 32, 481, 152, white);
  rect(TRACK_FINISH_X, 32, TRACK_FINISH_X + 4, 152, white);
  sprite(TRACK_FINISH_X - 4, 4, TRACK_FINISH_X + 8, 32, 0.6875f, 0.2383f, 0.7109f, 0.2930f, white);
  // fence
  Rgba fence = rgbf(0.84f, 0.49f, 0.43f);
  rect(-21, 159, g_cam + view_w + 4, 163, fence);
  float first = -21 + 58.0f * floorf((g_cam - 4 + 21) / 58.0f);
  for (float x = first; x < g_cam + view_w; x += 58) rect(x, 162, x + 4, 182, fence);

  for (int i = 0; i < RACE_LANES; i++)
    if (v->lane[i].used && v->lane[i].pose && v->lane[i].pose->valid) draw_horse(v->lane[i].pose, i);

  // name tags in each lane's top-left corner, places by the post (screen-fixed)
  for (int i = 0; i < RACE_LANES; i++) {
    const ViewLane *L = &v->lane[i];
    if (!L->used) continue;
    float pitch = track_lane_pitch(g_lanes); // world units between lanes
    float h = pitch < 20.0f ? 4.0f : 5.0f;
    float top = track_lane_ground(i, g_lanes) - pitch + 2.0f;
    char tag[48]; // "<" when the horse has dropped behind the camera
    bool behind = L->pose && L->pose->valid && view_track_x(L->pose->progress) + 30.0f < g_cam;
    snprintf(tag, sizeof tag, "%s%s", behind ? "< " : "", L->name);
    // the tag as wide as its text (world units); mine tinted blue
    float w = (font_ready() ? font_width(h * g_s / FONT_CAP, tag) : (float)strlen(tag) * h * g_s) / g_s;
    Rgba bg = L->mine ? (Rgba){205, 232, 255, 225} : (Rgba){255, 255, 255, 200};
    quad(NULL, 2, top, 2 + w + 4, top + h + 3, 0, 0, 0, 0, bg, true);
    text_px(4.0f * g_s, (top + 1.5f) * g_s, h * g_s, L->col, tag);
    if (L->backed) { // my bet is on it: a gold "$"
      float bx = 2 + w + 5, bw = (font_ready() ? font_width(h * g_s / FONT_CAP, "$") / g_s : h) + 3;
      quad(NULL, bx, top, bx + bw, top + h + 3, 0, 0, 0, 0, (Rgba){240, 180, 30, 235}, true);
      text_px((bx + 1.5f) * g_s, (top + 1.5f) * g_s, h * g_s, (Rgba){255, 255, 255, 255}, "$");
    }
    if (L->place) {
      float px = (TRACK_FINISH_X + 8 - g_cam) * g_s;
      float py = (track_lane_ground(i, g_lanes) - (pitch < 20.0f ? pitch - 2.0f : 20.0f)) * g_s;
      float bigh = (pitch < 20.0f ? 7.0f : 9.0f) * g_s, d = 0.6f * g_s;
      text_px(px + d, py + d, bigh, (Rgba){255, 255, 255, 200}, place_str(L->place)); // a light edge
      float tw = text_px(px, py, bigh, place_col(L->place), place_str(L->place));
      char t[32];
      if (L->frames >= 0) snprintf(t, sizeof t, "%.2fs", (double)L->frames / 60.0);
      else snprintf(t, sizeof t, "DNF");
      text_px(px + tw + 2 * g_s, py + 3 * g_s, 4.0f * g_s, rgbf(0.2f, 0.2f, 0.2f), t);
    }
  }
  SDL_SetRenderDrawBlendMode(r, blend);
}

// ---------------------------------------------------------------- UI widgets

static float g_ui;              // output px per UI unit
static int g_ui_w, g_ui_h;      // output size
static bool g_click;
static float g_click_x, g_click_y; // UI units
static float g_mouse_x = -1, g_mouse_y = -1; // UI units
static float g_mouse_px = -1, g_mouse_py = -1; // output px (set by ui_mouse)
static bool g_dry;
static bool g_clip_on;           // ui_clip: clicks and hovers only inside
static float g_cx0, g_cy0, g_cx1, g_cy1;
static bool g_clip_had;          // the game's own clip, put back by ui_unclip
static SDL_Rect g_clip_old;
static char g_tip[400];

// The game's colours (its menus, build 27098912).
#define GAME_BLUE ((Rgba){48, 162, 219, 255})
#define GAME_GREEN ((Rgba){54, 200, 69, 255})

static int g_ui_pref; // 0 by the window's size, else 1..3
void ui_set_size(int k) { g_ui_pref = k >= 0 && k <= 3 ? k : 0; }
int ui_size(void) { return g_ui_pref; }
float ui_scale(void) { return g_ui; }
float ui_width(void) { return (float)g_ui_w / g_ui; }
float ui_height(void) { return (float)g_ui_h / g_ui; }
void ui_set_dry(bool dry) { g_dry = dry; }
bool ui_dry(void) { return g_dry; }

void ui_begin(SDL_Renderer *r, int out_w, int out_h, bool clicked, float click_x, float click_y) {
  g_r = r;
  g_ui_w = out_w;
  g_ui_h = out_h;
  g_ui = out_h >= 1400 ? 3.0f : (out_h >= 700 ? 2.0f : 1.0f);
  if (g_ui_pref >= 1 && g_ui_pref <= 3) { // the player's size, as far as the panel still fits
    g_ui = (float)g_ui_pref;
    while (g_ui > 1 && (float)out_h / g_ui < 240) g_ui -= 1;
  }
  g_click = clicked;
  g_click_x = click_x / g_ui;
  g_click_y = click_y / g_ui;
  g_mouse_x = g_mouse_px / g_ui;
  g_mouse_y = g_mouse_py / g_ui;
  g_dry = false;
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
}

void ui_end(void) {
  if (g_clip_on) ui_unclip();
  g_click = false;
  g_dry = false;
}

static bool in_clip(float x, float y) {
  return !g_clip_on || (x >= g_cx0 && x < g_cx1 && y >= g_cy0 && y < g_cy1);
}

void ui_rect(float x, float y, float w, float h, Rgba c) {
  if (g_dry || w <= 0 || h <= 0) return;
  SDL_FRect fr = {x * g_ui, y * g_ui, w * g_ui, h * g_ui};
  SDL_SetRenderDrawColor(g_r, c.r, c.g, c.b, c.a);
  SDL_RenderFillRect(g_r, &fr);
}

float ui_text_w(float size, const char *s) {
  return font_ready() ? font_width(size / FONT_CAP, s) : (float)strlen(s) * size;
}

void ui_mouse(float px, float py) {
  g_mouse_px = px;
  g_mouse_py = py;
}

bool ui_hover(float x, float y, float w, float h) {
  return g_mouse_x >= x && g_mouse_x < x + w && g_mouse_y >= y && g_mouse_y < y + h &&
         in_clip(g_mouse_x, g_mouse_y);
}

static bool clicked_in(float x, float y, float w, float h) {
  return !g_dry && g_click && g_click_x >= x && g_click_x < x + w && g_click_y >= y &&
         g_click_y < y + h && in_clip(g_click_x, g_click_y);
}

bool ui_area(float x, float y, float w, float h) {
  bool hit = clicked_in(x, y, w, h);
  if (hit) g_click = false;
  return hit;
}

void ui_frame(float x, float y, float w, float h, float t, Rgba c) {
  ui_rect(x, y, w, t, c);
  ui_rect(x, y + h - t, w, t, c);
  ui_rect(x, y, t, h, c);
  ui_rect(x + w - t, y, t, h, c);
}

static float text_ui(float x, float y, float size, Rgba c, const char *s) {
  if (g_dry) return ui_text_w(size, s);
  return text_px(x * g_ui, y * g_ui, size * g_ui, c, s) / g_ui;
}

float ui_text(float x, float y, float size, Rgba c, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  return text_ui(x, y, size, c, buf);
}

float ui_text_shadow(float x, float y, float size, Rgba c, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  float d = size / 12.0f < 0.5f ? 0.5f : size / 12.0f;
  text_ui(x + d, y + d, size, (Rgba){20, 14, 6, (uint8_t)(c.a * 0.7f)}, buf);
  return text_ui(x, y, size, c, buf);
}

// s cut short to fit max_w, with "..": into out.
static void fit(char *out, size_t n, float size, float max_w, const char *s) {
  snprintf(out, n, "%s", s);
  if (ui_text_w(size, out) <= max_w) return;
  size_t len = strlen(out);
  while (len > 0) {
    out[--len] = 0;
    while (len > 0 && out[len - 1] == ' ') out[--len] = 0;
    char t[260];
    snprintf(t, sizeof t, "%s..", out);
    if (ui_text_w(size, t) <= max_w) {
      snprintf(out, n, "%s", t);
      return;
    }
  }
  out[0] = 0;
}

float ui_text_fit(float x, float y, float size, Rgba c, float max_w, const char *fmt, ...) {
  char buf[256], cut[260];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  fit(cut, sizeof cut, size, max_w, buf);
  return text_ui(x, y, size, c, cut);
}

float ui_pill(float x, float y, Rgba bg, Rgba fg, const char *fmt, ...) {
  char buf[64];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  float w = ui_text_w(8, buf) + 6;
  ui_rect(x, y - 1.5f, w, 11, bg);
  text_ui(x + 3, y, 8, fg, buf);
  return w;
}

void ui_box(float x, float y, float w, float h, Rgba edge, float band_h) {
  ui_rect(x + 2, y + 2, w, h, (Rgba){40, 30, 10, 70}); // shadow
  ui_rect(x, y, w, h, (Rgba){255, 253, 246, 248});
  if (band_h > 0) ui_rect(x, y, w, band_h, edge);
  ui_frame(x, y, w, h, 1, edge);
}

bool ui_button_style(float x, float y, float w, float h, const char *label, int style, bool on, bool enabled) {
  bool hit = enabled && clicked_in(x, y, w, h);
  bool hov = enabled && ui_hover(x, y, w, h);
  Rgba face, edge, lip, fg;
  if (!enabled) {
    face = (Rgba){232, 230, 224, 255};
    edge = (Rgba){210, 207, 200, 255};
    lip = edge;
    fg = (Rgba){165, 162, 155, 255};
  } else if (on) {
    face = GAME_BLUE;
    edge = (Rgba){30, 118, 168, 255};
    lip = (Rgba){24, 98, 142, 255};
    fg = (Rgba){255, 255, 255, 255};
  } else if (style == BTN_PRIMARY) {
    face = hov ? (Rgba){225, 252, 226, 255} : (Rgba){255, 255, 255, 255};
    edge = GAME_GREEN;
    lip = (Rgba){32, 150, 46, 255};
    fg = (Rgba){20, 20, 20, 255};
  } else if (style == BTN_DANGER) {
    face = hov ? (Rgba){255, 228, 228, 255} : (Rgba){255, 255, 255, 255};
    edge = (Rgba){222, 84, 92, 255};
    lip = (Rgba){178, 52, 62, 255};
    fg = (Rgba){190, 36, 52, 255};
  } else {
    face = hov ? (Rgba){255, 246, 196, 255} : (Rgba){255, 255, 255, 255};
    edge = hov ? (Rgba){205, 155, 30, 255} : (Rgba){168, 165, 158, 255};
    lip = hov ? (Rgba){185, 135, 20, 255} : (Rgba){150, 147, 140, 255};
    fg = (Rgba){25, 25, 25, 255};
  }
  if (style == BTN_TAB && !on && enabled) fg = (Rgba){90, 90, 90, 255};
  // the face sits on a lip 2 units deep (1 under the mouse: pressed in)
  float l = !enabled ? 0 : hov ? 1 : 2, top = y + (hov ? 1 : 0), fh = h - l - (hov ? 1 : 0);
  if (l > 0) ui_rect(x, y + h - l, w, l, lip);
  ui_rect(x, top, w, fh, face);
  float t = style == BTN_PRIMARY && enabled && !on ? 2 : 1;
  if (h >= 12) ui_frame(x, top, w, fh, t > h / 6 ? 1 : t, edge);
  else ui_frame(x, top, w, fh, 1, edge);
  char cut[96];
  float size = h >= 11 ? 8 : 7; // 8: the font's own size, crisp
  fit(cut, sizeof cut, size, w - 4, label);
  float tw = ui_text_w(size, cut);
  text_ui(x + (w - tw) / 2, top + (fh - size) / 2, size, fg, cut);
  if (hit) g_click = false; // one widget per click
  return hit;
}

bool ui_button(float x, float y, float w, float h, const char *label, bool on, bool enabled) {
  return ui_button_style(x, y, w, h, label, BTN_NORMAL, on, enabled);
}

void ui_clip(float x, float y, float w, float h) {
  g_clip_on = true;
  g_cx0 = x;
  g_cy0 = y;
  g_cx1 = x + w;
  g_cy1 = y + h;
  if (g_dry) return;
  g_clip_had = SDL_RenderClipEnabled(g_r) && SDL_GetRenderClipRect(g_r, &g_clip_old);
  SDL_Rect cr = {(int)lrintf(x * g_ui), (int)lrintf(y * g_ui), (int)lrintf(w * g_ui), (int)lrintf(h * g_ui)};
  SDL_SetRenderClipRect(g_r, &cr);
}

void ui_unclip(void) {
  if (!g_clip_on) return;
  g_clip_on = false;
  if (g_dry) return;
  SDL_SetRenderClipRect(g_r, g_clip_had ? &g_clip_old : NULL);
}

void ui_tooltip(const char *fmt, ...) {
  if (g_dry) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_tip, sizeof g_tip, fmt, ap);
  va_end(ap);
}

void ui_tooltip_draw(SDL_Renderer *r, int out_w, int out_h) {
  if (!g_tip[0]) return;
  ui_begin(r, out_w, out_h, false, 0, 0);
  // words into lines of at most 220 units
  char lines[4][120];
  int n = 0;
  const char *p = g_tip;
  float maxw = 0;
  while (*p && n < 4) {
    char line[120] = "";
    size_t len = 0;
    for (;;) {
      size_t wl = strcspn(p, " ");
      char t[120];
      snprintf(t, sizeof t, "%s%s%.*s", line, len ? " " : "", (int)wl, p);
      if (len && ui_text_w(8, t) > 220) break;
      snprintf(line, sizeof line, "%s", t);
      len = strlen(line);
      p += wl;
      while (*p == ' ') p++;
      if (!*p) break;
    }
    snprintf(lines[n++], sizeof lines[0], "%s", line);
    float lw = ui_text_w(8, line);
    if (lw > maxw) maxw = lw;
  }
  float w = maxw + 10, h = 12.0f * (float)n + 6;
  float x = g_mouse_x + 12, y = g_mouse_y + 14;
  if (x + w > ui_width() - 2) x = g_mouse_x - w - 6;
  if (y + h > ui_height() - 2) y = g_mouse_y - h - 6;
  ui_rect(x + 2, y + 2, w, h, (Rgba){40, 30, 10, 70});
  ui_rect(x, y, w, h, (Rgba){255, 250, 205, 250});
  ui_frame(x, y, w, h, 1, (Rgba){185, 135, 20, 255});
  for (int i = 0; i < n; i++) ui_text(x + 5, y + 4 + 12.0f * (float)i, 8, (Rgba){30, 30, 30, 255}, "%s", lines[i]);
  ui_end();
  g_tip[0] = 0;
}
