// Horsey MP, milestone 0: code that runs inside a private development copy of
// Horsey Game (made by tools/make_dev_copy.sh, started by tools/launch.sh).
//
// The game is a native SDL3 program, so instead of patching its code we replace
// a few SDL3 functions it imports (dyld interposing on macOS; on Windows the
// launcher, tools/win/hmp_launch.c, loads this DLL into the game and we point the
// game's import table entries for those functions at ours). That gives us:
//   - its save folder (SDL_GetPrefPath), redirected to a private profile so the
//     real save is never touched and two copies can run on one Mac;
//   - every frame (SDL_RenderPresent), where we draw our overlay and screenshots;
//   - its input (SDL_PollEvent), which we log and can add events to;
//   - what it draws (SDL_RenderTexture / SDL_RenderGeometryRaw), which we count
//     and can dump for one frame to learn where things are on screen.
//
// Environment (set by tools/launch.sh):
//   HMP_HOME       folder for this copy: hook.log, status.txt, shots/, dumps/, cmd
//   HMP_PROFILE    folder handed to the game as its save folder
//   HMP_SCRIPT     commands to run at start, separated by ';'
//   HMP_OVERLAY    1 shows the developer overlay (fps, frame, watches; default 0)
//   HMP_INPUT_LOG  0 off, 1 keys and clicks (default), 2 also mouse motion
//   HMP_CARE       horse care: all, or any of food,rest,age (see src/race.h)
//
// Commands, from HMP_SCRIPT or written to HMP_HOME/cmd while running (tools/cmd.sh):
//   wait N | sleep MS | key NAME [FRAMES] | down NAME | up NAME | move X Y |
//   click X Y [right] | drag X1 Y1 X2 Y2 | wheel DY | text STRING | shot NAME |
//   shotui NAME (with overlay) | dump | overlay 0|1 | log TEXT | mark TOKEN | probe | quit |
//   care all|none|food,rest,age | horses (log the horse objects on screen)
//   and the scanner's scan / peek / watch / unwatch (src/scan.c)
// Mouse coordinates are window coordinates, the same as a screenshot's pixels.
#include "hmp.h"
#include "game.h"
#include "mp.h"
#include "map.h"
#include "plat.h"
#include "profile.h"
#include "race.h"
#include "sdl_min.h"
#include "sound.h"
#include "worldmap.h"

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <process.h>
// Windows: the hooks are listed in a table at the end of this file instead, and
// the mod starts at the first hooked call (not while the DLL is being loaded).
#define DYLD_INTERPOSE(replacement, replacee)
static void hmp_ensure_loaded(void);
#define HOOK_ENTRY() hmp_ensure_loaded()
#else
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <unistd.h>

#define DYLD_INTERPOSE(replacement, replacee)                                          \
  __attribute__((used)) static struct {                                                \
    const void *r;                                                                     \
    const void *e;                                                                     \
  } interpose_##replacee __attribute__((section("__DATA,__interpose"))) = {            \
      (const void *)(unsigned long)&replacement, (const void *)(unsigned long)&replacee};
#define HOOK_ENTRY() ((void)0)
#endif

// ---------------------------------------------------------------- state

static FILE *g_log;
static char g_home[1024];
static char g_profile[1024];
static int g_overlay = 0; // the developer overlay, bottom right (HMP_OVERLAY, "overlay 1")
static int g_input_log = 1;
static uint64_t g_start_ns;

static SDL_Renderer *g_renderer;
static Uint32 g_window_id;
static int g_out_w, g_out_h; // render output, pixels
static int g_win_w, g_win_h; // window, points (= mouse coordinates)
static Uint64 g_frame;
static double g_fps;
static Uint64 g_fps_t0, g_fps_f0;

static float g_mouse_x, g_mouse_y;
static Uint32 g_mouse_buttons; // bit (b-1) set while button b is down
static Uint32 g_kbd_which, g_mouse_which;

// draw calls in the frame being built / the last finished frame
static int g_n_tex, g_n_geo, g_n_verts;
static int g_last_tex, g_last_geo, g_last_verts;
// first vertex of the frame's first geometry call: the top-left map tile, whose
// offset moves with the camera (modulo one tile)
static float g_first_x, g_first_y, g_last_first_x, g_last_first_y;

static FILE *g_dump; // open while recording one frame's draw calls
static int g_dump_request;
static int g_dump_verts;
static char g_shot_request[128];
static bool g_shot_with_overlay;

// ---------------------------------------------------------------- utilities

static double elapsed(void) { return (double)(plat_mono_ns() - g_start_ns) / 1e9; }

void hmp_log(const char *fmt, ...) {
  if (!g_log) return;
  fprintf(g_log, "[%8.3f f%-6llu] ", elapsed(), (unsigned long long)g_frame);
  va_list ap;
  va_start(ap, fmt);
  vfprintf(g_log, fmt, ap);
  va_end(ap);
  fputc('\n', g_log);
#ifdef _WIN32
  fflush(g_log); // the Windows C library has no line buffering (_IOLBF is full buffering)
#endif
}

const char *hmp_home(void) { return g_home; }
uint64_t hmp_frame(void) { return g_frame; }

static void mkdirs(const char *path) {
  char buf[1024];
  snprintf(buf, sizeof buf, "%s", path);
  for (char *p = buf + 1; *p; p++) {
    if (plat_is_sep(*p) && p[-1] != ':') { // not "C:" itself
      char c = *p;
      *p = 0;
      plat_mkdir(buf);
      *p = c;
    }
  }
  plat_mkdir(buf);
}

static void path_in_home(char *out, size_t n, const char *name) {
  snprintf(out, n, "%s/%s", g_home, name);
}

// Writes a whole small file atomically (tmp file + rename).
static void write_file_atomic(const char *name, const char *text) {
  char path[1100], tmp[1100];
  path_in_home(path, sizeof path, name);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "w");
  if (!f) return;
  fputs(text, f);
  fclose(f);
  plat_replace(tmp, path);
}

static void rect_str(char *out, size_t n, const SDL_FRect *r) {
  if (!r) snprintf(out, n, "-");
  else snprintf(out, n, "%.1f,%.1f,%.1f,%.1f", r->x, r->y, r->w, r->h);
}

// ---------------------------------------------------------------- textures

// The game never destroys textures, so a texture pointer is a stable identity.
// Sprite sheets also get a hash of their pixels, which is the same on every Mac.
typedef struct {
  const SDL_Texture *ptr;
  int id;
  Uint64 hash;
} TexInfo;

#define TEX_CAP 8192
static TexInfo g_tex[TEX_CAP];
static int g_tex_count;

static TexInfo *tex_find(const SDL_Texture *t, bool insert) {
  if (!t) return NULL;
  size_t h = ((size_t)t >> 4) * 0x9E3779B97F4A7C15ull;
  for (size_t i = 0; i < TEX_CAP; i++) {
    TexInfo *e = &g_tex[(h + i) % TEX_CAP];
    if (e->ptr == t) return e;
    if (!e->ptr) {
      if (!insert || g_tex_count >= TEX_CAP - 1) return NULL;
      e->ptr = t;
      e->id = ++g_tex_count;
      return e;
    }
  }
  return NULL;
}

static int tex_id(const SDL_Texture *t) {
  TexInfo *e = tex_find(t, false);
  return e ? e->id : (t ? -1 : 0);
}

// A texture's pixel hash (0 if none).
uint64_t hmp_tex_hash(const SDL_Texture *t) {
  TexInfo *e = tex_find(t, false);
  return e ? e->hash : 0;
}

// A sprite sheet by its pixel hash (the same on every Mac), or NULL.
SDL_Texture *hmp_tex_by_hash(uint64_t hash) {
  // a few recent finds (the UI font, the sprite sheet, the digits... take turns), kept
  // as slots and checked again, so a texture the game has since destroyed is not used
  static int slot[8] = {-1, -1, -1, -1, -1, -1, -1, -1}, next;
  for (int k = 0; k < 8; k++) {
    int i = slot[k];
    if (i >= 0 && g_tex[i].ptr && g_tex[i].hash == hash) return (SDL_Texture *)g_tex[i].ptr;
  }
  for (int i = 0; i < TEX_CAP; i++) {
    if (g_tex[i].ptr && g_tex[i].hash == hash) {
      slot[next++ % 8] = i;
      return (SDL_Texture *)g_tex[i].ptr;
    }
  }
  return NULL;
}

static Uint64 hash_surface(const SDL_Surface *s) {
  if (!s || !s->pixels) return 0;
  int bpp = SDL_BYTESPERPIXEL_OF(s->format);
  int row = bpp > 0 ? s->w * bpp : s->pitch;
  if (row > s->pitch) row = s->pitch;
  Uint64 h = 1469598103934665603ull;
  for (int y = 0; y < s->h; y++) {
    const Uint8 *p = (const Uint8 *)s->pixels + (size_t)y * (size_t)s->pitch;
    for (int x = 0; x < row; x++) h = (h ^ p[x]) * 1099511628211ull;
  }
  return h;
}

// ---------------------------------------------------------------- injected events

typedef struct {
  Uint64 due; // frame number
  SDL_Event ev;
} Pending;

#define PEND_CAP 512
static Pending g_pend[PEND_CAP];
static int g_pend_n;

static void push_event(Uint64 due, const SDL_Event *e) {
  if (g_pend_n >= PEND_CAP) {
    hmp_log("event queue full, dropping event 0x%x", e->type);
    return;
  }
  g_pend[g_pend_n].due = due;
  g_pend[g_pend_n].ev = *e;
  g_pend_n++;
}

