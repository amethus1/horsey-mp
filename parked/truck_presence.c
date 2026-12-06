// PARKED (2026-12-05): truck presence on the overworld map, set aside so horse
// racing comes first. Not built; needs hmp_out_size/hmp_mouse/hmp_window_size/
// hmp_tex_hash/hmp_tex_by_hash accessors in hook.c and calls from the hooks.

// Milestone 1, presence: every copy tells its peers where its truck is and how it
// is drawn, and draws the other players' trucks into its own world with a name
// label (or an arrow at the window edge when they are off screen).
//
// How the truck is found and drawn:
//   - At the first draw call of a frame we read, from the game's memory, the camera
//     (top-left corner of the view, world px) and the entity the camera follows. When
//     that entity is the player's truck (checked by its C++ vtable) we know where the
//     truck is in the world.
//   - Draw calls that land inside the truck's rectangle are the truck's own sprites;
//     we copy them (vertices relative to the truck, texture identified by a hash of
//     its pixels) and send them to peers ~30 times a second.
//   - Remote trucks are drawn right after our own truck in the same frame, so they
//     sit in the world (under the game's UI), using our own copy of the same texture.
//
// Environment: HMP_NAME (label, default: the copy's name), HMP_PORT (UDP, default
// 47800), HMP_BIND (default 0.0.0.0), HMP_PEERS (HOST:PORT,...), HMP_ROOM (shared
// word; copies with different rooms ignore each other).
// Commands: connect HOST:PORT | name NAME
#include "hmp.h"
#include "net.h"
#include "sdl_min.h"

#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- the game (arm64 slice of Horsey Game build 27098912; see README) ----
#if defined(__arm64__)
#define GAME_KNOWN 1
#else
#define GAME_KNOWN 0 // the Intel slice has different offsets that are not mapped yet
#endif
#define OFF_GAME_PTR 0x1202e8     // Crispr global: pointer to the main game object
#define OFF_TRUCK_VTABLE 0x113348 // Crispr: vtable of the player's truck class
#define OFF_CAM 0xfc              // game object: camera top-left, world px (2 x f32)
#define OFF_CAM_TARGET 0x2f8      // game object: entity the camera follows
#define OFF_POS 0x28              // entity: position, world px (2 x f32), sprite centre
#define VIEW_W 320.0f             // the view is 320 world px wide

// The truck's sprites lie within this box around its position (world px).
#define TRUCK_LEFT 20.0f
#define TRUCK_RIGHT 20.0f
#define TRUCK_UP 14.0f
#define TRUCK_DOWN 10.0f

#define MAX_CALLS 8
#define MAX_VERTS 6
#define MAX_PEERS 8
#define NAME_LEN 24
#define RING 8
#define INTERP_MS 100.0 // draw peers this far in the past, to smooth out packet timing
#define TIMEOUT_MS 5000

typedef struct {
  uint64_t tex; // hash of the texture's pixels: the same on every Mac
  uint8_t nv;
  uint8_t rgba[4];
  float v[MAX_VERTS][4]; // dx, dy (world px from the truck position), u, v
} Call;

typedef struct {
  bool in_world;
  float x, y;
  int ncalls;
  Call calls[MAX_CALLS];
} Look;

typedef struct {
  uint32_t t; // sender's clock, ms
  Look look;
} Sample;

typedef struct {
  bool used, configured, online;
  NetAddr addr;
  uint32_t id;
  char name[NAME_LEN];
  double last_heard; // local ms
  uint32_t last_seq;
  double offset; // local ms - sender ms (smallest seen, relaxed slowly)
  bool have_offset;
  Sample ring[RING];
  int ring_n, head;
} Peer;

// ---- wire format (little-endian; every Mac is) ----
#define MAGIC 0x31504d48u // "HMP1"
#define VERSION 1
enum { PKT_STATE = 1, PKT_BYE = 2 };
#pragma pack(push, 1)
typedef struct {
  uint32_t magic;
  uint16_t version, type;
  uint32_t room, sender, seq, time_ms;
} PktHeader;
typedef struct {
  char name[NAME_LEN];
  uint8_t in_world, ncalls;
  uint16_t reserved;
  float x, y;
} PktState;
typedef struct {
  uint64_t tex;
  uint8_t nv, rgba[4], pad[3];
} PktCall; // followed by nv x (dx, dy, u, v) floats
#pragma pack(pop)

