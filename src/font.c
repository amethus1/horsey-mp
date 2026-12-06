// The game's UI font: see font.h.
//
// capy_bold.crf: a 12-byte header (byte 4: the glyph count), then 8 bytes per glyph:
//   u8 char (low byte), u8 x, u8 y, u8 w, u8 h, u8 char (high byte), i8 y offset from
//   the baseline to the glyph's top, u8 advance
// then kerning pairs, 3 bytes each: u8 left, u8 right, i8 adjustment. Lowercase letters
// are small capitals.
#include "font.h"

#include "hmp.h"
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

SDL_Texture *hmp_tex_by_hash(uint64_t hash); // hook.c

typedef struct {
  uint8_t x, y, w, h;
  int8_t yoff;
  uint8_t adv;
  bool has;
} Glyph;

static Glyph g_glyph[256];
static int8_t g_kern[128][128];
static int g_loaded; // 0 not tried, 1 ok, -1 failed

// The font file: HMP_FONT, else where the game keeps it. On macOS that is the app's
// Resources folder; on Windows the game's folder, or a data folder in it.
static FILE *open_font_file(void) {
  const char *env = getenv("HMP_FONT");
  if (env && *env) return fopen(env, "rb");
  char exe[1024];
  if (!plat_exe_path(exe, sizeof exe)) return NULL;
  char *slash = plat_last_sep(exe); // .../Contents/MacOS/Crispr, or ...\Crispr.exe
  if (!slash) return NULL;
  *slash = 0;
  static const char *const k_dirs[] = {"../Resources/", "", "Resources/", "resources/", "data/",
                                       "Data/", "assets/", "res/"};
  for (size_t i = 0; i < sizeof k_dirs / sizeof k_dirs[0]; i++) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%scapy_bold.crf", exe, k_dirs[i]);
    FILE *f = fopen(path, "rb");
    if (f) {
      hmp_log("font: %s", path);
      return f;
    }
  }
  return NULL;
}

static void load(void) {
  if (g_loaded) return;
  g_loaded = -1;
  FILE *f = open_font_file();
  if (!f) {
    hmp_log("font: cannot find capy_bold.crf next to the game (HMP_FONT=path sets it)");
    return;
  }
  static uint8_t b[65536];
  size_t len = fread(b, 1, sizeof b, f);
  fclose(f);
  if (len < 12) return;
  int count = b[4] | (b[5] << 8);
  if (12 + (size_t)count * 8 > len) return;
  for (int i = 0; i < count; i++) {
    const uint8_t *r = b + 12 + 8 * i;
    int c = r[0] | (r[5] << 8);
    if (c >= 256) continue;
    g_glyph[c] = (Glyph){r[1], r[2], r[3], r[4], (int8_t)r[6], r[7], true};
  }
  for (size_t p = 12 + (size_t)count * 8; p + 3 <= len; p += 3)
    if (b[p] < 128 && b[p + 1] < 128) g_kern[b[p]][b[p + 1]] = (int8_t)b[p + 2];
  if (!g_glyph[' '].has) g_glyph[' '] = (Glyph){0, 0, 0, 0, 0, 4, true};
  g_loaded = 1;
  hmp_log("font: %d glyphs from capy_bold.crf", count);
}

bool font_ready(void) {
  load();
  return g_loaded == 1 && hmp_tex_by_hash(FONT_TEX_HASH);
}

static const Glyph *glyph(unsigned char c) {
  if (g_glyph[c].has) return &g_glyph[c];
  if (c >= 'a' && c <= 'z' && g_glyph[c - 32].has) return &g_glyph[c - 32];
  return g_glyph['?'].has ? &g_glyph['?'] : NULL;
}

static int kern(unsigned char a, unsigned char b) { return a < 128 && b < 128 ? g_kern[a][b] : 0; }

float font_width(float k, const char *s) {
  load();
  if (g_loaded != 1) return (float)strlen(s) * 8 * k;
  float w = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
    const Glyph *g = glyph(*p);
    if (g) w += (float)(g->adv + (p[1] ? kern(p[0], p[1]) : 0));
  }
  return w * k;
}

float font_draw(SDL_Renderer *r, float x, float y, float k, const uint8_t col[4], const char *s) {
  SDL_Texture *t = hmp_tex_by_hash(FONT_TEX_HASH);
  load();
  if (!t || g_loaded != 1) return 0;
  SDL_FColor fc = {col[0] / 255.0f, col[1] / 255.0f, col[2] / 255.0f, col[3] / 255.0f};
  float base = y + FONT_CAP * k, pen = x;
  // one call for the whole string
  static float xy[256 * 12], uv[256 * 12];
  static SDL_FColor cc[256 * 6];
  int nv = 0;
  for (const unsigned char *p = (const unsigned char *)s; *p && nv < 256 * 6; p++) {
    const Glyph *g = glyph(*p);
    if (!g) continue;
    if (g->w && g->h) {
      float x0 = pen, y0 = base + (float)g->yoff * k, x1 = x0 + (float)g->w * k, y1 = y0 + (float)g->h * k;
      float u0 = g->x / 128.0f, v0 = g->y / 128.0f, u1 = (g->x + g->w) / 128.0f, v1 = (g->y + g->h) / 128.0f;
      float q[12] = {x0, y0, x1, y0, x0, y1, x1, y0, x0, y1, x1, y1};
      float w[12] = {u0, v0, u1, v0, u0, v1, u1, v0, u0, v1, u1, v1};
      memcpy(&xy[nv * 2], q, sizeof q);
      memcpy(&uv[nv * 2], w, sizeof w);
      for (int i = 0; i < 6; i++) cc[nv + i] = fc;
      nv += 6;
    }
    pen += (float)(g->adv + (p[1] ? kern(p[0], p[1]) : 0)) * k;
  }
  if (nv) SDL_RenderGeometryRaw(r, t, xy, 8, cc, sizeof(SDL_FColor), uv, 8, nv, NULL, 0, 0);
  return pen - x;
}

int font_char_at(int x, int y, int w, int h) {
  load();
  if (g_loaded != 1) return 0;
  for (int c = 33; c < 256; c++) {
    const Glyph *g = &g_glyph[c];
    if (g->has && g->x == x && g->y == y && g->w == w && g->h == h) return c;
  }
  return 0;
}