void hmp_quit_game(void) {
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.type = SDL_EVENT_QUIT; // as closing the window: the game saves and ends
  push_event(g_frame, &e);
}

static bool pop_due_event(SDL_Event *out) {
  for (int i = 0; i < g_pend_n; i++) {
    if (g_pend[i].due <= g_frame) {
      *out = g_pend[i].ev;
      memmove(&g_pend[i], &g_pend[i + 1], (size_t)(g_pend_n - i - 1) * sizeof(Pending));
      g_pend_n--;
      out->common.timestamp = SDL_GetTicksNS();
      return true;
    }
  }
  return false;
}

static bool key_lookup(const char *name, Uint32 *sc, Uint32 *kc) {
  if (name[0] && !name[1]) {
    char c = (char)tolower((unsigned char)name[0]);
    if (c >= 'a' && c <= 'z') { *sc = 4u + (Uint32)(c - 'a'); *kc = (Uint32)c; return true; }
    if (c >= '1' && c <= '9') { *sc = 30u + (Uint32)(c - '1'); *kc = (Uint32)c; return true; }
    if (c == '0') { *sc = 39; *kc = '0'; return true; }
  }
  static const struct { const char *n; Uint32 sc, kc; } keys[] = {
      {"return", 40, 0x0d}, {"enter", 40, 0x0d}, {"escape", 41, 0x1b}, {"esc", 41, 0x1b},
      {"backspace", 42, 0x08}, {"tab", 43, 0x09}, {"space", 44, 0x20}, {"minus", 45, '-'},
      {"equals", 46, '='}, {"comma", 54, ','}, {"period", 55, '.'}, {"slash", 56, '/'},
      {"delete", 76, 0x7f}, {"home", 74, 0}, {"pageup", 75, 0}, {"end", 77, 0},
      {"pagedown", 78, 0}, {"right", 79, 0}, {"left", 80, 0}, {"down", 81, 0}, {"up", 82, 0},
      {"lctrl", 224, 0}, {"lshift", 225, 0}, {"lalt", 226, 0}, {"lgui", 227, 0},
  };
  for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
    if (strcasecmp(name, keys[i].n) == 0) {
      *sc = keys[i].sc;
      *kc = keys[i].kc ? keys[i].kc : SDL_KEYCODE_FROM_SCANCODE(keys[i].sc);
      return true;
    }
  }
  if ((name[0] == 'f' || name[0] == 'F') && isdigit((unsigned char)name[1])) {
    int n = atoi(name + 1);
    if (n >= 1 && n <= 12) { *sc = 57u + (Uint32)n; *kc = SDL_KEYCODE_FROM_SCANCODE(*sc); return true; }
  }
  if (strncmp(name, "sc:", 3) == 0) {
    *sc = (Uint32)atoi(name + 3);
    *kc = SDL_KEYCODE_FROM_SCANCODE(*sc);
    return true;
  }
  return false;
}

static void queue_key(Uint64 due, Uint32 sc, Uint32 kc, bool down) {
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.windowID = g_window_id;
  e.key.which = g_kbd_which;
  e.key.scancode = sc;
  e.key.key = kc;
  e.key.down = down;
  push_event(due, &e);
}

static float g_q_mouse_x, g_q_mouse_y; // where the queued events leave the mouse

static void queue_motion(Uint64 due, float x, float y, Uint32 buttons) {
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.motion.type = SDL_EVENT_MOUSE_MOTION;
  e.motion.windowID = g_window_id;
  e.motion.which = g_mouse_which;
  e.motion.state = buttons;
  e.motion.x = x;
  e.motion.y = y;
  e.motion.xrel = x - g_q_mouse_x;
  e.motion.yrel = y - g_q_mouse_y;
  g_q_mouse_x = x;
  g_q_mouse_y = y;
  push_event(due, &e);
}

static void queue_button(Uint64 due, int button, bool down) {
  SDL_Event e;
  memset(&e, 0, sizeof e);
  e.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
  e.button.windowID = g_window_id;
  e.button.which = g_mouse_which;
  e.button.button = (Uint8)button;
  e.button.down = down;
  e.button.clicks = 1;
  e.button.x = g_q_mouse_x;
  e.button.y = g_q_mouse_y;
  push_event(due, &e);
}

// A left click at game world coordinates (the 320x180 view), as if by the player.
void hmp_click_world(float wx, float wy) {
  float k = (float)(g_win_w > 0 ? g_win_w : 1440) / 320.0f;
  queue_motion(g_frame, wx * k, wy * k, g_mouse_buttons);
  queue_button(g_frame + 1, SDL_BUTTON_LEFT, true);
  queue_button(g_frame + 3, SDL_BUTTON_LEFT, false);
  hmp_log("click at world %.1f,%.1f (window %.0f,%.0f)", wx, wy, wx * k, wy * k);
}

// Drag with the left button from one world point to another, the way a hand does it:
// rest on the thing first (the game picks a horse up only once it is hovered), press,
// hold a moment, move over 40 frames, release. Takes about 1.6 s.
// Hover, press, hold (a small wiggle) for `hold` frames, move over `steps` frames, let go.
void hmp_drag_world_hold(float x1, float y1, float x2, float y2, int hold, int steps) {
  float k = (float)(g_win_w > 0 ? g_win_w : 1440) / 320.0f;
  Uint64 t = g_frame;
  queue_motion(t, x1 * k, y1 * k, g_mouse_buttons);
  t += 30;
  queue_button(t, SDL_BUTTON_LEFT, true);
  for (int i = 1; i <= hold; i++) queue_motion(t + (Uint64)i, x1 * k + (float)(i & 1), y1 * k, 1u);
  t += (Uint64)hold + 1;
  for (int i = 1; i <= steps; i++) {
    float f = (float)i / (float)steps;
    queue_motion(t + (Uint64)i, (x1 + (x2 - x1) * f) * k, (y1 + (y2 - y1) * f) * k, 1u);
  }
  queue_button(t + (Uint64)steps + 2, SDL_BUTTON_LEFT, false);
  hmp_log("drag at world %.1f,%.1f to %.1f,%.1f (hold %d)", x1, y1, x2, y2, hold);
}

void hmp_drag_world(float x1, float y1, float x2, float y2) { hmp_drag_world_hold(x1, y1, x2, y2, 20, 40); }

// ---------------------------------------------------------------- script

#define SCRIPT_CAP 1024
static char *g_script[SCRIPT_CAP];
static int g_script_n;
static Uint64 g_wait_frame, g_wait_ns;

// strndup, which Windows lacks.
static char *copy_text(const char *p, size_t n) {
  char *s = malloc(n + 1);
  if (!s) return NULL;
  memcpy(s, p, n);
  s[n] = 0;
  return s;
}

static void script_add_text(const char *text) {
  const char *p = text;
  while (*p) {
    const char *end = p;
    while (*end && *end != ';' && *end != '\n') end++;
    while (p < end && isspace((unsigned char)*p)) p++;
    const char *e2 = end;
    while (e2 > p && isspace((unsigned char)e2[-1])) e2--;
    if (e2 > p && *p != '#') {
      if (g_script_n < SCRIPT_CAP) g_script[g_script_n++] = copy_text(p, (size_t)(e2 - p));
      else hmp_log("script full, dropping: %.*s", (int)(e2 - p), p);
    }
    p = *end ? end + 1 : end;
  }
}