static uint64_t g_image;
static uint32_t g_id, g_room, g_seq;
static char g_name[NAME_LEN];
static Peer g_peers[MAX_PEERS];

static bool g_world; // this frame shows the overworld with our truck
static float g_cam_x, g_cam_y, g_scale;
static Look g_me;
static bool g_after_truck, g_remote_drawn;

static double now_ms(void) { return (double)SDL_GetTicksNS() / 1e6; }

static bool rd(uint64_t addr, void *out, size_t n) {
  mach_vm_size_t got = 0;
  return mach_vm_read_overwrite(mach_task_self(), addr, n, (mach_vm_address_t)out, &got) ==
             KERN_SUCCESS &&
         got == n;
}

static uint64_t game_image(void) {
  for (uint32_t i = 0; i < _dyld_image_count(); i++) {
    const char *p = _dyld_get_image_name(i);
    const char *b = p ? strrchr(p, '/') : NULL;
    if (b && !strcmp(b + 1, "Crispr")) return (uint64_t)_dyld_get_image_header(i);
  }
  return 0;
}

static void set_name(const char *n) {
  int k = 0;
  for (; n[k] && k < NAME_LEN - 1; k++) g_name[k] = (n[k] >= 0x20 && n[k] < 0x7f) ? n[k] : '?';
  g_name[k] = 0;
}

static uint32_t fnv32(const char *s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
  return h;
}

// ---------------------------------------------------------------- peers

static Peer *find_peer(const NetAddr *a) {
  for (int i = 0; i < MAX_PEERS; i++)
    if (g_peers[i].used && g_peers[i].addr.ip == a->ip && g_peers[i].addr.port == a->port)
      return &g_peers[i];
  return NULL;
}

static Peer *add_peer(const NetAddr *a, bool configured) {
  Peer *p = find_peer(a);
  if (p) {
    p->configured |= configured;
    return p;
  }
  for (int i = 0; i < MAX_PEERS; i++) {
    if (!g_peers[i].used) {
      p = &g_peers[i];
      memset(p, 0, sizeof *p);
      p->used = true;
      p->configured = configured;
      p->addr = *a;
      snprintf(p->name, sizeof p->name, "?");
      return p;
    }
  }
  return NULL;
}

static void connect_to(const char *host_port) {
  NetAddr a;
  char s[64];
  if (!net_resolve(host_port, &a)) {
    hmp_log("net: cannot resolve %s", host_port);
    return;
  }
  net_addr_str(&a, s, sizeof s);
  if (add_peer(&a, true)) hmp_log("net: will send to %s", s);
}

// Position (interpolated) and sprites of a peer at the current time.
static bool peer_sample(const Peer *p, double now, Look *out) {
  if (!p->ring_n || !p->have_offset) return false;
  double t = now - p->offset - INTERP_MS; // in the sender's clock
  const Sample *newer = NULL, *older = NULL;
  for (int i = 0; i < p->ring_n; i++) {
    const Sample *s = &p->ring[(p->head - 1 - i + 2 * RING) % RING];
    if ((double)s->t <= t) {
      older = s;
      break;
    }
    newer = s;
  }
  if (!older) { // everything we have is newer than t: show the oldest
    *out = newer->look;
    return true;
  }
  if (!newer) { // t is past the newest sample: hold it
    *out = older->look;
    return true;
  }
  *out = newer->look;
  if (older->look.in_world && newer->look.in_world) {
    float dx = newer->look.x - older->look.x, dy = newer->look.y - older->look.y;
    if (dx * dx + dy * dy < 100.0f * 100.0f) { // no smoothing across teleports
      double span = (double)newer->t - (double)older->t;
      float a = span > 0 ? (float)((t - (double)older->t) / span) : 1.0f;
      out->x = older->look.x + dx * a;
      out->y = older->look.y + dy * a;
    }
  }
  return true;
}

// ---------------------------------------------------------------- network

