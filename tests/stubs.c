// Stand-ins for what the tests leave out: SDL3 (the game's framework), hook.c (the
// interposing, which needs the game) and net.c (sockets). Drawing does nothing, the
// game is "not recognised" (hmp_game_base 0), and the network is a queue.
#include "test.h"

#include "../src/hmp.h"
#include "../src/net.h"
#include "../src/plat.h"
#include "../src/sdl_min.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <unistd.h>
#endif

// ---- SDL3
uint64_t t_ticks_ns = 1000000000ull;
Uint64 SDL_GetTicksNS(void) { return t_ticks_ns; }
bool SDL_GetCurrentRenderOutputSize(SDL_Renderer *r, int *w, int *h) {
  if (w) *w = 1440;
  if (h) *h = 810;
  return true;
}
bool SDL_GetRenderDrawBlendMode(SDL_Renderer *r, SDL_BlendMode *m) {
  if (m) *m = 0;
  return true;
}
bool SDL_GetRenderDrawColor(SDL_Renderer *r, Uint8 *cr, Uint8 *cg, Uint8 *cb, Uint8 *ca) {
  if (cr) *cr = 0;
  if (cg) *cg = 0;
  if (cb) *cb = 0;
  if (ca) *ca = 255;
  return true;
}
bool SDL_GetRenderScale(SDL_Renderer *r, float *sx, float *sy) {
  if (sx) *sx = 1;
  if (sy) *sy = 1;
  return true;
}
bool SDL_RenderDebugText(SDL_Renderer *r, float x, float y, const char *s) { return true; }
bool SDL_RenderFillRect(SDL_Renderer *r, const SDL_FRect *rect) { return true; }
bool SDL_RenderRect(SDL_Renderer *r, const SDL_FRect *rect) { return true; }
bool SDL_RenderGeometryRaw(SDL_Renderer *r, SDL_Texture *t, const float *xy, int xy_stride,
                           const SDL_FColor *c, int c_stride, const float *uv, int uv_stride,
                           int nv, const void *idx, int nidx, int size_idx) {
  return true;
}
bool SDL_SetRenderDrawBlendMode(SDL_Renderer *r, SDL_BlendMode m) { return true; }
bool SDL_SetRenderDrawColor(SDL_Renderer *r, Uint8 cr, Uint8 cg, Uint8 cb, Uint8 ca) { return true; }
bool SDL_SetRenderScale(SDL_Renderer *r, float sx, float sy) { return true; }
bool SDL_SetRenderClipRect(SDL_Renderer *r, const SDL_Rect *rect) { return true; }
bool SDL_GetRenderClipRect(SDL_Renderer *r, SDL_Rect *rect) { return false; }
bool SDL_RenderClipEnabled(SDL_Renderer *r) { return false; }
SDL_Window *SDL_GetRenderWindow(SDL_Renderer *r) { return NULL; }
bool SDL_StartTextInput(SDL_Window *w) { return true; }
bool SDL_StopTextInput(SDL_Window *w) { return true; }
bool SDL_TextInputActive(SDL_Window *w) { return false; }
bool SDL_SetClipboardText(const char *text) { return true; }
char *SDL_GetClipboardText(void) { return NULL; }
void SDL_free(void *mem) { free(mem); }

// ---- hook.c
void hmp_log(const char *fmt, ...) {
  static int verbose = -1;
  if (verbose < 0) verbose = getenv("HMP_TEST_LOG") != NULL;
  if (!verbose) return;
  va_list ap;
  va_start(ap, fmt);
  fputs("  log: ", stderr);
  vfprintf(stderr, fmt, ap);
  fputc('\n', stderr);
  va_end(ap);
}
// Files the mod writes (records, loans, trades) go to a fresh directory per run.
const char *hmp_home(void) {
  static char dir[512];
  if (!dir[0]) {
#ifdef _WIN32
    const char *tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s\\hmp-test-%u", tmp && *tmp ? tmp : ".", plat_random32());
    plat_mkdir(dir);
#else
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/hmp-test-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp(dir)) snprintf(dir, sizeof dir, "/nonexistent-hmp-test");
#endif
  }
  return dir;
}
uint64_t hmp_frame(void) { return 0; }
uintptr_t hmp_game_base(void) { return 0; }
bool game_build_known(void) { return false; }
uint64_t hmp_game_rbx_at(uint32_t ra) { return 0; }
int hmp_game_frames(uint32_t *out, uintptr_t *fp, int max) { return 0; }
uint64_t hmp_tex_hash(const SDL_Texture *t) { return 0; }
SDL_Texture *hmp_tex_by_hash(uint64_t hash) { return NULL; }
void hmp_click_world(float wx, float wy) {}
void hmp_drag_world(float x1, float y1, float x2, float y2) {}
void hmp_drag_world_hold(float x1, float y1, float x2, float y2, int hold, int steps) {}