static void run_command(char *line) {
  char cmd[32] = {0};
  int used = 0;
  if (sscanf(line, "%31s %n", cmd, &used) < 1) return;
  const char *rest = line + used;
  Uint64 now = g_frame;

  if (!strcmp(cmd, "wait")) {
    g_wait_frame = now + (Uint64)atoll(rest);
  } else if (!strcmp(cmd, "sleep")) {
    g_wait_ns = SDL_GetTicksNS() + (Uint64)atoll(rest) * 1000000ull;
  } else if (!strcmp(cmd, "key") || !strcmp(cmd, "down") || !strcmp(cmd, "up")) {
    char name[32] = {0};
    int hold = 4;
    sscanf(rest, "%31s %d", name, &hold);
    Uint32 sc, kc;
    if (!key_lookup(name, &sc, &kc)) {
      hmp_log("unknown key '%s'", name);
      return;
    }
    if (!strcmp(cmd, "down")) queue_key(now, sc, kc, true);
    else if (!strcmp(cmd, "up")) queue_key(now, sc, kc, false);
    else {
      if (hold < 1) hold = 1;
      queue_key(now, sc, kc, true);
      queue_key(now + (Uint64)hold, sc, kc, false);
      g_wait_frame = now + (Uint64)hold + 2;
    }
  } else if (!strcmp(cmd, "move")) {
    float x = 0, y = 0;
    sscanf(rest, "%f %f", &x, &y);
    queue_motion(now, x, y, g_mouse_buttons);
    g_wait_frame = now + 1;
  } else if (!strcmp(cmd, "click")) {
    float x = 0, y = 0;
    char which[16] = {0};
    sscanf(rest, "%f %f %15s", &x, &y, which);
    int b = !strcmp(which, "right") ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
    queue_motion(now, x, y, g_mouse_buttons);
    queue_button(now + 1, b, true);
    queue_button(now + 3, b, false);
    g_wait_frame = now + 5;
  } else if (!strcmp(cmd, "care")) { // care all | none | food,rest,age
    race_set_care(race_care_parse(rest));
  } else if (!strcmp(cmd, "horses")) { // log the horses on screen and their objects
    race_log_horses();
  } else if (!strcmp(cmd, "clickhorse")) { // clickhorse [X Y]: click the horse nearest X,Y
    float x = g_win_w / 2.0f, y = g_win_h / 2.0f, hx, hy;
    sscanf(rest, "%f %f", &x, &y);
    float k = g_out_w > 0 && g_win_w > 0 ? (float)g_out_w / (float)g_win_w : 1;
    if (race_nearest_horse(x * k, y * k, &hx, &hy)) {
      queue_motion(now, hx / k, hy / k, g_mouse_buttons);
      queue_button(now + 1, SDL_BUTTON_LEFT, true);
      queue_button(now + 3, SDL_BUTTON_LEFT, false);
      hmp_log("clickhorse: horse at %.0f,%.0f", hx / k, hy / k);
    } else {
      hmp_log("clickhorse: no horse on screen");
    }
    g_wait_frame = now + 5;
  } else if (!strcmp(cmd, "drag") || !strcmp(cmd, "draghorse")) {
    // draghorse X Y: drag from X,Y to the horse nearest the middle of the screen
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    sscanf(rest, "%f %f %f %f", &x1, &y1, &x2, &y2);
    if (!strcmp(cmd, "draghorse")) {
      float k = g_out_w > 0 && g_win_w > 0 ? (float)g_out_w / (float)g_win_w : 1, hx, hy;
      if (!race_nearest_horse(g_out_w / 2.0f, g_out_h / 2.0f, &hx, &hy)) {
        hmp_log("draghorse: no horse on screen");
        return;
      }
      x2 = hx / k;
      y2 = hy / k;
      hmp_log("draghorse: to %.0f,%.0f", x2, y2);
    }
    queue_motion(now, x1, y1, g_mouse_buttons);
    queue_button(now + 1, SDL_BUTTON_LEFT, true);
    // optional 5th and 6th numbers: frames to move over (12) and to hold first (0)
    float fsteps = 12, fhold = 0, dummy[4];
    if (!strcmp(cmd, "drag"))
      sscanf(rest, "%f %f %f %f %f %f", &dummy[0], &dummy[1], &dummy[2], &dummy[3], &fsteps, &fhold);
    const int steps = fsteps >= 1 ? (int)fsteps : 12, hold = fhold > 0 ? (int)fhold : 0;
    for (int i = 1; i <= hold; i++) // small wiggle while held, as a hand would
      queue_motion(now + 1 + (Uint64)i, x1 + (float)(i & 1), y1, g_mouse_buttons | 1u);
    for (int i = 1; i <= steps; i++) {
      float t = (float)i / (float)steps;
      queue_motion(now + 2 + (Uint64)(hold + i), x1 + (x2 - x1) * t, y1 + (y2 - y1) * t,
                   g_mouse_buttons | 1u); // left button held
    }
    // rest at the end before letting go: a thing let go while moving is thrown
    queue_button(now + 15 + (Uint64)(hold + steps), SDL_BUTTON_LEFT, false);
    g_wait_frame = now + 17 + (Uint64)(hold + steps);
  } else if (!strcmp(cmd, "inputlog")) { // inputlog N: 0 off, 1 buttons and keys, 2 everything
    g_input_log = atoi(rest);
  } else if (!strcmp(cmd, "wheel")) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    e.wheel.windowID = g_window_id;
    e.wheel.which = g_mouse_which;
    e.wheel.y = (float)atof(rest);
    e.wheel.mouse_x = g_q_mouse_x;
    e.wheel.mouse_y = g_q_mouse_y;
    push_event(now, &e);
    g_wait_frame = now + 2;
  } else if (!strcmp(cmd, "text")) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.text.type = SDL_EVENT_TEXT_INPUT;
    e.text.windowID = g_window_id;
    e.text.text = strdup(rest); // kept alive for the game; tiny, rare
    push_event(now, &e);
    g_wait_frame = now + 2;
  } else if (!strcmp(cmd, "shot") || !strcmp(cmd, "shotui")) {
    g_shot_with_overlay = !strcmp(cmd, "shotui"); // shotui: include our overlay
    snprintf(g_shot_request, sizeof g_shot_request, "%s", *rest ? rest : "shot");
    for (char *c = g_shot_request; *c; c++)
      if (!isalnum((unsigned char)*c) && *c != '-' && *c != '_') *c = '_';
  } else if (!strcmp(cmd, "dump")) {
    g_dump_request = 1;
  } else if (!strcmp(cmd, "overlay")) {
    g_overlay = atoi(rest) != 0;
  } else if (!strcmp(cmd, "log")) {
    hmp_log("note: %s", rest);
  } else if (!strcmp(cmd, "mark")) {
    write_file_atomic("mark", rest);
  } else if (!strcmp(cmd, "probe")) {
    hmp_log("probe: first_draw=%.2f,%.2f %s", g_last_first_x, g_last_first_y, rest);
  } else if (scan_command(cmd, rest)) {
    // scan / peek / watch / unwatch (scan.c)
  } else if (mp_command(cmd, rest)) {
    // mp ... (mp.c)
  } else if (!strcmp(cmd, "quit")) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = SDL_EVENT_QUIT;
    push_event(now, &e);
  } else {
    hmp_log("unknown command: %s", line);
    return;
  }
  hmp_log("cmd: %s", line);
}

static void script_step(void) {
  while (g_script_n > 0) {
    if (g_frame < g_wait_frame) return;
    if (g_wait_ns && SDL_GetTicksNS() < g_wait_ns) return;
    g_wait_ns = 0;
    char *line = g_script[0];
    memmove(&g_script[0], &g_script[1], (size_t)(g_script_n - 1) * sizeof(char *));
    g_script_n--;
    run_command(line);
    free(line);
  }
}

static void poll_cmd_file(void) {
  char path[1100];
  path_in_home(path, sizeof path, "cmd");
  FILE *f = fopen(path, "r");
  if (!f) return;
  static char buf[65536];
  size_t n = fread(buf, 1, sizeof buf - 1, f);
  buf[n] = 0;
  fclose(f);
  plat_unlink(path);
  script_add_text(buf);
}

// ---------------------------------------------------------------- frame work

static void take_shot(SDL_Renderer *r, const char *name) {
  SDL_Surface *s = SDL_RenderReadPixels(r, NULL);
  if (!s) {
    hmp_log("shot %s failed: %s", name, SDL_GetError());
    return;
  }
  // Save at window size so screenshot pixels are mouse coordinates.
  SDL_Surface *out = s;
  if (g_win_w > 0 && g_win_h > 0 && (s->w != g_win_w || s->h != g_win_h)) {
    SDL_Surface *scaled = SDL_ScaleSurface(s, g_win_w, g_win_h, SDL_SCALEMODE_LINEAR);
    if (scaled) out = scaled;
  }
  char path[1200];
  snprintf(path, sizeof path, "%s/shots/%s.png", g_home, name);
#ifdef _WIN32
  // SDL_SavePNG is new in SDL 3.4: looked up, so that the mod still loads with an
  // older SDL3.dll (which saves a .bmp instead).
  typedef bool (*SaveFn)(SDL_Surface *, const char *);
  HMODULE sdl = GetModuleHandleA("SDL3.dll");
  SaveFn save = sdl ? (SaveFn)(void (*)(void))GetProcAddress(sdl, "SDL_SavePNG") : NULL;
  if (!save && sdl) {
    save = (SaveFn)(void (*)(void))GetProcAddress(sdl, "SDL_SaveBMP");
    snprintf(path, sizeof path, "%s/shots/%s.bmp", g_home, name);
  }
  if (save && save(out, path)) hmp_log("shot %s (%dx%d)", path, out->w, out->h);
  else hmp_log("shot %s failed: %s", path, save ? SDL_GetError() : "no SDL_SavePNG");
#else
  if (SDL_SavePNG(out, path)) hmp_log("shot %s (%dx%d)", path, out->w, out->h);
  else hmp_log("shot %s failed: %s", path, SDL_GetError());
#endif
  if (out != s) SDL_DestroySurface(out);
  SDL_DestroySurface(s);
}