static void send_packet(uint16_t type) {
  uint8_t buf[1400];
  size_t o = 0;
  PktHeader h = {MAGIC, VERSION, type, g_room, g_id, ++g_seq, (uint32_t)now_ms()};
  memcpy(buf, &h, sizeof h);
  o += sizeof h;
  if (type == PKT_STATE) {
    PktState st;
    memset(&st, 0, sizeof st);
    memcpy(st.name, g_name, sizeof st.name);
    st.in_world = g_world && g_me.ncalls > 0;
    st.ncalls = st.in_world ? (uint8_t)g_me.ncalls : 0;
    st.x = g_me.x;
    st.y = g_me.y;
    memcpy(buf + o, &st, sizeof st);
    o += sizeof st;
    for (int i = 0; i < st.ncalls; i++) {
      const Call *c = &g_me.calls[i];
      PktCall pc;
      memset(&pc, 0, sizeof pc);
      pc.tex = c->tex;
      pc.nv = c->nv;
      memcpy(pc.rgba, c->rgba, 4);
      memcpy(buf + o, &pc, sizeof pc);
      o += sizeof pc;
      memcpy(buf + o, c->v, (size_t)c->nv * 16);
      o += (size_t)c->nv * 16;
    }
  }
  for (int i = 0; i < MAX_PEERS; i++)
    if (g_peers[i].used) net_send(&g_peers[i].addr, buf, o);
}

static bool finite_in(float v, float lim) { return isfinite(v) && fabsf(v) <= lim; }

// Everything here comes from the network: check every length and value.
static void handle_packet(const uint8_t *buf, int n, const NetAddr *from) {
  PktHeader h;
  if (n < (int)sizeof h) return;
  memcpy(&h, buf, sizeof h);
  if (h.magic != MAGIC || h.version != VERSION || h.room != g_room || h.sender == g_id) return;
  Peer *p = find_peer(from);
  if (!p) p = add_peer(from, false);
  if (!p) return;
  double now = now_ms();
  if (p->id != h.sender) { // first packet, or that player restarted the game
    p->id = h.sender;
    p->last_seq = 0;
    p->ring_n = 0;
    p->have_offset = false;
  } else if (h.seq <= p->last_seq) {
    return; // late or duplicate
  }
  p->last_seq = h.seq;
  p->last_heard = now;

  if (h.type == PKT_BYE) {
    if (p->online) hmp_log("net: %s left", p->name);
    p->online = false;
    p->ring_n = 0;
    return;
  }
  if (h.type != PKT_STATE) return;
  size_t o = sizeof h;
  PktState st;
  if ((size_t)n < o + sizeof st) return;
  memcpy(&st, buf + o, sizeof st);
  o += sizeof st;
  if (st.in_world > 1 || st.ncalls > MAX_CALLS) return;
  if (!finite_in(st.x, 1e6f) || !finite_in(st.y, 1e6f)) return;

  Sample s;
  memset(&s, 0, sizeof s);
  s.t = h.time_ms;
  s.look.in_world = st.in_world;
  s.look.x = st.x;
  s.look.y = st.y;
  for (int i = 0; i < st.ncalls; i++) {
    PktCall pc;
    if ((size_t)n < o + sizeof pc) return;
    memcpy(&pc, buf + o, sizeof pc);
    o += sizeof pc;
    if (pc.nv < 3 || pc.nv > MAX_VERTS || (size_t)n < o + (size_t)pc.nv * 16) return;
    Call *c = &s.look.calls[i];
    c->tex = pc.tex;
    c->nv = pc.nv;
    memcpy(c->rgba, pc.rgba, 4);
    memcpy(c->v, buf + o, (size_t)pc.nv * 16);
    o += (size_t)pc.nv * 16;
    for (int k = 0; k < c->nv; k++) {
      if (!finite_in(c->v[k][0], 64) || !finite_in(c->v[k][1], 64) ||
          !finite_in(c->v[k][2], 2) || !finite_in(c->v[k][3], 2))
        return;
    }
  }
  s.look.ncalls = st.ncalls;

  char name[NAME_LEN];
  int k = 0;
  for (; k < NAME_LEN - 1 && st.name[k]; k++)
    name[k] = (st.name[k] >= 0x20 && st.name[k] < 0x7f) ? st.name[k] : '?';
  name[k] = 0;
  if (!p->online || strcmp(name, p->name) != 0) {
    char a[64];
    net_addr_str(from, a, sizeof a);
    hmp_log("net: %s is here (from %s)", name, a);
  }
  memcpy(p->name, name, sizeof name);
  p->online = true;

  double off = now - (double)h.time_ms;
  if (!p->have_offset || off < p->offset) p->offset = off;
  else p->offset += 0.05; // let it drift up slowly in case the clocks drift apart
  p->have_offset = true;
  p->ring[p->head] = s;
  p->head = (p->head + 1) % RING;
  if (p->ring_n < RING) p->ring_n++;
}