// ---- net.c
#define QMAX 64
static struct {
  int len;
  uint8_t data[16384];
} g_q[QMAX];
static int g_qn;
int t_net_sent;
uint32_t t_net_from_ip = 0x0100007f;
uint16_t t_net_from_port = 0x3fbb;

void t_net_push(const void *data, int len) {
  if (g_qn >= QMAX || len < 0 || len > (int)sizeof g_q[0].data) return;
  memcpy(g_q[g_qn].data, data, (size_t)len);
  g_q[g_qn].len = len;
  g_qn++;
}

bool net_open(const char *bind_host, int port) { return true; }
int net_port(void) { return 47800; }
bool net_lookup_start(const char *host_port) { return true; }
int net_lookup_poll(NetAddr *out) {
  out->ip = t_net_from_ip;
  out->port = t_net_from_port;
  return NET_LOOKUP_OK;
}
void net_addr_str(const NetAddr *a, char *out, size_t n) { snprintf(out, n, "test:%u", (unsigned)a->ip); }
void net_send(const NetAddr *to, const void *data, size_t len) { t_net_sent++; }
int net_recv(void *buf, size_t cap, NetAddr *from) {
  if (!g_qn) return -1;
  int n = g_q[0].len < (int)cap ? g_q[0].len : (int)cap;
  memcpy(buf, g_q[0].data, (size_t)n);
  memmove(&g_q[0], &g_q[1], sizeof g_q[0] * (size_t)(g_qn - 1));
  g_qn--;
  from->ip = t_net_from_ip;
  from->port = t_net_from_port;
  return n;
}
bool net_relay_open(const char *relay, const char *code) { return false; }
int net_relay_state(void) { return NET_RELAY_OFF; }
const char *net_relay_code(void) { return ""; }
int net_relay_error(void) { return 0; }
void net_tick(void) {}
void net_lan_ip(char *out, size_t n) {
  if (n) out[0] = 0;
}
void net_close(void) {}
uint8_t t_beacon[256];
int t_beacon_len, t_find_open;
void net_beacon(const char *bind_host, const void *data, size_t len) {
  t_beacon_len = len < sizeof t_beacon ? (int)len : (int)sizeof t_beacon;
  memcpy(t_beacon, data, (size_t)t_beacon_len);
}
static struct {
  int len;
  uint8_t data[256];
  NetAddr from;
} g_fq[8];
static int g_fqn;
void t_find_push(const void *data, int len, uint32_t ip, uint16_t port) {
  if (g_fqn >= 8 || len < 0 || len > (int)sizeof g_fq[0].data) return;
  memcpy(g_fq[g_fqn].data, data, (size_t)len);
  g_fq[g_fqn].len = len;
  g_fq[g_fqn].from.ip = ip;
  g_fq[g_fqn].from.port = port;
  g_fqn++;
}
bool net_find_listen(const char *bind_host) {
  t_find_open = 1;
  return true;
}
int net_find_recv(void *buf, size_t cap, NetAddr *from) {
  if (!g_fqn) return -1;
  int n = g_fq[0].len < (int)cap ? g_fq[0].len : (int)cap;
  memcpy(buf, g_fq[0].data, (size_t)n);
  *from = g_fq[0].from;
  memmove(&g_fq[0], &g_fq[1], sizeof g_fq[0] * (size_t)(g_fqn - 1));
  g_fqn--;
  return n;
}
void net_find_close(void) { t_find_open = 0; }

int t_quit_calls;
void hmp_quit_game(void) { t_quit_calls++; }