static void draw_overlay(SDL_Renderer *r) {
  Uint8 cr, cg, cb, ca;
  SDL_BlendMode blend;
  float sx, sy;
  SDL_GetRenderDrawColor(r, &cr, &cg, &cb, &ca);
  SDL_GetRenderDrawBlendMode(r, &blend);
  SDL_GetRenderScale(r, &sx, &sy);

  float s = g_out_h >= 1400 ? 3.0f : (g_out_h >= 700 ? 2.0f : 1.0f);
  SDL_SetRenderScale(r, s, s);
  const char *name = strrchr(g_home, '/');
  name = name ? name + 1 : g_home;
  char l1[128], l2[128];
  snprintf(l1, sizeof l1, "HORSEY MP dev [%s]  %.0f fps", name, g_fps);
  snprintf(l2, sizeof l2, "frame %llu  draws %d+%d", (unsigned long long)g_frame, g_last_tex,
           g_last_geo);
  char extra[8][96];
  int nx = scan_watch_lines(extra, 8);
  size_t len = strlen(l1) > strlen(l2) ? strlen(l1) : strlen(l2);
  for (int i = 0; i < nx; i++)
    if (strlen(extra[i]) > len) len = strlen(extra[i]);
  // Bottom-right corner, clear of the game's money counter and menu button.
  float bw = (float)len * 8 + 8, bh = (float)(2 + nx) * 10 + 6;
  float ox = (float)g_out_w / s - bw - 2, oy = (float)g_out_h / s - bh - 2;
  if (ox < 0) ox = 0;
  if (oy < 0) oy = 0;
  SDL_FRect bg = {ox, oy, bw, bh};
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  SDL_SetRenderDrawColor(r, 0, 0, 0, 150);
  SDL_RenderFillRect(r, &bg);
  SDL_SetRenderDrawColor(r, 255, 225, 110, 255);
  SDL_RenderDebugText(r, ox + 4, oy + 4, l1);
  SDL_SetRenderDrawColor(r, 220, 220, 220, 255);
  SDL_RenderDebugText(r, ox + 4, oy + 14, l2);
  SDL_SetRenderDrawColor(r, 140, 230, 255, 255);
  for (int i = 0; i < nx; i++) SDL_RenderDebugText(r, ox + 4, oy + 24 + 10 * (float)i, extra[i]);

  SDL_SetRenderScale(r, sx, sy);
  SDL_SetRenderDrawBlendMode(r, blend);
  SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
}

static void write_status(void) {
  char buf[1024];
  snprintf(buf, sizeof buf,
           "frame=%llu\nfps=%.1f\nout=%dx%d\nwindow=%dx%d\nmouse=%.0f,%.0f\n"
           "draws_tex=%d\ndraws_geo=%d\nverts=%d\ntextures=%d\nscript=%d\npending=%d\n"
           "first_draw=%.2f,%.2f\n",
           (unsigned long long)g_frame, g_fps, g_out_w, g_out_h, g_win_w, g_win_h, g_mouse_x,
           g_mouse_y, g_last_tex, g_last_geo, g_last_verts, g_tex_count, g_script_n, g_pend_n,
           g_last_first_x, g_last_first_y);
  scan_status(buf, sizeof buf);
  write_file_atomic("status.txt", buf);
}

static bool hmp_RenderPresent(SDL_Renderer *r) {
  HOOK_ENTRY();
  if (!g_renderer) g_renderer = r;
  if (r == g_renderer) {
    if (!g_window_id) {
      SDL_Window *w = SDL_GetRenderWindow(r);
      if (w) g_window_id = SDL_GetWindowID(w);
      hmp_log("first frame: renderer %s, window id %u", SDL_GetRendererName(r), g_window_id);
    }
    if (g_frame % 30 == 0) {
      SDL_GetCurrentRenderOutputSize(r, &g_out_w, &g_out_h);
      SDL_Window *w = SDL_GetRenderWindow(r);
      if (w) SDL_GetWindowSize(w, &g_win_w, &g_win_h);
    }
    Uint64 t = SDL_GetTicksNS();
    if (!g_fps_t0) {
      g_fps_t0 = t;
      g_fps_f0 = g_frame;
    } else if (t - g_fps_t0 >= 500000000ull) {
      g_fps = (double)(g_frame - g_fps_f0) * 1e9 / (double)(t - g_fps_t0);
      g_fps_t0 = t;
      g_fps_f0 = g_frame;
    }

    if (g_frame % 6 == 0) poll_cmd_file();
    script_step();

    // Everything below draws on the window itself.
    SDL_Texture *target = SDL_GetRenderTarget(r);
    if (target) SDL_SetRenderTarget(r, NULL);
    race_end_frame(g_out_w > 0 ? (float)g_out_w / 320.0f : 0);
    mp_frame(r, g_out_w, g_out_h, g_win_w, g_win_h);
    wm_frame_end(); // the game's own map zoom back, for its update
    if (g_shot_request[0] && !g_shot_with_overlay) {
      take_shot(r, g_shot_request);
      g_shot_request[0] = 0;
    }
    if (g_overlay) draw_overlay(r);
    if (g_shot_request[0]) {
      take_shot(r, g_shot_request);
      g_shot_request[0] = 0;
    }
    if (target) SDL_SetRenderTarget(r, target);

    if (g_dump) { // finished recording the frame just drawn
      fprintf(g_dump, "# end of frame: %d textured rects, %d geometry calls, %d vertices\n",
              g_n_tex, g_n_geo, g_n_verts);
      fclose(g_dump);
      g_dump = NULL;
      hmp_log("dump written");
    }
    if (g_dump_request) { // record the next frame
      g_dump_request = 0;
      char path[1200];
      snprintf(path, sizeof path, "%s/dumps/frame_%llu.txt", g_home,
               (unsigned long long)g_frame + 1);
      g_dump = fopen(path, "w");
      g_dump_verts = 0;
      if (g_dump) {
        fprintf(g_dump, "# Horsey MP draw dump, frame %llu, output %dx%d px, window %dx%d\n",
                (unsigned long long)g_frame + 1, g_out_w, g_out_h, g_win_w, g_win_h);
        fprintf(g_dump, "# T tex rect draw | G geometry | R render target | C clear\n");
        hmp_log("dumping draw calls to %s", path);
      }
    }

    g_last_tex = g_n_tex;
    g_last_geo = g_n_geo;
    g_last_verts = g_n_verts;
    g_last_first_x = g_first_x;
    g_last_first_y = g_first_y;
    g_n_tex = g_n_geo = g_n_verts = 0;
    if (g_frame % 30 == 0) write_status();
    g_frame++;
  }
  return SDL_RenderPresent(r);
}
DYLD_INTERPOSE(hmp_RenderPresent, SDL_RenderPresent)

// ---------------------------------------------------------------- draw calls


// --- Who in the game made a draw call ------------------------------------------------
// The game keeps frame pointers, so the chain of return addresses tells which game
// function drew what (the horse drawing code, the UI...). Offsets are from the game
// image's header, like the addresses in scan.c ("Crispr+OFFSET").
static uintptr_t g_game_base, g_game_lo, g_game_hi;

#ifdef _WIN32
// The game's .exe: its image base, and its code (the executable sections).
static void game_text_range(void) {
  const uint8_t *h = (const uint8_t *)GetModuleHandleW(NULL);
  if (!h) return;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)h;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
  const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(h + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return;
  const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
  uintptr_t lo = 0, hi = 0;
  for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) {
    if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
    uintptr_t s0 = (uintptr_t)h + sec[i].VirtualAddress;
    uintptr_t s1 = s0 + sec[i].Misc.VirtualSize;
    if (!lo || s0 < lo) lo = s0;
    if (s1 > hi) hi = s1;
  }
  g_game_lo = lo;
  g_game_hi = hi;
  g_game_base = (uintptr_t)h;
}
#else
static void game_text_range(void) {
  // Inserted libraries (this mod) can come before the game in dyld's list.
  const struct mach_header_64 *h = NULL;
  intptr_t slide = 0;
  for (uint32_t i = 0; i < _dyld_image_count(); i++) {
    const struct mach_header_64 *m = (const struct mach_header_64 *)_dyld_get_image_header(i);
    if (m && m->magic == MH_MAGIC_64 && m->filetype == MH_EXECUTE) {
      h = m;
      slide = _dyld_get_image_vmaddr_slide(i);
      break;
    }
  }
  if (!h) return;
  const uint8_t *p = (const uint8_t *)(h + 1);
  for (uint32_t i = 0; i < h->ncmds; i++) {
    const struct load_command *lc = (const struct load_command *)p;
    if (lc->cmd == LC_SEGMENT_64) {
      const struct segment_command_64 *sg = (const struct segment_command_64 *)p;
      if (!strcmp(sg->segname, "__TEXT")) {
        g_game_lo = (uintptr_t)(sg->vmaddr + (uint64_t)slide);
        g_game_hi = g_game_lo + (uintptr_t)sg->vmsize;
      }
    }
    p += lc->cmdsize;
  }
  g_game_base = (uintptr_t)h;
}
#endif

uintptr_t hmp_game_base(void) {
  if (!g_game_hi) game_text_range();
  return g_game_base;
}

bool game_build_known(void) {
#ifdef _WIN32
  // Horsey.exe of Steam build 27098912
  static int known = -1;
  if (known < 0) {
    const uint8_t *h = (const uint8_t *)hmp_game_base();
    if (!h) return false;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(h + ((const IMAGE_DOS_HEADER *)h)->e_lfanew);
    known = nt->FileHeader.TimeDateStamp == 0x6b10895f && nt->OptionalHeader.SizeOfImage == 0x4b4000;
    if (!known)
      hmp_log("game: Horsey.exe is not the build the mod knows (stamp %08lx, size %lx): "
              "money, trucks and racing are off",
              (unsigned long)nt->FileHeader.TimeDateStamp,
              (unsigned long)nt->OptionalHeader.SizeOfImage);
  }
  return known == 1;
#else
  return true;
#endif
}

// Up to max return addresses inside the game, innermost first, as image offsets,
// with the frame record each was read from (fp may be NULL).
// While a draw hook runs, the walk is done once and kept (the map and the race code
// both ask for it).
static struct {
  bool valid;
  int n;
  uint32_t ra[16];
  uintptr_t fp[16];
} g_walk;