// ---------------------------------------------------------------- drawing

static void draw_label(SDL_Renderer *r, const char *text, float cx, float bottom, float ts,
                       Uint8 cr, Uint8 cg, Uint8 cb) {
  float w = (float)strlen(text) * 8 * ts, h = 8 * ts, pad = 2 * ts;
  SDL_FRect bg = {cx - w / 2 - pad, bottom - h - 2 * pad, w + 2 * pad, h + 2 * pad};
  SDL_SetRenderDrawColor(r, 0, 0, 0, 150);
  SDL_RenderFillRect(r, &bg);
  SDL_SetRenderScale(r, ts, ts);
  SDL_SetRenderDrawColor(r, cr, cg, cb, 255);
  SDL_RenderDebugText(r, (bg.x + pad) / ts, (bg.y + pad) / ts, text);
  SDL_SetRenderScale(r, 1, 1);
}

static void draw_remotes(SDL_Renderer *r) {
  g_remote_drawn = true;
  int ow, oh;
  hmp_out_size(&ow, &oh);
  double now = now_ms();
  Uint8 cr, cg, cb, ca;
  SDL_BlendMode blend;
  float sx0, sy0;
  SDL_GetRenderDrawColor(r, &cr, &cg, &cb, &ca);
  SDL_GetRenderDrawBlendMode(r, &blend);
  SDL_GetRenderScale(r, &sx0, &sy0);
  SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
  float ts = fmaxf(1.0f, roundf(g_scale / 2));

  for (int i = 0; i < MAX_PEERS; i++) {
    Peer *p = &g_peers[i];
    if (!p->used || !p->online || now - p->last_heard > TIMEOUT_MS) continue;
    Look L;
    if (!peer_sample(p, now, &L) || !L.in_world) continue;
    float cx = (L.x - g_cam_x) * g_scale, cy = (L.y - g_cam_y) * g_scale;
    float margin = 24 * g_scale;
    bool on_screen = cx > -margin && cx < ow + margin && cy > -margin && cy < oh + margin;
    if (on_screen) {
      float top = 0;
      for (int c = 0; c < L.ncalls; c++) {
        const Call *k = &L.calls[c];
        SDL_Texture *t = hmp_tex_by_hash(k->tex);
        if (!t) continue;
        float xy[MAX_VERTS * 2], uv[MAX_VERTS * 2];
        SDL_FColor col[MAX_VERTS];
        for (int v = 0; v < k->nv; v++) {
          xy[2 * v] = (L.x + k->v[v][0] - g_cam_x) * g_scale;
          xy[2 * v + 1] = (L.y + k->v[v][1] - g_cam_y) * g_scale;
          uv[2 * v] = k->v[v][2];
          uv[2 * v + 1] = k->v[v][3];
          col[v] = (SDL_FColor){k->rgba[0] / 255.0f, k->rgba[1] / 255.0f, k->rgba[2] / 255.0f,
                                k->rgba[3] / 255.0f};
          if (k->v[v][1] < top) top = k->v[v][1];
        }
        SDL_RenderGeometryRaw(r, t, xy, 8, col, (int)sizeof(SDL_FColor), uv, 8, k->nv, NULL, 0, 0);
      }
      draw_label(r, p->name, cx, (L.y + top - g_cam_y) * g_scale - 2 * ts, ts, 255, 255, 255);
    } else {
      // An arrow at the window edge pointing to them, with their distance in tiles.
      float ex = fminf(fmaxf(cx, 70 * ts), (float)ow - 70 * ts);
      float ey = fminf(fmaxf(cy, 30 * ts), (float)oh - 10 * ts);
      const char *arrow = fabsf(cx - ex) >= fabsf(cy - ey) ? (cx < ex ? "<" : ">")
                                                           : (cy < ey ? "^" : "v");
      float dist = hypotf(L.x - g_me.x, L.y - g_me.y) / 32.0f;
      char text[64];
      if (*arrow == '<' || *arrow == '^') snprintf(text, sizeof text, "%s %s %.0f", arrow, p->name, dist);
      else snprintf(text, sizeof text, "%s %.0f %s", p->name, dist, arrow);
      draw_label(r, text, ex, ey, ts, 255, 225, 110);
    }
  }
  SDL_SetRenderScale(r, sx0, sy0);
  SDL_SetRenderDrawBlendMode(r, blend);
  SDL_SetRenderDrawColor(r, cr, cg, cb, ca);
}

// ---------------------------------------------------------------- frame hooks

void mp_frame_begin(void) {
  g_world = false;
  g_me.ncalls = 0;
  g_after_truck = false;
  g_remote_drawn = false;
  if (!GAME_KNOWN) return;
  if (!g_image) g_image = game_image();
  uint64_t game = 0, target = 0, vt = 0;
  float cam[2], pos[2];
  if (!g_image || !rd(g_image + OFF_GAME_PTR, &game, 8) || !game) return;
  if (!rd(game + OFF_CAM, cam, 8) || !rd(game + OFF_CAM_TARGET, &target, 8) || !target) return;
  if (!rd(target, &vt, 8) || vt != g_image + OFF_TRUCK_VTABLE) return;
  if (!rd(target + OFF_POS, pos, 8)) return;
  if (!finite_in(cam[0], 1e6f) || !finite_in(cam[1], 1e6f) || !finite_in(pos[0], 1e6f) ||
      !finite_in(pos[1], 1e6f))
    return;
  int ow, oh;
  hmp_out_size(&ow, &oh);
  if (ow <= 0) return;
  g_scale = (float)ow / VIEW_W;
  g_cam_x = cam[0];
  g_cam_y = cam[1];
  g_me.x = pos[0];
  g_me.y = pos[1];
  g_world = true;
}

static bool is_cursor(float x0, float y0) {
  // The game draws its own cursor at the mouse position (window coordinates).
  float mx, my;
  int ow, oh, ww, wh;
  hmp_mouse(&mx, &my);
  hmp_out_size(&ow, &oh);
  hmp_window_size(&ww, &wh);
  float d = ww > 0 ? (float)ow / (float)ww : 1.0f;
  return fabsf(x0 - (mx * d - 1)) < 3 && fabsf(y0 - (my * d - 1)) < 3;
}

void mp_before_geometry(SDL_Renderer *r, SDL_Texture *t, const float *xy, int xy_stride,
                        const SDL_FColor *color, int color_stride, const float *uv,
                        int uv_stride, int nv, const void *indices) {
  if (!g_world) return;
  bool truck = false;
  if (t && xy && uv && nv >= 3 && nv <= MAX_VERTS && !indices && g_me.ncalls < MAX_CALLS) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < nv; i++) {
      const float *p = (const float *)((const char *)xy + (size_t)i * (size_t)xy_stride);
      x0 = fminf(x0, p[0]);
      x1 = fmaxf(x1, p[0]);
      y0 = fminf(y0, p[1]);
      y1 = fmaxf(y1, p[1]);
    }
    float L = (g_me.x - TRUCK_LEFT - g_cam_x) * g_scale, R = (g_me.x + TRUCK_RIGHT - g_cam_x) * g_scale;
    float T = (g_me.y - TRUCK_UP - g_cam_y) * g_scale, B = (g_me.y + TRUCK_DOWN - g_cam_y) * g_scale;
    truck = x0 >= L && x1 <= R && y0 >= T && y1 <= B && !is_cursor(x0, y0);
  }
  if (truck) {
    Call *c = &g_me.calls[g_me.ncalls++];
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
      c->v[i][0] = p[0] / g_scale + g_cam_x - g_me.x;
      c->v[i][1] = p[1] / g_scale + g_cam_y - g_me.y;
      c->v[i][2] = q[0];
      c->v[i][3] = q[1];
    }
    g_after_truck = true;
    return;
  }
  // First draw after our truck: put the other players' trucks in at this depth.
  if (g_after_truck && !g_remote_drawn) draw_remotes(r);
}