__attribute__((noinline)) int hmp_game_frames(uint32_t *out, uintptr_t *fp_out, int max) {
  if (!g_game_hi) return 0;
  if (g_walk.valid) {
    int n = g_walk.n < max ? g_walk.n : max;
    memcpy(out, g_walk.ra, sizeof out[0] * (size_t)n);
    if (fp_out) memcpy(fp_out, g_walk.fp, sizeof fp_out[0] * (size_t)n);
    return n;
  }
#ifdef _WIN32
  // x64 Windows code need not keep frame pointers: the system unwinds the stack from
  // the unwind tables instead. There is no frame record to hand out (fp 0).
  void *frames[32];
  int got = (int)RtlCaptureStackBackTrace(1, 32, frames, NULL);
  int n = 0;
  for (int i = 0; i < got && n < max; i++) {
    uintptr_t ra = (uintptr_t)frames[i];
    if (ra >= g_game_lo && ra < g_game_hi) {
      if (fp_out) fp_out[n] = 0;
      out[n++] = (uint32_t)(ra - g_game_base);
    }
  }
  return n;
#else
  // the stack's bounds: asked once per thread (draws come from the main thread)
  static pthread_t s_thread;
  static uintptr_t s_top, s_bottom;
  if (!s_top || !pthread_equal(s_thread, pthread_self())) {
    s_thread = pthread_self();
    s_top = (uintptr_t)pthread_get_stackaddr_np(s_thread);
    s_bottom = s_top - pthread_get_stacksize_np(s_thread);
  }
  uintptr_t top = s_top, bottom = s_bottom;
  uintptr_t *fp = (uintptr_t *)__builtin_frame_address(0);
  int n = 0;
  for (int depth = 0; depth < 16 && n < max; depth++) {
    uintptr_t f = (uintptr_t)fp;
    if (f <= bottom + 64 || f + 16 > top || (f & 7)) break;
    uintptr_t ra = fp[1];
#if defined(__arm64__)
    ra &= 0x00007fffffffffffULL; // strip pointer authentication bits (47-bit addresses)
#endif
    if (ra >= g_game_lo && ra < g_game_hi) {
      if (fp_out) fp_out[n] = f;
      out[n++] = (uint32_t)(ra - g_game_base);
    }
    uintptr_t *next = (uintptr_t *)fp[0];
    if ((uintptr_t)next <= f) break;
    fp = next;
  }
  return n;
#endif
}

int hmp_game_callers(uint32_t *out, int max) { return hmp_game_frames(out, NULL, max); }

#ifdef _WIN32
// The game's rbx in its frame that returns to image offset ra (0 if not on the stack):
// the stack is unwound from here, frame by frame, from the unwind tables (each
// function's saved registers are put back on the way). Windows only: the Mac code
// reads what it needs from the frame records instead.
__attribute__((noinline)) uint64_t hmp_game_rbx_at(uint32_t ra) {
  if (!g_game_hi) return 0;
  CONTEXT ctx;
  RtlCaptureContext(&ctx);
  for (int depth = 0; depth < 40; depth++) {
    DWORD64 base = 0;
    PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx.Rip, &base, NULL);
    if (fn) {
      void *handler_data = NULL;
      DWORD64 establisher = 0;
      RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler_data, &establisher, NULL);
    } else { // a leaf function: its return address is on top of the stack
      ctx.Rip = *(const DWORD64 *)ctx.Rsp;
      ctx.Rsp += 8;
    }
    if (!ctx.Rip) return 0;
    if (ctx.Rip >= g_game_lo && ctx.Rip < g_game_hi && (uint32_t)(ctx.Rip - g_game_base) == ra)
      return ctx.Rbx;
  }
  return 0;
}
#endif

static bool hmp_RenderTexture(SDL_Renderer *r, SDL_Texture *t, const SDL_FRect *src,
                              const SDL_FRect *dst) {
  HOOK_ENTRY();
  g_n_tex++;
  bool hide = race_on_texture();
  if (g_dump) {
    char a[64], b[64];
    rect_str(a, sizeof a, src);
    rect_str(b, sizeof b, dst);
    fprintf(g_dump, "T tex=%d %dx%d src=%s dst=%s\n", tex_id(t), t ? t->w : 0, t ? t->h : 0, a,
            b);
  }
  return hide ? true : SDL_RenderTexture(r, t, src, dst);
}
DYLD_INTERPOSE(hmp_RenderTexture, SDL_RenderTexture)

static bool hmp_RenderGeometryRaw(SDL_Renderer *r, SDL_Texture *t, const float *xy,
                                  int xy_stride, const SDL_FColor *color, int color_stride,
                                  const float *uv, int uv_stride, int num_vertices,
                                  const void *indices, int num_indices, int size_indices) {
  HOOK_ENTRY();
  if (g_n_geo == 0 && xy && num_vertices > 0) {
    g_first_x = xy[0];
    g_first_y = xy[1];
  }
  g_n_geo++;
  g_n_verts += num_vertices;
  bool hide = false;
  if (!indices) {
    g_walk.n = hmp_game_frames(g_walk.ra, g_walk.fp, 16);
    g_walk.valid = true;
    map_on_geometry(r, t, xy, xy_stride, color, color_stride, uv, uv_stride, num_vertices);
    hide = race_on_geometry(t, xy, xy_stride, color, color_stride, uv, uv_stride, num_vertices);
    g_walk.valid = false;
  }
  if (g_dump && xy && num_vertices > 0) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < num_vertices; i++) {
      const float *p = (const float *)((const char *)xy + (size_t)i * (size_t)xy_stride);
      if (p[0] < x0) x0 = p[0];
      if (p[0] > x1) x1 = p[0];
      if (p[1] < y0) y0 = p[1];
      if (p[1] > y1) y1 = p[1];
    }
    const SDL_FColor *c0 = color;
    fprintf(g_dump, "G tex=%d %dx%d nv=%d ni=%d/%d box=%.1f,%.1f..%.1f,%.1f col=%.2f,%.2f,%.2f,%.2f\n",
            tex_id(t), t ? t->w : 0, t ? t->h : 0, num_vertices, num_indices, size_indices, x0,
            y0, x1, y1, c0 ? c0->r : -1.0f, c0 ? c0->g : -1.0f, c0 ? c0->b : -1.0f,
            c0 ? c0->a : -1.0f);
    uint32_t ra[8];
    int nra = hmp_game_callers(ra, 8);
    fprintf(g_dump, "  ra");
    for (int i = 0; i < nra; i++) fprintf(g_dump, " %x", ra[i]);
    fputc('\n', g_dump);
    // Every vertex, up to a budget per dump: x y [u v] [rgba].
    for (int i = 0; i < num_vertices && g_dump_verts < 60000; i++, g_dump_verts++) {
      const float *p = (const float *)((const char *)xy + (size_t)i * (size_t)xy_stride);
      fprintf(g_dump, "  %.2f %.2f", p[0], p[1]);
      if (uv) {
        const float *q = (const float *)((const char *)uv + (size_t)i * (size_t)uv_stride);
        fprintf(g_dump, "  uv %.4f %.4f", q[0], q[1]);
      }
      if (color) {
        const SDL_FColor *c =
            (const SDL_FColor *)((const char *)color + (size_t)i * (size_t)color_stride);
        fprintf(g_dump, "  c %.2f %.2f %.2f %.2f", c->r, c->g, c->b, c->a);
      }
      fputc('\n', g_dump);
    }
  }
  if (hide) return true;
  return SDL_RenderGeometryRaw(r, t, xy, xy_stride, color, color_stride, uv, uv_stride,
                               num_vertices, indices, num_indices, size_indices);
}
DYLD_INTERPOSE(hmp_RenderGeometryRaw, SDL_RenderGeometryRaw)

static bool hmp_SetRenderTarget(SDL_Renderer *r, SDL_Texture *t) {
  HOOK_ENTRY();
  if (g_dump) fprintf(g_dump, "R target=%d %dx%d\n", tex_id(t), t ? t->w : 0, t ? t->h : 0);
  return SDL_SetRenderTarget(r, t);
}
DYLD_INTERPOSE(hmp_SetRenderTarget, SDL_SetRenderTarget)

static bool hmp_RenderClear(SDL_Renderer *r) {
  HOOK_ENTRY();
  if (g_dump) {
    Uint8 cr, cg, cb, ca;
    SDL_GetRenderDrawColor(r, &cr, &cg, &cb, &ca);
    fprintf(g_dump, "C %u,%u,%u,%u\n", cr, cg, cb, ca);
  }
  wm_on_clear(); // the map is about to be drawn: the wider view
  return SDL_RenderClear(r);
}
DYLD_INTERPOSE(hmp_RenderClear, SDL_RenderClear)

// ---------------------------------------------------------------- textures / renderer

static SDL_Texture *hmp_CreateTexture(SDL_Renderer *r, Uint32 format, int access, int w, int h) {
  HOOK_ENTRY();
  SDL_Texture *t = SDL_CreateTexture(r, format, access, w, h);
  TexInfo *e = tex_find(t, true);
  hmp_log("texture #%d created %dx%d format=%08x access=%d", e ? e->id : -1, w, h, format, access);
  return t;
}
DYLD_INTERPOSE(hmp_CreateTexture, SDL_CreateTexture)

static SDL_Texture *hmp_CreateTextureFromSurface(SDL_Renderer *r, SDL_Surface *s) {
  HOOK_ENTRY();
  SDL_Texture *t = SDL_CreateTextureFromSurface(r, s);
  TexInfo *e = tex_find(t, true);
  if (e) e->hash = hash_surface(s);
  hmp_log("texture #%d from surface %dx%d format=%08x hash=%016llx", e ? e->id : -1,
        s ? s->w : 0, s ? s->h : 0, s ? s->format : 0, e ? (unsigned long long)e->hash : 0ull);
  return t;
}
DYLD_INTERPOSE(hmp_CreateTextureFromSurface, SDL_CreateTextureFromSurface)

static SDL_Renderer *hmp_CreateRenderer(SDL_Window *w, const char *name) {
  HOOK_ENTRY();
  SDL_Renderer *r = SDL_CreateRenderer(w, name);
  hmp_log("CreateRenderer(%s) -> %p (%s)", name ? name : "default", (void *)r,
        r ? SDL_GetRendererName(r) : SDL_GetError());
  if (r && !g_renderer) g_renderer = r;
  if (!g_game_hi) game_text_range();
  return r;
}
DYLD_INTERPOSE(hmp_CreateRenderer, SDL_CreateRenderer)

// ---------------------------------------------------------------- save folder

static char *hmp_GetPrefPath(const char *org, const char *app) {
  HOOK_ENTRY();
  if (!g_profile[0]) {
    char *p = SDL_GetPrefPath(org, app);
    hmp_log("GetPrefPath(%s, %s) -> %s (NOT redirected: HMP_PROFILE unset)", org, app,
          p ? p : "(null)");
    return p;
  }
  mkdirs(g_profile);
  size_t n = strlen(g_profile);
  char *s = SDL_malloc(n + 2); // the game frees this with SDL_free
  if (!s) return NULL;
  memcpy(s, g_profile, n + 1);
  if (n == 0 || !plat_is_sep(s[n - 1])) {
#ifdef _WIN32
    s[n] = '\\';
#else
    s[n] = '/';
#endif
    s[n + 1] = 0;
  }
  hmp_log("GetPrefPath(%s, %s) -> %s", org, app, s);
  return s;
}
DYLD_INTERPOSE(hmp_GetPrefPath, SDL_GetPrefPath)

// ---------------------------------------------------------------- input

static void log_input(const SDL_Event *e, const char *src) {
  switch (e->type) {
  case SDL_EVENT_KEY_DOWN:
    if (!e->key.repeat)
      hmp_log("%s: key down scancode=%u key=0x%x mod=0x%x", src, e->key.scancode, e->key.key,
            e->key.mod);
    break;
  case SDL_EVENT_KEY_UP:
    hmp_log("%s: key up scancode=%u", src, e->key.scancode);
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    hmp_log("%s: mouse %u %s at %.1f,%.1f clicks=%u", src, e->button.button,
          e->button.down ? "down" : "up", e->button.x, e->button.y, e->button.clicks);
    break;
  case SDL_EVENT_MOUSE_WHEEL:
    hmp_log("%s: wheel %.2f,%.2f at %.1f,%.1f", src, e->wheel.x, e->wheel.y, e->wheel.mouse_x,
          e->wheel.mouse_y);
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (g_input_log >= 2) hmp_log("%s: motion %.1f,%.1f", src, e->motion.x, e->motion.y);
    break;
  case SDL_EVENT_TEXT_INPUT:
    hmp_log("%s: text '%s'", src, e->text.text ? e->text.text : "");
    break;
  case SDL_EVENT_QUIT:
    hmp_log("%s: quit", src);
    break;
  default:
    if (g_input_log >= 2) hmp_log("%s: event %x", src, (unsigned)e->type);
    break;
  }
}

static void track_input(const SDL_Event *e) {
  switch (e->type) {
  case SDL_EVENT_KEY_DOWN:
  case SDL_EVENT_KEY_UP:
    if (e->key.which) g_kbd_which = e->key.which;
    break;
  case SDL_EVENT_MOUSE_MOTION:
    g_mouse_x = e->motion.x;
    g_mouse_y = e->motion.y;
    if (e->motion.which) g_mouse_which = e->motion.which;
    if (g_pend_n == 0) { // keep queued-move deltas relative to the real cursor
      g_q_mouse_x = g_mouse_x;
      g_q_mouse_y = g_mouse_y;
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (e->button.which) g_mouse_which = e->button.which;
    if (e->button.button >= 1 && e->button.button <= 5) {
      Uint32 bit = 1u << (e->button.button - 1);
      if (e->button.down) g_mouse_buttons |= bit;
      else g_mouse_buttons &= ~bit;
    }
    break;
  default:
    break;
  }
}

static bool hmp_PollEvent(SDL_Event *e) {
  HOOK_ENTRY();
  SDL_Event *out = e;
  if (!e) { // the game only asks whether an event is waiting
    for (int i = 0; i < g_pend_n; i++)
      if (g_pend[i].due <= g_frame) return true;
    return SDL_PollEvent(NULL);
  }
  if (pop_due_event(out)) {
    track_input(out);
    if (g_input_log && out->type != SDL_EVENT_MOUSE_MOTION) log_input(out, "injected");
    return true;
  }
  for (;;) {
    bool got = SDL_PollEvent(e);
    if (!got) {
      wm_events_done(); // the game's update is next
      return false;
    }
    track_input(e);
    if (g_input_log) log_input(e, "input");
    if (!mp_event(e)) return true; // the mod's panel and race screen keep their input
  }
}
DYLD_INTERPOSE(hmp_PollEvent, SDL_PollEvent)

// ---------------------------------------------------------------- load / unload

#ifdef _WIN32
static void hmp_load(void) {
#else
__attribute__((constructor)) static void hmp_load(void) {
#endif
  g_start_ns = plat_mono_ns();
  const char *home = getenv("HMP_HOME");
  if (home && *home) snprintf(g_home, sizeof g_home, "%s", home);
  else if (!plat_getcwd(g_home, sizeof g_home)) snprintf(g_home, sizeof g_home, ".");
  size_t n = strlen(g_home);
  while (n > 1 && plat_is_sep(g_home[n - 1]) && g_home[n - 2] != ':') g_home[--n] = 0;

  char dir[1100];
  snprintf(dir, sizeof dir, "%s/shots", g_home);
  mkdirs(dir);
  snprintf(dir, sizeof dir, "%s/dumps", g_home);
  mkdirs(dir);
  char logpath[1100];
  path_in_home(logpath, sizeof logpath, "hook.log");
  g_log = fopen(logpath, "w");
  if (g_log) setvbuf(g_log, NULL, _IOLBF, 0);

  const char *profile = getenv("HMP_PROFILE");
  if (profile) snprintf(g_profile, sizeof g_profile, "%s", profile);
  char prof_report[600];
  profile_pick(g_profile, sizeof g_profile, prof_report, sizeof prof_report); // the ranch to play (profile.h)
  const char *ov = getenv("HMP_OVERLAY");
  if (ov) g_overlay = atoi(ov) != 0;
  const char *il = getenv("HMP_INPUT_LOG");
  if (il) g_input_log = atoi(il);

  hmp_log("Horsey MP hook loaded into pid %d", plat_getpid());
  hmp_log("home %s", g_home);
  hmp_log("save folder %s", g_profile[0] ? g_profile : "(game default)");
  if (prof_report[0]) hmp_log("ranch:%s", prof_report);
  const char *script = getenv("HMP_SCRIPT");
  if (script && *script) {
    script_add_text(script);
    hmp_log("start script: %s", script);
  }
  // A stale command file from an earlier run must not replay.
  char cmd[1100];
  path_in_home(cmd, sizeof cmd, "cmd");
  plat_unlink(cmd);
  write_file_atomic("mark", "");
  const char *care = getenv("HMP_CARE");
  if (care && *care) race_set_care(race_care_parse(care));
  mp_init();
}

static void hmp_unload_now(void) {
  static bool done;
  if (done) return;
  done = true;
  hmp_log("game exiting after %llu frames", (unsigned long long)g_frame);
  mp_shutdown();
  if (g_dump) fclose(g_dump);
  if (g_log) fclose(g_log);
  g_dump = NULL;
  g_log = NULL;
}

#ifndef _WIN32
__attribute__((destructor)) static void hmp_unload(void) { hmp_unload_now(); }
#endif

// The game returns from main right after SDL_Quit (it has saved by then), and C++
// then tears down its globals. One of them (a list, Crispr+92a88) sometimes crashes
// there, and macOS then asks at the next start whether to reopen the game's windows,
// which holds the game at its first frame. So: SDL's own shutdown, ours, and out.
// (Windows has no such question, and the Windows build is not checked for when it
// saves, so there the game goes on to finish as usual.)
static void hmp_Quit(void) {
  HOOK_ENTRY();
  SDL_Quit();
  hmp_unload_now();
  fflush(NULL);
#ifndef _WIN32
  _exit(0);
#endif
}
DYLD_INTERPOSE(hmp_Quit, SDL_Quit)

// The game's sound: each stream it opens is noted, so the panel can mute it (src/sound.c).
static SDL_AudioStream *hmp_OpenAudioDeviceStream(SDL_AudioDeviceID devid, const SDL_AudioSpec *spec,
                                                  SDL_AudioStreamCallback callback, void *userdata) {
  HOOK_ENTRY();
#ifdef _WIN32
  typedef SDL_AudioStream *(*OpenFn)(SDL_AudioDeviceID, const SDL_AudioSpec *, SDL_AudioStreamCallback, void *);
  OpenFn real = (OpenFn)(uintptr_t)plat_sdl_sym("SDL_OpenAudioDeviceStream"); // (not imported: see SDL3.def)
  SDL_AudioStream *s = real ? real(devid, spec, callback, userdata) : NULL;
#else
  SDL_AudioStream *s = SDL_OpenAudioDeviceStream(devid, spec, callback, userdata);
#endif
  sound_game_stream(s);
  return s;
}
DYLD_INTERPOSE(hmp_OpenAudioDeviceStream, SDL_OpenAudioDeviceStream)

#ifdef _WIN32
// ---------------------------------------------------------------- Windows: the hooks
//
// tools/win/hmp_launch.c starts the game suspended and loads this DLL into it before
// its first instruction runs. By then the system has loaded SDL3.dll and filled in
// the game's import table, so DllMain points the game's entries for the functions
// above at ours. Our own calls go to SDL3.dll through our own import table, which
// stays as it is, just as dyld interposing leaves the interposing library alone.

static const struct {
  const char *name;
  void *hook;
} k_hooks[] = {
    {"SDL_RenderPresent", (void *)hmp_RenderPresent},
    {"SDL_RenderTexture", (void *)hmp_RenderTexture},
    {"SDL_RenderGeometryRaw", (void *)hmp_RenderGeometryRaw},
    {"SDL_SetRenderTarget", (void *)hmp_SetRenderTarget},
    {"SDL_RenderClear", (void *)hmp_RenderClear},
    {"SDL_CreateTexture", (void *)hmp_CreateTexture},
    {"SDL_CreateTextureFromSurface", (void *)hmp_CreateTextureFromSurface},
    {"SDL_CreateRenderer", (void *)hmp_CreateRenderer},
    {"SDL_GetPrefPath", (void *)hmp_GetPrefPath},
    {"SDL_PollEvent", (void *)hmp_PollEvent},
    {"SDL_Quit", (void *)hmp_Quit},
    {"SDL_OpenAudioDeviceStream", (void *)hmp_OpenAudioDeviceStream},
};
#define N_HOOKS (sizeof k_hooks / sizeof k_hooks[0])

static HMODULE g_self;
static char g_hook_report[512]; // logged once the log is open

// Points the import table entries of one module that hold a hooked SDL3 function at
// our hook. Returns how many it changed.
static int patch_module(HMODULE mod, HMODULE sdl, void *const real[N_HOOKS]) {
  const uint8_t *b = (const uint8_t *)mod;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)b;
  if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
  const IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir->VirtualAddress || !dir->Size) return 0;
  int changed = 0;
  for (const IMAGE_IMPORT_DESCRIPTOR *d = (const IMAGE_IMPORT_DESCRIPTOR *)(b + dir->VirtualAddress);
       d->Name; d++) {
    // only what the module imports from SDL3.dll (by its handle: the name may differ)
    HMODULE from = GetModuleHandleA((const char *)(b + d->Name));
    if (from != sdl) continue;
    for (IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(b + d->FirstThunk); t->u1.Function; t++) {
      for (size_t k = 0; k < N_HOOKS; k++) {
        if (!real[k] || (void *)(uintptr_t)t->u1.Function != real[k]) continue;
        DWORD old;
        if (VirtualProtect(&t->u1.Function, sizeof t->u1.Function, PAGE_READWRITE, &old)) {
          t->u1.Function = (ULONG_PTR)k_hooks[k].hook;
          VirtualProtect(&t->u1.Function, sizeof t->u1.Function, old, &old);
          changed++;
        }
        break;
      }
    }
  }
  return changed;
}