void mp_present(SDL_Renderer *r) {
  if (g_world && !g_remote_drawn) draw_remotes(r);
  uint8_t buf[2048];
  NetAddr from;
  int n;
  while ((n = net_recv(buf, sizeof buf, &from)) >= 0) handle_packet(buf, n, &from);
  double now = now_ms();
  for (int i = 0; i < MAX_PEERS; i++) {
    Peer *p = &g_peers[i];
    if (p->used && p->online && now - p->last_heard > TIMEOUT_MS) {
      p->online = false;
      hmp_log("net: lost contact with %s", p->name);
    }
  }
  if (hmp_frame() % 2 == 0) send_packet(PKT_STATE);
}

// ---------------------------------------------------------------- setup / UI

void mp_init(void) {
  const char *n = getenv("HMP_NAME");
  if (!n || !*n) {
    n = strrchr(hmp_home(), '/');
    n = n ? n + 1 : "player";
  }
  set_name(n);
  g_id = arc4random() | 1u;
  const char *room = getenv("HMP_ROOM");
  g_room = fnv32(room ? room : "");
  const char *bind = getenv("HMP_BIND");
  const char *port = getenv("HMP_PORT");
  net_open(bind && *bind ? bind : "0.0.0.0", port && *port ? atoi(port) : 47800);
  const char *peers = getenv("HMP_PEERS");
  if (peers) {
    char list[512];
    snprintf(list, sizeof list, "%s", peers);
    for (char *tok = strtok(list, ", "); tok; tok = strtok(NULL, ", ")) connect_to(tok);
  }
  hmp_log("mp: playing as '%s'%s", g_name, GAME_KNOWN ? "" : " (this Mac's CPU type is not supported yet)");
}

void mp_shutdown(void) { send_packet(PKT_BYE); }

bool mp_command(const char *cmd, const char *rest) {
  if (!strcmp(cmd, "connect")) {
    connect_to(rest);
    return true;
  }
  if (!strcmp(cmd, "name")) {
    set_name(rest);
    hmp_log("mp: now playing as '%s'", g_name);
    return true;
  }
  return false;
}

int mp_overlay_lines(char lines[][96], int max) {
  int n = 0;
  if (n < max) snprintf(lines[n++], 96, "%s  udp %d  %s", g_name, net_port(), g_world ? "on map" : "-");
  double now = now_ms();
  for (int i = 0; i < MAX_PEERS && n < max; i++) {
    Peer *p = &g_peers[i];
    if (!p->used) continue;
    char a[64];
    net_addr_str(&p->addr, a, sizeof a);
    if (p->online) snprintf(lines[n++], 96, "  %s  %.0f ms ago", p->name, now - p->last_heard);
    else snprintf(lines[n++], 96, "  %s  waiting", a);
  }
  return n;
}

void mp_status(char *buf, size_t n) {
  size_t used = strlen(buf);
  snprintf(buf + used, n - used, "mp_name=%s\nmp_port=%d\nmp_world=%d\nmp_me=%.1f,%.1f\nmp_calls=%d\n",
           g_name, net_port(), g_world, g_me.x, g_me.y, g_me.ncalls);
  double now = now_ms();
  for (int i = 0; i < MAX_PEERS; i++) {
    Peer *p = &g_peers[i];
    if (!p->used) continue;
    Look L;
    bool have = p->online && peer_sample(p, now, &L);
    used = strlen(buf);
    snprintf(buf + used, n - used, "peer_%d=%s online=%d pos=%.1f,%.1f in_world=%d calls=%d\n", i,
             p->name, p->online, have ? L.x : 0, have ? L.y : 0, have ? L.in_world : 0,
             have ? L.ncalls : 0);
  }
}