// Every module that imports SDL3.dll (the game, and any helper library of its own)
// except SDL3 itself and this mod.
static void install_hooks(void) {
  HMODULE sdl = GetModuleHandleA("SDL3.dll");
  if (!sdl) {
    snprintf(g_hook_report, sizeof g_hook_report, "SDL3.dll is not loaded: no hooks");
    return;
  }
  void *real[N_HOOKS];
  for (size_t k = 0; k < N_HOOKS; k++)
    real[k] = (void *)(uintptr_t)GetProcAddress(sdl, k_hooks[k].name);
  HMODULE mods[1024];
  DWORD bytes = 0;
  int total = 0, in_game = 0;
  typedef BOOL(WINAPI * EnumFn)(HANDLE, HMODULE *, DWORD, LPDWORD);
  EnumFn enum_mods = (EnumFn)(void (*)(void))GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                            "K32EnumProcessModules");
  if (!enum_mods || !enum_mods(GetCurrentProcess(), mods, sizeof mods, &bytes)) {
    mods[0] = GetModuleHandleW(NULL);
    bytes = sizeof mods[0];
  }
  for (DWORD i = 0; i < bytes / sizeof mods[0] && i < 1024; i++) {
    if (mods[i] == sdl || mods[i] == g_self) continue;
    int c = patch_module(mods[i], sdl, real);
    total += c;
    if (mods[i] == GetModuleHandleW(NULL)) in_game = c;
  }
  snprintf(g_hook_report, sizeof g_hook_report,
           "import table: %d hook%s in the game, %d in all (of %d functions)", in_game,
           in_game == 1 ? "" : "s", total, (int)N_HOOKS);
}

// The Steam build of Horsey Game for Windows has SDL3 built into Horsey.exe: there is
// no SDL3.dll and no import table to patch. SDL built that way still goes through its
// "dynamic API": every SDL call jumps through a table, which SDL fills at the first
// call. If SDL3_DYNAMIC_API names a library, SDL asks that library's SDL_DYNAPI_entry
// to fill the table instead. The launcher points it at this DLL. We have SDL3.dll
// (shipped next to us, version 3.4.4 or newer) fill the table, then swap the entries
// for the functions above for our hooks. From then on the game's SDL calls all go
// to SDL3.dll, and our own calls reach it directly through our import table.
// Before hook.log is open (it opens at the first hooked call): one line in
// HMP_HOME\start.log, so a start that never gets that far still says why.
static void early_note(const char *msg) {
  wchar_t p[1100];
  DWORD n = GetEnvironmentVariableW(L"HMP_HOME", p, 1024);
  if (!n || n >= 1024) return;
  wcscat(p, L"\\start.log");
  HANDLE h = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
  if (h == INVALID_HANDLE_VALUE) return;
  DWORD w;
  WriteFile(h, msg, (DWORD)strlen(msg), &w, NULL);
  WriteFile(h, "\r\n", 2, &w, NULL);
  CloseHandle(h);
}

__declspec(dllexport) int SDL_DYNAPI_entry(Uint32 apiver, void *table, Uint32 tablesize) {
  HMODULE sdl = GetModuleHandleA("SDL3.dll");
  typedef int (*EntryFn)(Uint32, void *, Uint32);
  EntryFn real_entry = sdl ? (EntryFn)(void (*)(void))GetProcAddress(sdl, "SDL_DYNAPI_entry") : NULL;
  if (!real_entry) {
    snprintf(g_hook_report, sizeof g_hook_report, "dynamic API: no SDL3.dll to hand the game to");
    return -1;
  }
  int rc = real_entry(apiver, table, tablesize);
  if (rc != 0) {
    early_note("dynamic API: SDL3.dll refused the game's table");
    // SDL3.dll is older than the game's SDL: the game falls back to its own, unhooked
    snprintf(g_hook_report, sizeof g_hook_report,
             "dynamic API: SDL3.dll refused the game's table (version %u, %u bytes); "
             "it needs to be as new as the game's SDL",
             (unsigned)apiver, (unsigned)tablesize);
    return rc;
  }
  void **slot = (void **)table;
  size_t n = tablesize / sizeof(void *);
  int hooked = 0;
  for (size_t k = 0; k < N_HOOKS; k++) {
    void *real = (void *)(uintptr_t)GetProcAddress(sdl, k_hooks[k].name);
    if (!real) continue;
    // SDL3.dll fills the table with its internal functions (SDL_Foo_REAL), not its
    // exports. Each export is a jump through SDL3.dll's own table, "jmp [rip+d]"
    // (48 FF 25 d, or FF 25 d), whose entry holds the internal function.
    const uint8_t *b = (const uint8_t *)real;
    int at = b[0] == 0x48 && b[1] == 0xFF && b[2] == 0x25 ? 3 : b[0] == 0xFF && b[1] == 0x25 ? 2 : 0;
    if (at) {
      int32_t d;
      memcpy(&d, b + at, sizeof d);
      real = *(void *const *)(b + at + 4 + d);
    }
    for (size_t i = 0; i < n; i++)
      if (slot[i] == real) {
        slot[i] = k_hooks[k].hook;
        hooked++;
        break;
      }
  }
  snprintf(g_hook_report, sizeof g_hook_report,
           "dynamic API: game's SDL handed to SDL3.dll, %d of %d functions hooked", hooked,
           (int)N_HOOKS);
  early_note(g_hook_report);
  return 0;
}

// ---------------------------------------------------------------- Windows: the save folder
//
// The Steam build for Windows keeps its save (save1.dat, settings.xml, log.txt) in
// a "save" folder next to Horsey.exe, not in SDL_GetPrefPath. So we also point the
// game's file calls (and SDL3.dll's, which does the game's SDL file I/O once the
// dynamic API hands it over) at HMP_PROFILE: any path inside <game folder>\save is
// rewritten to the same path inside the profile. Everything else is left alone.

static wchar_t g_save_w[1024];    // <game folder>\save
static wchar_t g_profile_w[1024]; // HMP_PROFILE, no trailing backslash
static size_t g_save_len;
static char g_file_report[256];

// path, or its redirected form in buf
static const wchar_t *redir_w(const wchar_t *path, wchar_t *buf, size_t n) {
  if (!path || !g_save_len) return path;
  wchar_t full[1024];
  DWORD len = GetFullPathNameW(path, 1024, full, NULL);
  if (!len || len >= 1024) return path;
  if (_wcsnicmp(full, g_save_w, g_save_len) || (full[g_save_len] && full[g_save_len] != L'\\'))
    return path;
  _snwprintf(buf, n, L"%ls%ls", g_profile_w, full + g_save_len);
  buf[n - 1] = 0;
  return buf;
}

static const wchar_t *redir_a(const char *path, wchar_t *buf, size_t n) {
  if (!path) return NULL;
  wchar_t w[1024];
  if (!MultiByteToWideChar(CP_ACP, 0, path, -1, w, 1024)) return NULL;
  const wchar_t *r = redir_w(w, buf, n);
  if (r == w) { // not redirected: hand back the converted name
    wcsncpy(buf, w, n);
    buf[n - 1] = 0;
  }
  return buf;
}

#define RB wchar_t b1[1024]
static HANDLE WINAPI f_CreateFileW(LPCWSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c,
                                   DWORD f, HANDLE t) {
  RB;
  return CreateFileW(redir_w(p, b1, 1024), a, s, sa, c, f, t);
}
static HANDLE WINAPI f_CreateFileA(LPCSTR p, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD c,
                                   DWORD f, HANDLE t) {
  RB;
  const wchar_t *w = redir_a(p, b1, 1024);
  return w ? CreateFileW(w, a, s, sa, c, f, t) : CreateFileA(p, a, s, sa, c, f, t);
}
static BOOL WINAPI f_CreateDirectoryW(LPCWSTR p, LPSECURITY_ATTRIBUTES sa) {
  RB;
  return CreateDirectoryW(redir_w(p, b1, 1024), sa);
}
static BOOL WINAPI f_CreateDirectoryA(LPCSTR p, LPSECURITY_ATTRIBUTES sa) {
  RB;
  const wchar_t *w = redir_a(p, b1, 1024);
  return w ? CreateDirectoryW(w, sa) : CreateDirectoryA(p, sa);
}
static BOOL WINAPI f_DeleteFileW(LPCWSTR p) {
  RB;
  return DeleteFileW(redir_w(p, b1, 1024));
}
static BOOL WINAPI f_RemoveDirectoryW(LPCWSTR p) {
  RB;
  return RemoveDirectoryW(redir_w(p, b1, 1024));
}
static BOOL WINAPI f_MoveFileExW(LPCWSTR p, LPCWSTR q, DWORD fl) {
  RB;
  wchar_t b2[1024];
  return MoveFileExW(redir_w(p, b1, 1024), redir_w(q, b2, 1024), fl);
}
static BOOL WINAPI f_MoveFileExA(LPCSTR p, LPCSTR q, DWORD fl) {
  RB;
  wchar_t b2[1024];
  const wchar_t *w1 = redir_a(p, b1, 1024), *w2 = redir_a(q, b2, 1024);
  return w1 && w2 ? MoveFileExW(w1, w2, fl) : MoveFileExA(p, q, fl);
}
static BOOL WINAPI f_CopyFileExW(LPCWSTR p, LPCWSTR q, LPPROGRESS_ROUTINE r, LPVOID d, LPBOOL c,
                                 DWORD fl) {
  RB;
  wchar_t b2[1024];
  return CopyFileExW(redir_w(p, b1, 1024), redir_w(q, b2, 1024), r, d, c, fl);
}
static BOOL WINAPI f_GetFileAttributesExW(LPCWSTR p, GET_FILEEX_INFO_LEVELS l, LPVOID i) {
  RB;
  return GetFileAttributesExW(redir_w(p, b1, 1024), l, i);
}
static DWORD WINAPI f_GetFileAttributesW(LPCWSTR p) {
  RB;
  return GetFileAttributesW(redir_w(p, b1, 1024));
}
static HANDLE WINAPI f_FindFirstFileExW(LPCWSTR p, FINDEX_INFO_LEVELS l, LPVOID d,
                                        FINDEX_SEARCH_OPS o, LPVOID f, DWORD fl) {
  RB;
  return FindFirstFileExW(redir_w(p, b1, 1024), l, d, o, f, fl);
}
#undef RB

static const struct {
  const char *name;
  void *hook;
} k_file_hooks[] = {
    {"CreateFileW", (void *)f_CreateFileW},
    {"CreateFileA", (void *)f_CreateFileA},
    {"CreateDirectoryW", (void *)f_CreateDirectoryW},
    {"CreateDirectoryA", (void *)f_CreateDirectoryA},
    {"DeleteFileW", (void *)f_DeleteFileW},
    {"RemoveDirectoryW", (void *)f_RemoveDirectoryW},
    {"MoveFileExW", (void *)f_MoveFileExW},
    {"MoveFileExA", (void *)f_MoveFileExA},
    {"CopyFileExW", (void *)f_CopyFileExW},
    {"GetFileAttributesExW", (void *)f_GetFileAttributesExW},
    {"GetFileAttributesW", (void *)f_GetFileAttributesW},
    {"FindFirstFileExW", (void *)f_FindFirstFileExW},
};
#define N_FILE_HOOKS (sizeof k_file_hooks / sizeof k_file_hooks[0])

// Points a module's imports of the functions above (by name, from any DLL) at ours.
static int patch_file_imports(HMODULE mod) {
  const uint8_t *b = (const uint8_t *)mod;
  const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)b;
  if (!b || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
  const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + dos->e_lfanew);
  if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
  const IMAGE_DATA_DIRECTORY *dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  if (!dir->VirtualAddress || !dir->Size) return 0;
  int changed = 0;
  for (const IMAGE_IMPORT_DESCRIPTOR *d = (const IMAGE_IMPORT_DESCRIPTOR *)(b + dir->VirtualAddress);
       d->Name; d++) {
    if (!d->OriginalFirstThunk) continue; // no names to go by
    const IMAGE_THUNK_DATA *names = (const IMAGE_THUNK_DATA *)(b + d->OriginalFirstThunk);
    IMAGE_THUNK_DATA *t = (IMAGE_THUNK_DATA *)(b + d->FirstThunk);
    for (; names->u1.AddressOfData; names++, t++) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
      const char *fn = (const char *)((const IMAGE_IMPORT_BY_NAME *)(b + names->u1.AddressOfData))->Name;
      for (size_t k = 0; k < N_FILE_HOOKS; k++) {
        if (strcmp(fn, k_file_hooks[k].name)) continue;
        DWORD old;
        if (VirtualProtect(&t->u1.Function, sizeof t->u1.Function, PAGE_READWRITE, &old)) {
          t->u1.Function = (ULONG_PTR)k_file_hooks[k].hook;
          VirtualProtect(&t->u1.Function, sizeof t->u1.Function, old, &old);
          changed++;
        }
        break;
      }
    }
  }
  return changed;
}

static char g_ranch_report[600];

static void install_save_redirect(void) {
  // the ranch to play (profile.h), before anything asks for the folder: HMP_PROFILE is
  // pointed at it, so the redirect below and hmp_load see the same folder
  const char *env = getenv("HMP_PROFILE");
  if (env && *env) {
    char dir[1024], put[1100];
    snprintf(dir, sizeof dir, "%s", env);
    profile_pick(dir, sizeof dir, g_ranch_report, sizeof g_ranch_report);
    snprintf(put, sizeof put, "HMP_PROFILE=%s", dir);
    _putenv(put);
  }
  if (!GetEnvironmentVariableW(L"HMP_PROFILE", g_profile_w, 1024) || !g_profile_w[0]) {
    snprintf(g_file_report, sizeof g_file_report, "save folder: HMP_PROFILE unset, not redirected");
    return;
  }
  size_t n = wcslen(g_profile_w);
  while (n > 3 && g_profile_w[n - 1] == L'\\') g_profile_w[--n] = 0;
  CreateDirectoryW(g_profile_w, NULL);
  GetModuleFileNameW(NULL, g_save_w, 1000);
  wchar_t *s = wcsrchr(g_save_w, L'\\');
  if (!s) return;
  wcscpy(s, L"\\save");
  g_save_len = wcslen(g_save_w);
  int c = patch_file_imports(GetModuleHandleW(NULL));
  HMODULE sdl = GetModuleHandleA("SDL3.dll");
  int c2 = sdl ? patch_file_imports(sdl) : 0;
  snprintf(g_file_report, sizeof g_file_report,
           "save folder: %ls redirected to the profile (%d file calls in the game, %d in SDL3.dll)",
           g_save_w, c, c2);
}

static void hmp_ensure_loaded(void) {
  static bool s_loaded;
  if (s_loaded) return;
  s_loaded = true;
  hmp_load();
  if (g_hook_report[0]) hmp_log("%s", g_hook_report);
  if (g_file_report[0]) hmp_log("%s", g_file_report);
  if (g_ranch_report[0]) hmp_log("ranch (at the start):%s", g_ranch_report);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
  (void)reserved;
  if (reason == DLL_PROCESS_ATTACH) {
    g_self = inst;
    DisableThreadLibraryCalls(inst);
    install_hooks();
    install_save_redirect();
    early_note(g_hook_report);
    early_note(g_file_report);
  } else if (reason == DLL_PROCESS_DETACH && g_log) {
    fflush(g_log); // the game ended without SDL_Quit: keep the log, touch nothing else
  }
  return TRUE;
}
#endif
