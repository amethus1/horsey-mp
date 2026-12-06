// Live horse races between players, and betting for anyone watching.
//
// One player hosts; the others join by address. Every player keeps their own game
// and save. A racer enters their own horse in their own game as usual; the mod
// starts every racer's local race at the same moment, reads their horse off their
// screen each frame (src/race.c) and sends it to everyone. Each player's screen then
// shows the shared race, drawn by the mod: up to eight horses side by side. At the Old
// Abandoned Track a player can race several horses at once (up to MY_MAX_HORSES); the
// lanes go round the players, one horse each at a time.
// Who wins is decided by each horse's own finish time in its own game.
//
// Anyone can bet game money on a horse. Bets go into one pool, which is shared by
// those who backed the winner, in proportion to their stakes. A losing bet is lost:
// when nobody backed the winner, its owner takes the whole pool.
//
// Network: UDP, host in the middle. Players send their state (Info) ten times a
// second; the host answers with the whole session (State). Both are complete
// snapshots, so a lost packet is simply replaced by the next. Racers also send their
// horse every other frame (1 to 2 KB), which the host passes on.
#include "mp.h"

#include "hmp.h"
#include "cargo.h"
#include "map.h"
#include "net.h"
#include "race.h"
#include "view.h"

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MP_MAX 8
#define NAME_LEN 16
#define MAGIC 0x31524d48u // "HMR1"
#define DEFAULT_PORT 47800
#define COUNTDOWN_MS 5000
#define RESULTS_MS 15000
#define FINISH_GRACE_MS 30000 // others get this long after the first horse finishes
#define STALL_MS 15000        // a horse that gains less than STALL_GAIN of the track in
#define STALL_GAIN 0.1f       // this long is out: fallen, or on its back and kicking
                              // itself along (a running horse gains about half the
                              // track in that time; a horse that falls can get up again)
#define RACE_MAX_MS 180000
#define DROP_MS 8000 // a player not heard from for this long has left
#define MONEY_PATH "Crispr+1202e8,314"

void hmp_click_world(float wx, float wy); // hook.c: click at game world coordinates
void hmp_drag_world(float x1, float y1, float x2, float y2); // hook.c: hover, then drag
void hmp_drag_world_hold(float x1, float y1, float x2, float y2, int hold, int steps); // ... long press

enum { PH_LOBBY = 0, PH_COUNTDOWN, PH_RACING, PH_RESULTS };
enum { PK_INFO = 1, PK_STATE, PK_PING, PK_PONG, PK_POSE, PK_BYE, PK_TRUCK, PK_CARGO, PK_ANIMAL, PK_GOT, PK_CHAT, PK_LOAN };
#define PROTO_VERSION 10 // players need the same mod version to see each other

enum { MODE_OFF = 0, MODE_HOST, MODE_CLIENT };

typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t type, version;
  uint16_t pad;
  uint32_t from; // sender's player id
  uint32_t seq;
} Hdr;

// What one side of a trade gives: money, the truck's tools, and animals out of the
// trailer (by their key in the giver's game, cargo.h).
#define OFFER_ANIMALS 4
typedef struct __attribute__((packed)) {
  int32_t cash;
  int16_t item[ITEMS];
  uint8_t lend; // bit k: animal[k] is lent, not given (it comes back, see the loans)
  uint8_t pad;
  uint32_t animal[OFFER_ANIMALS]; // 0 = none
} Offer;

typedef struct __attribute__((packed)) {
  uint32_t id;
  char name[NAME_LEN];
  uint8_t racer;    // wants to race their horses
  uint8_t ready;    // racer on the race screen with no race running
  uint8_t nh;       // how many horses they race (0 .. MY_MAX_HORSES)
  uint8_t on_track; // on the race screen
  uint8_t lane[MY_MAX_HORSES]; // each horse's lane in their own game
  uint32_t bet_on;  // player id of the racer they back, 0 = none
  uint8_t bet_horse; // ... and which of their horses (0 = the first)
  uint8_t pad[3];
  int32_t bet;      // stake
  uint32_t bet_race; // race the stake was taken for (0 = not yet)
  uint32_t fin_race; // race fin_frames belongs to
  int32_t fin_frames[MY_MAX_HORSES]; // frames from the start to the finish, -1 not yet
  float progress[MY_MAX_HORSES];     // 0 start line, 1 finish post
  int32_t money;    // their game money (shown in the panel)
  // their horses, for the line-up and the inspect card
  char hname[MY_MAX_HORSES][16]; // as the game labels them ("" unknown)
  uint8_t hage[MY_MAX_HORSES], hmax[MY_MAX_HORSES]; // age in days and the age too old
                                                    // to race (255 unknown)
  Rgba hcol[MY_MAX_HORSES];      // saddle cloth colour
  uint8_t where;   // WHERE_*
  uint8_t placing; // old track: the mod is still putting their horses out
  uint8_t trade_req; // counts my trade requests, so the host can tell a new one
  uint8_t pad2;
  // trading (see the trade section)
  uint32_t trade_with; // the player I want to trade with, 0 = none
  uint32_t trade_no;   // a player whose request I turned down
  Offer offer;         // what I give
  uint32_t trade_ok;   // the trade's hash when I pressed Accept, 0 = not accepted
  int16_t items[ITEMS]; // how many of each tool I have (-1 unknown)
  uint8_t pad3[2];
} Info;

enum { TR_FREE = 0, TR_ASKED, TR_OPEN, TR_DONE, TR_OFF };
// A trade between two players, run by the host: a asks b; once b agrees both make
// offers, and when both accepted the same offers the host marks it done and each
// side's game applies it: money and tools out and in, and the animals given are
// packed, taken out of the giver's trailer and sent to the other (PK_ANIMAL) until
// their game says it has them (PK_GOT).
typedef struct __attribute__((packed)) {
  uint32_t id;
  uint32_t a, b;
  uint8_t status; // TR_*
  uint8_t req;    // a's trade_req that started it
  uint8_t req_b;  // b's trade_req then: b pointing at a with it is b's answer
  uint8_t pad;
  Offer oa, ob;   // what a gives, what b gives (checked against what they have)
  int64_t until;  // host ms: a done or called-off trade is shown until then
} Trade;
#define TRADES 4

enum { WHERE_ELSEWHERE = 0, WHERE_MAP, WHERE_TRACK, WHERE_OLD };

typedef struct __attribute__((packed)) {
  uint32_t race_id;
  uint8_t phase, n;
  uint8_t pool_to_owner; // results: nobody backed the winner, so its owner took the pool
  uint8_t pad;
  int64_t start_at;  // host clock ms when the race starts
  int64_t phase_end; // host clock ms when the results close
  uint32_t lane_id[RACE_LANES]; // the racer in each lane of the shared race
  uint8_t lane_horse[RACE_LANES]; // ... and which of their horses
  int32_t lane_frames[RACE_LANES]; // their finish time, -1 none (yet)
  int8_t lane_place[RACE_LANES];   // final places, 0 until the results
  int32_t pool;
  Info p[MP_MAX];
  int32_t payout[MP_MAX]; // what p[i] gets back from the pool (results only)
  Trade trade[TRADES];
} State;

typedef struct __attribute__((packed)) {
  int64_t t_client, t_host;
} Ping;

typedef struct __attribute__((packed)) {
  uint32_t race_id;
  uint32_t frame; // frames since the sender's race started (0 before), for information
  uint8_t horse;  // which of the sender's horses
  uint8_t pad[3];
} PoseHdr;

// ---------------------------------------------------------------- state

static int g_mode;
static Info g_me;
// Which horses I race: my own, found by the game's mark on its lane (entered in the
// Paddock) or on the old track's start line, unless a lane was chosen by hand
// (HMP_RACE=N, mp race N, the panel): then the game's horse in that lane (tests).
static bool g_lane_manual;
static int g_manual_lane;
// Old track: how many horses to put out of the trailer (the panel's "Horses" row, mp
// horses N, HMP_HORSES; else as many as raced there last time).
static int g_old_want = 1;
static bool g_old_want_set;
// Until the player picks Watch or Race, entering their own horse makes them a racer.
static bool g_role_chosen;
static State g_st; // host: the session; client: the latest from the host
static int64_t g_st_ms; // when it arrived
static uint32_t g_seq;
static NetAddr g_host_addr;
static char g_host_str[64];
static int64_t g_offset; // host clock - our clock
static int64_t g_best_rtt = 1 << 30;
static int64_t g_last_info_ms, g_last_ping_ms, g_last_state_ms, g_joined_ms;

typedef struct {
  bool used, local;
  Info info;
  NetAddr addr;
  int64_t last_ms;
} Slot;
static Slot g_slot[MP_MAX]; // host only
static bool g_start_request;
static bool g_end_request; // the host ends the race now (End race button, mp end)
static int64_t g_first_finish_ms;
static float g_lane_best[RACE_LANES]; // host: best progress of each lane's horse,
static int64_t g_lane_ms[RACE_LANES]; // and when it last gained STALL_GAIN
static uint32_t g_pay_id[MP_MAX];
static int32_t g_pay_amt[MP_MAX];
static int g_npay;

typedef struct {
  uint32_t id, race;
  int horse;
  uint32_t seq; // the sender's packet number of the pose we have
  int64_t ms;
  HorsePose pose;
} Remote;
#define REMOTE_MAX (MP_MAX * MY_MAX_HORSES)
static Remote g_remote[REMOTE_MAX];
static int g_pose_bytes, g_pose_max, g_pose_fail, g_pose_bad; // for the log

static uint32_t g_clicked_win_race, g_started_race, g_locked_race, g_paid_race;
static uint32_t g_start_try_race; // the race whose start we are clicking towards
static int g_start_tries;
static int64_t g_next_try_ms;
static uint32_t g_ticket_race; // the race whose ticket we are clicking away
static int g_ticket_tries;
static int64_t g_ticket_ms;
static int g_last_payout;
static int g_last_stake;
static uint32_t g_last_bet_on; // the horse my last stake was on
static int g_last_bet_horse;
static uint64_t g_frame_n;

// UI
static bool g_panel = true;
static bool g_view_on;
static float g_panel_x0, g_panel_y0, g_panel_x1, g_panel_y1; // output px, last frame
static bool g_click;
static float g_click_x, g_click_y; // output px
static int g_out_w = 1440, g_out_h = 810, g_win_w = 1440, g_win_h = 810;
static float g_cam = 39;
static char g_note[128];
static int64_t g_note_ms;

static int64_t now_ms(void) { return (int64_t)(SDL_GetTicksNS() / 1000000ull); }
static int64_t host_now(void) { return now_ms() + g_offset; }

static void note(const char *msg) {
  snprintf(g_note, sizeof g_note, "%s", msg);
  g_note_ms = now_ms();
  hmp_log("mp: %s", msg);
}

// ---------------------------------------------------------------- game money

// Only on the game build the mod knows (cargo_ok checks the instructions that use
// these places): elsewhere the same offsets could be anything.
static int money_get(void) {
  if (!cargo_ok()) return -1;
  uint64_t a;
  int32_t v;
  if (!scan_resolve(MONEY_PATH, &a) || !scan_read(a, &v, 4) || v < 0 || v > 1000000000) return -1;
  return v;
}

static bool money_set(int v) {
  uint64_t a;
  return v >= 0 && cargo_ok() && scan_resolve(MONEY_PATH, &a) && scan_write_i32(a, v);
}

// The session on the wire: only the players there are and the trades under way, not
// the whole State (which has room for eight players and four trades): two players
// fit in well under one network packet (about 1200 bytes travel whole on any path).
//   [State up to p] [n x Info] [n x payout] [u8 count] [count x (u8 slot, Trade)]
static int state_pack(const State *s, uint8_t *out, int cap) {
  int n = s->n > MP_MAX ? MP_MAX : s->n, len = (int)offsetof(State, p);
  int need = len + n * (int)(sizeof(Info) + 4) + 1 + TRADES * (int)(1 + sizeof(Trade));
  if (need > cap) return -1;
  memcpy(out, s, (size_t)len);
  memcpy(out + len, s->p, sizeof(Info) * (size_t)n);
  len += (int)sizeof(Info) * n;
  memcpy(out + len, s->payout, 4 * (size_t)n);
  len += 4 * n;
  uint8_t *count = out + len++;
  *count = 0;
  for (int i = 0; i < TRADES; i++) {
    if (s->trade[i].status == TR_FREE) continue;
    out[len++] = (uint8_t)i;
    memcpy(out + len, &s->trade[i], sizeof(Trade));
    len += (int)sizeof(Trade);
    (*count)++;
  }
  return len;
}

static bool state_unpack(const uint8_t *in, int len, State *s) {
  int head = (int)offsetof(State, p);
  if (len < head) return false;
  State t;
  memset(&t, 0, sizeof t);
  memcpy(&t, in, (size_t)head);
  int n = t.n, at = head;
  if (n > MP_MAX || len < at + n * (int)(sizeof(Info) + 4) + 1) return false;
  memcpy(t.p, in + at, sizeof(Info) * (size_t)n);
  at += (int)sizeof(Info) * n;
  memcpy(t.payout, in + at, 4 * (size_t)n);
  at += 4 * n;
  int nt = in[at++];
  if (nt > TRADES || len != at + nt * (int)(1 + sizeof(Trade))) return false;
  for (int k = 0; k < nt; k++) {
    int i = in[at++];
    if (i >= TRADES) return false;
    memcpy(&t.trade[i], in + at, sizeof(Trade));
    at += (int)sizeof(Trade);
  }
  *s = t;
  return true;
}

// ---------------------------------------------------------------- packets

static void send_pk(const NetAddr *to, int type, const void *body, size_t len) {
  static uint8_t buf[8192];
  if (len + sizeof(Hdr) > sizeof buf) return;
  Hdr h = {MAGIC, (uint8_t)type, PROTO_VERSION, 0, g_me.id, ++g_seq};
  memcpy(buf, &h, sizeof h);
  if (len) memcpy(buf + sizeof h, body, len);
  net_send(to, buf, sizeof h + len);
}

static Slot *slot_by_id(uint32_t id) {
  for (int i = 0; i < MP_MAX; i++)
    if (g_slot[i].used && g_slot[i].info.id == id) return &g_slot[i];
  return NULL;
}

static const Info *player(uint32_t id) {
  for (int i = 0; i < g_st.n; i++)
    if (g_st.p[i].id == id) return &g_st.p[i];
  return NULL;
}

// The shared race's lane of a player's horse h, or -1.
static int lane_of(uint32_t id, int h) {
  if (!id) return -1;
  for (int i = 0; i < RACE_LANES; i++)
    if (g_st.lane_id[i] == id && g_st.lane_horse[i] == h) return i;
  return -1;
}

// The first lane of any of a player's horses, or -1.
static int lane_any(uint32_t id) {
  if (!id) return -1;
  for (int i = 0; i < RACE_LANES; i++)
    if (g_st.lane_id[i] == id) return i;
  return -1;
}

static int lanes_of(uint32_t id) {
  int n = 0;
  for (int i = 0; i < RACE_LANES; i++) n += id && g_st.lane_id[i] == id;
  return n;
}

// "Jackie (Rider)" when the horse's name is known, else "Rider", or "Rider #2" for a
// player racing several horses.
static void horse_name(char *out, size_t cap, uint32_t id, int h, bool several) {
  const Info *p = player(id);
  if (p && h >= 0 && h < MY_MAX_HORSES && p->hname[h][0]) snprintf(out, cap, "%s (%.16s)", p->hname[h], p->name);
  else if (several) snprintf(out, cap, "%.16s #%d", p ? p->name : "?", h + 1);
  else snprintf(out, cap, "%.16s", p ? p->name : "?");
}

static Remote *remote_for(uint32_t id, int h, bool create) {
  Remote *free_slot = NULL;
  for (int i = 0; i < REMOTE_MAX; i++) {
    if (g_remote[i].id == id && g_remote[i].horse == h) return &g_remote[i];
    if (!g_remote[i].id && !free_slot) free_slot = &g_remote[i];
  }
  if (!create) return NULL;
  if (!free_slot) { // reuse the stalest
    free_slot = &g_remote[0];
    for (int i = 1; i < REMOTE_MAX; i++)
      if (g_remote[i].ms < free_slot->ms) free_slot = &g_remote[i];
  }
  memset(free_slot, 0, sizeof *free_slot);
  free_slot->id = id;
  free_slot->horse = h;
  return free_slot;
}

static bool in_session(void) {
  if (g_mode == MODE_HOST) return true;
  return g_mode == MODE_CLIENT && g_st_ms && now_ms() - g_st_ms < 3000;
}

// ---------------------------------------------------------------- host

static void host_add_or_update(const Info *in, const NetAddr *from, int64_t now) {
  Slot *s = slot_by_id(in->id);
  if (!s) {
    for (int i = 0; i < MP_MAX && !s; i++)
      if (!g_slot[i].used) s = &g_slot[i];
    if (!s) return; // full
    memset(s, 0, sizeof *s);
    s->used = true;
    char msg[96];
    snprintf(msg, sizeof msg, "%.16s joined", in->name);
    note(msg);
    hmp_log("mp: player %08x is %.16s", in->id, in->name);
  }
  s->info = *in;
  s->info.name[NAME_LEN - 1] = 0;
  if (from) s->addr = *from;
  s->local = from == NULL;
  s->last_ms = now;
}

static void host_start(int64_t now) {
  State *s = &g_st;
  memset(s->lane_id, 0, sizeof s->lane_id);
  memset(s->lane_horse, 0, sizeof s->lane_horse);
  // the lanes go round the ready racers: everyone's first horse, then second, ...
  int n = 0, players = 0;
  for (int k = 0; k < MY_MAX_HORSES; k++)
    for (int i = 0; i < MP_MAX && n < RACE_LANES; i++) {
      const Info *p = &g_slot[i].info;
      if (!g_slot[i].used || !p->racer || !p->ready || p->nh <= k) continue;
      s->lane_id[n] = p->id;
      s->lane_horse[n++] = (uint8_t)k;
      players += k == 0;
    }
  if (!n) {
    note("no racer is ready yet: racers need their horses on the start line");
    return;
  }
  s->race_id++;
  s->phase = PH_COUNTDOWN;
  s->start_at = now + COUNTDOWN_MS;
  for (int i = 0; i < RACE_LANES; i++) {
    s->lane_frames[i] = -1;
    s->lane_place[i] = 0;
  }
  for (int i = 0; i < RACE_LANES; i++) {
    g_lane_best[i] = -1e9f;
    g_lane_ms[i] = s->start_at;
  }
  g_first_finish_ms = 0;
  g_npay = 0;
  char msg[96];
  snprintf(msg, sizeof msg, "race %u: %d horse%s of %d racer%s, starting in %d s", s->race_id,
           n, n == 1 ? "" : "s", players, players == 1 ? "" : "s", COUNTDOWN_MS / 1000);
  note(msg);
}

static void host_results(int64_t now) {
  State *s = &g_st;
  int order[RACE_LANES], n = 0;
  float prog[RACE_LANES] = {0};
  for (int i = 0; i < RACE_LANES; i++) {
    if (!s->lane_id[i]) continue;
    Slot *sl = slot_by_id(s->lane_id[i]);
    prog[i] = sl ? sl->info.progress[s->lane_horse[i] % MY_MAX_HORSES] : -1e9f;
    order[n++] = i;
  }
  // finishers by time, then the rest by how far they got
  for (int a = 0; a < n; a++)
    for (int b = a + 1; b < n; b++) {
      int x = order[a], y = order[b];
      int fx = s->lane_frames[x], fy = s->lane_frames[y];
      bool swap = (fx < 0 && fy >= 0) || (fx >= 0 && fy >= 0 && fy < fx) ||
                  (fx < 0 && fy < 0 && prog[y] > prog[x]);
      if (swap) {
        order[a] = y;
        order[b] = x;
      }
    }
  for (int k = 0; k < n; k++) s->lane_place[order[k]] = (int8_t)(k + 1);
  // the winner: the first home, or the furthest when nobody finished
  int wl = n ? order[0] : -1;
  uint32_t winner = wl >= 0 ? s->lane_id[wl] : 0;
  int win_horse = wl >= 0 ? s->lane_horse[wl] : 0;

  // the pool: stakes taken for this race on a racer in it
  int64_t pool = 0, on_winner = 0;
  for (int i = 0; i < MP_MAX; i++) {
    const Info *p = &g_slot[i].info;
    if (!g_slot[i].used || p->bet_race != s->race_id || p->bet <= 0 ||
        lane_of(p->bet_on, p->bet_horse) < 0)
      continue;
    pool += p->bet;
    if (p->bet_on == winner && p->bet_horse == win_horse) on_winner += p->bet;
  }
  // Backers of the winner share the pool by their stakes; losing bets are lost. With
  // nobody on the winner, the pool goes to the winning horse's owner.
  g_npay = 0;
  int64_t frac[MP_MAX]; // what rounding down left of each share
  for (int i = 0; i < MP_MAX && on_winner > 0; i++) {
    const Info *p = &g_slot[i].info;
    if (!g_slot[i].used || p->bet_race != s->race_id || p->bet <= 0 ||
        p->bet_on != winner || p->bet_horse != win_horse)
      continue;
    g_pay_id[g_npay] = p->id;
    g_pay_amt[g_npay] = (int32_t)(pool * p->bet / on_winner);
    frac[g_npay] = pool * p->bet % on_winner;
    g_npay++;
  }
  // the dollars rounding leaves over go, one each, to the largest fractions (ties:
  // the earlier backer), so the whole pool is paid out
  if (on_winner > 0) {
    int64_t paid = 0;
    for (int k = 0; k < g_npay; k++) paid += g_pay_amt[k];
    for (int64_t left = pool - paid; left > 0 && g_npay > 0; left--) {
      int best = 0;
      for (int k = 1; k < g_npay; k++)
        if (frac[k] > frac[best]) best = k;
      g_pay_amt[best]++;
      frac[best] = -1;
    }
  }
  s->pool_to_owner = 0;
  if (on_winner == 0 && pool > 0 && winner && slot_by_id(winner)) {
    g_pay_id[g_npay] = winner;
    g_pay_amt[g_npay] = (int32_t)pool;
    g_npay++;
    s->pool_to_owner = 1;
  }
  s->pool = (int32_t)pool;
  s->phase = PH_RESULTS;
  s->phase_end = now + RESULTS_MS;
  char msg[96], wn[32] = "nobody";
  if (winner) horse_name(wn, sizeof wn, winner, win_horse, lanes_of(winner) > 1);
  snprintf(msg, sizeof msg, "race %u over: %s wins, pool $%lld", s->race_id, wn, (long long)pool);
  note(msg);
}

static void host_racing(int64_t now) {
  State *s = &g_st;
  int racers = 0, done = 0, stuck = 0;
  for (int i = 0; i < RACE_LANES; i++) {
    if (!s->lane_id[i]) continue;
    racers++;
    Slot *sl = slot_by_id(s->lane_id[i]);
    int h = s->lane_horse[i] % MY_MAX_HORSES;
    if (sl && sl->info.fin_race == s->race_id && sl->info.fin_frames[h] >= 0) {
      if (s->lane_frames[i] < 0) {
        s->lane_frames[i] = sl->info.fin_frames[h];
        if (!g_first_finish_ms) g_first_finish_ms = now;
      }
      done++;
      continue;
    }
    if (!sl) {
      stuck++;
      continue;
    }
    if (sl->info.progress[h] > g_lane_best[i] + STALL_GAIN) {
      g_lane_best[i] = sl->info.progress[h];
      g_lane_ms[i] = now;
    }
    if (now - g_lane_ms[i] > STALL_MS) stuck++;
  }
  bool over = done == racers || (g_first_finish_ms && now > g_first_finish_ms + FINISH_GRACE_MS) ||
              (done + stuck == racers && now > s->start_at + 2000) ||
              now > s->start_at + RACE_MAX_MS || g_end_request;
  if (over) host_results(now);
}

// ---------------------------------------------------------------- trades (host)

// A trade's offers as both sides saw them: Accept sends this, so a change to either
// offer makes an earlier Accept count for nothing.
static uint32_t trade_hash(const Trade *t) {
  uint32_t h = 2166136261u;
  const uint8_t *parts[3] = {(const uint8_t *)&t->id, (const uint8_t *)&t->oa, (const uint8_t *)&t->ob};
  const size_t len[3] = {sizeof t->id, sizeof t->oa, sizeof t->ob};
  for (int k = 0; k < 3; k++)
    for (size_t i = 0; i < len[k]; i++) h = (h ^ parts[k][i]) * 16777619u;
  return h ? h : 1;
}

// An offer cut down to what its giver has.
static Offer offer_checked(const Info *p) {
  Offer o = p->offer;
  if (o.cash < 0) o.cash = 0;
  if (p->money >= 0 && o.cash > p->money) o.cash = p->money;
  for (int i = 0; i < ITEMS; i++) {
    int have = p->items[i] > 0 ? p->items[i] : 0;
    if (o.item[i] < 0) o.item[i] = 0;
    if (o.item[i] > have) o.item[i] = (int16_t)have;
  }
  // animals: the giver's game checks they are still in the trailer when it is done
  for (int k = 0; k < OFFER_ANIMALS; k++)
    for (int j = 0; j < k; j++)
      if (o.animal[k] == o.animal[j]) o.animal[k] = 0;
  for (int k = 0; k < OFFER_ANIMALS; k++)
    if (!o.animal[k]) o.lend &= (uint8_t)~(1u << k);
  o.lend &= (1u << OFFER_ANIMALS) - 1;
  o.pad = 0;
  return o;
}

static bool trading(uint32_t id) { // in a trade that is asked or open
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    if ((t->status == TR_ASKED || t->status == TR_OPEN) && (t->a == id || t->b == id)) return true;
  }
  return false;
}

static void host_trades(int64_t now) {
  static uint32_t next_id;
  if (!next_id) next_id = (arc4random() % 100000u) * 1000u + 1;
  State *s = &g_st;
  for (int i = 0; i < TRADES; i++) {
    Trade *t = &s->trade[i];
    if (t->status == TR_FREE) continue;
    if (t->status == TR_DONE || t->status == TR_OFF) {
      if (now > t->until) memset(t, 0, sizeof *t);
      continue;
    }
    const Info *A = player(t->a), *B = player(t->b);
    bool off = !A || !B || A->trade_with != t->b || A->trade_req != t->req;
    if (!off && t->status == TR_ASKED) {
      if (B->trade_no == t->a) off = true;
      else if (B->trade_with == t->a) t->status = TR_OPEN;
    } else if (!off && t->status == TR_OPEN && B->trade_with != t->a) {
      off = true;
    }
    if (off) {
      t->status = TR_OFF;
      t->until = now + 4000;
      hmp_log("mp: trade %u called off", t->id);
      continue;
    }
    if (t->status == TR_OPEN) {
      t->oa = offer_checked(A);
      t->ob = offer_checked(B);
      uint32_t h = trade_hash(t);
      if (A->trade_ok == h && B->trade_ok == h) {
        t->status = TR_DONE;
        t->until = now + 10000;
        int na = 0, nb = 0;
        for (int k = 0; k < OFFER_ANIMALS; k++) na += t->oa.animal[k] != 0, nb += t->ob.animal[k] != 0;
        hmp_log("mp: trade %u done: %.16s gives $%d, %d tools, %d animals; %.16s gives $%d, %d tools, %d animals",
                t->id, A->name, t->oa.cash, t->oa.item[0] + t->oa.item[1] + t->oa.item[2] + t->oa.item[3] + t->oa.item[4], na,
                B->name, t->ob.cash, t->ob.item[0] + t->ob.item[1] + t->ob.item[2] + t->ob.item[3] + t->ob.item[4], nb);
      }
    }
  }
  // new requests
  for (int i = 0; i < s->n; i++) {
    const Info *A = &s->p[i];
    if (!A->trade_with || A->trade_with == A->id || !player(A->trade_with)) continue;
    bool known = false;
    for (int k = 0; k < TRADES; k++) {
      const Trade *t = &s->trade[k];
      if (t->status == TR_FREE) continue;
      if (t->a == A->id && t->b == A->trade_with && t->req == A->trade_req) known = true;
      // they asked me: my trade_with is my answer to it (also while it is done or off,
      // until my game has seen that and cleared it), unless I asked anew since
      if (t->b == A->id && t->a == A->trade_with &&
          (t->status == TR_ASKED || t->status == TR_OPEN || A->trade_req == t->req_b))
        known = true;
    }
    if (known || trading(A->id) || trading(A->trade_with)) continue;
    for (int k = 0; k < TRADES; k++) {
      Trade *t = &s->trade[k];
      if (t->status != TR_FREE) continue;
      memset(t, 0, sizeof *t);
      t->id = next_id++;
      t->a = A->id;
      t->b = A->trade_with;
      t->req = A->trade_req;
      t->req_b = player(A->trade_with)->trade_req;
      t->status = TR_ASKED;
      hmp_log("mp: trade %u: %.16s asks %.16s", t->id, A->name, player(t->b)->name);
      break;
    }
  }
}

static void host_update(int64_t now) {
  host_add_or_update(&g_me, NULL, now);
  for (int i = 0; i < MP_MAX; i++) {
    if (g_slot[i].used && !g_slot[i].local && now - g_slot[i].last_ms > DROP_MS) {
      char msg[96];
      snprintf(msg, sizeof msg, "%.16s left", g_slot[i].info.name);
      note(msg);
      g_slot[i].used = false;
    }
  }
  State *s = &g_st;
  switch (s->phase) {
  case PH_LOBBY:
    if (g_start_request) host_start(now);
    break;
  case PH_COUNTDOWN:
    if (now >= s->start_at) s->phase = PH_RACING;
    break;
  case PH_RACING:
    host_racing(now);
    break;
  case PH_RESULTS:
    if (now >= s->phase_end) {
      s->phase = PH_LOBBY;
      memset(s->lane_id, 0, sizeof s->lane_id);
      memset(s->lane_horse, 0, sizeof s->lane_horse);
    }
    break;
  }
  g_start_request = g_end_request = false;
  s->n = 0;
  for (int i = 0; i < MP_MAX; i++) {
    if (!g_slot[i].used) continue;
    s->p[s->n] = g_slot[i].info;
    s->payout[s->n] = 0;
    for (int k = 0; k < g_npay; k++)
      if (g_pay_id[k] == g_slot[i].info.id) s->payout[s->n] += g_pay_amt[k];
    s->n++;
  }
  host_trades(now);
  g_st_ms = now_ms();
  if (now - g_last_state_ms >= 100) {
    g_last_state_ms = now;
    static uint8_t wire[sizeof(State) + 64];
    int wl = state_pack(s, wire, (int)sizeof wire);
    static bool s_said;
    if (!s_said && s->n >= 2) {
      s_said = true;
      hmp_log("mp: state packet %d bytes for %d players (Info %zu, State %zu)", wl, s->n, sizeof(Info), sizeof(State));
    }
    for (int i = 0; i < MP_MAX && wl > 0; i++)
      if (g_slot[i].used && !g_slot[i].local) send_pk(&g_slot[i].addr, PK_STATE, wire, (size_t)wl);
  }
}

// ---------------------------------------------------------------- receiving

static void on_pose(const Hdr *h, const uint8_t *body, int len, const uint8_t *raw, int rawlen) {
  if (len < (int)sizeof(PoseHdr)) return;
  PoseHdr ph;
  memcpy(&ph, body, sizeof ph);
  if (ph.horse >= MY_MAX_HORSES) return;
  Remote *rm = remote_for(h->from, ph.horse, true);
  // UDP can reorder: skip a pose sent before the one we have (packet numbers wrap)
  if (rm->race == ph.race_id && rm->ms && (int32_t)(h->seq - rm->seq) <= 0) return;
  static HorsePose tmp; // a bad packet leaves the pose we show alone
  if (!pose_decode(body + sizeof ph, len - (int)sizeof ph, &tmp)) {
    g_pose_bad++;
    return;
  }
  rm->pose = tmp;
  rm->race = ph.race_id;
  rm->seq = h->seq;
  rm->ms = now_ms();
  if (g_mode == MODE_HOST) { // pass it on, unchanged
    for (int i = 0; i < MP_MAX; i++)
      if (g_slot[i].used && !g_slot[i].local && g_slot[i].info.id != h->from)
        net_send(&g_slot[i].addr, raw, (size_t)rawlen);
  }
}

static void on_cargo(uint32_t from, const uint8_t *body, int len);
static void on_animal(const Hdr *h, const uint8_t *body, int len);
static void on_got(const Hdr *h, const uint8_t *body, int len);
static void on_loan_call(const Hdr *h, const uint8_t *body, int len);
static void on_chat(const Hdr *h, const uint8_t *body, int len);
static const char *chat_recent(uint32_t id);

static bool same_addr(const NetAddr *a, const NetAddr *b) { return a->ip == b->ip && a->port == b->port; }

// Who may send this: a client hears only its host (which passes on the others'
// packets); the host hears each player only from the address they joined from, and a
// newcomer only saying hello. Anyone else who finds the port is ignored.
static bool sender_ok(const Hdr *h, const NetAddr *from) {
  if (!h->from) return false;
  if (g_mode == MODE_CLIENT) return same_addr(from, &g_host_addr);
  if (g_mode != MODE_HOST) return false;
  const Slot *s = slot_by_id(h->from);
  if (s) return !s->local && same_addr(&s->addr, from);
  return h->type == PK_INFO || h->type == PK_PING || h->type == PK_BYE;
}

// A player's state as it came off the network: strings ended, counts and numbers
// within what the rest of the mod expects.
static void info_clean(Info *p) {
  p->name[NAME_LEN - 1] = 0;
  if (p->nh > MY_MAX_HORSES) p->nh = MY_MAX_HORSES;
  if (p->bet_horse >= MY_MAX_HORSES) p->bet_horse = 0;
  for (int k = 0; k < MY_MAX_HORSES; k++) {
    p->hname[k][sizeof p->hname[k] - 1] = 0;
    if (!isfinite(p->progress[k])) p->progress[k] = 0;
    if (p->lane[k] >= 16) p->lane[k] = 0;
  }
  if (p->bet < 0) p->bet = 0;
}

static void state_clean(State *s) {
  if (s->n > MP_MAX) s->n = MP_MAX;
  if (s->phase > PH_RESULTS) s->phase = PH_LOBBY;
  for (int i = 0; i < MP_MAX; i++) info_clean(&s->p[i]);
  for (int i = 0; i < RACE_LANES; i++) {
    if (s->lane_horse[i] >= MY_MAX_HORSES) s->lane_horse[i] = 0;
    if (s->lane_place[i] < 0 || s->lane_place[i] > 8) s->lane_place[i] = 0;
  }
}

// Host: pass a packet on, unchanged, to everyone but its sender.
static void relay_all(const Hdr *h, const uint8_t *raw, int rawlen) {
  for (int i = 0; i < MP_MAX; i++)
    if (g_slot[i].used && !g_slot[i].local && g_slot[i].info.id != h->from)
      net_send(&g_slot[i].addr, raw, (size_t)rawlen);
}

static void receive(int64_t now) {
  static uint8_t buf[16384];
  for (int k = 0; k < 400; k++) {
    NetAddr from;
    int n = net_recv(buf, sizeof buf, &from);
    if (n < 0) break;
    if (n < (int)sizeof(Hdr)) continue;
    Hdr h;
    memcpy(&h, buf, sizeof h);
    if (h.magic != MAGIC || h.version != PROTO_VERSION || h.from == g_me.id || !sender_ok(&h, &from)) continue;
    const uint8_t *body = buf + sizeof h;
    int len = n - (int)sizeof h;
    switch (h.type) {
    case PK_INFO:
      if (g_mode == MODE_HOST && len == (int)sizeof(Info)) {
        Info in;
        memcpy(&in, body, sizeof in);
        if (in.id != h.from) break; // only their own
        info_clean(&in);
        host_add_or_update(&in, &from, now);
      }
      break;
    case PK_PING:
      if (g_mode == MODE_HOST && len == (int)sizeof(Ping)) {
        Ping p;
        memcpy(&p, body, sizeof p);
        p.t_host = now;
        send_pk(&from, PK_PONG, &p, sizeof p);
      }
      break;
    case PK_PONG:
      if (g_mode == MODE_CLIENT && len == (int)sizeof(Ping)) {
        Ping p;
        memcpy(&p, body, sizeof p);
        int64_t rtt = now - p.t_client;
        g_best_rtt += 1; // let a slowly worsening network replace an old best
        if (rtt >= 0 && rtt <= g_best_rtt) {
          g_best_rtt = rtt;
          g_offset = p.t_host - (p.t_client + rtt / 2);
        }
      }
      break;
    case PK_STATE:
      if (g_mode == MODE_CLIENT && state_unpack(body, len, &g_st)) {
        bool first = !g_st_ms;
        state_clean(&g_st);
        g_st_ms = now;
        if (first) note("connected to the host");
      }
      break;
    case PK_POSE:
      on_pose(&h, body, len, buf, n);
      break;
    case PK_TRUCK: // where their truck is on the map, and how it looks
      if (map_decode(h.from, body, len) && g_mode == MODE_HOST)
        for (int i = 0; i < MP_MAX; i++) // pass it on, unchanged
          if (g_slot[i].used && !g_slot[i].local && g_slot[i].info.id != h.from)
            net_send(&g_slot[i].addr, buf, (size_t)n);
      break;
    case PK_CHAT:
      on_chat(&h, body, len);
      if (g_mode == MODE_HOST) relay_all(&h, buf, n);
      break;
    case PK_CARGO: // what is in their trailer (while they trade)
      on_cargo(h.from, body, len);
      if (g_mode == MODE_HOST) relay_all(&h, buf, n);
      break;
    case PK_ANIMAL: // an animal they gave me, or (host) someone else
    case PK_GOT:    // ... and the answer
    case PK_LOAN:   // a lender asking for their animal back
      if (len >= 4) {
        uint32_t to;
        memcpy(&to, body, 4);
        if (to == g_me.id) {
          if (h.type == PK_ANIMAL) on_animal(&h, body, len);
          else if (h.type == PK_GOT) on_got(&h, body, len);
          else on_loan_call(&h, body, len);
        } else if (g_mode == MODE_HOST) {
          Slot *s = slot_by_id(to);
          if (s && !s->local) net_send(&s->addr, buf, (size_t)n);
        }
      }
      break;
    case PK_BYE:
      if (g_mode == MODE_HOST) {
        Slot *s = slot_by_id(h.from);
        if (s) s->last_ms = 0;
      }
      break;
    }
  }
}

// ---------------------------------------------------------------- this player

// My horses as the shared race shows them: standing at the start until my game's race
// starts, live while it runs, and then frozen where they were last seen (the game may
// go back to the betting booth by itself once its race is over, and then lane N is the
// next race's horse).
static HorsePose g_my_pose[MY_MAX_HORSES];
static uint32_t g_my_pose_race;
static bool g_my_race_ran;

static void update_my_pose(void) {
  const LocalRace *L = race_local();
  const State *s = &g_st;
  if (g_my_pose_race != s->race_id) {
    g_my_pose_race = s->race_id;
    for (int k = 0; k < MY_MAX_HORSES; k++) g_my_pose[k].valid = false;
    g_my_race_ran = false;
  }
  if (!g_me.racer || lane_any(g_me.id) < 0) return;
  bool live;
  if (s->phase == PH_RACING && L->running) {
    g_my_race_ran = true;
    live = true;
  } else {
    live = !g_my_race_ran && (s->phase == PH_COUNTDOWN || s->phase == PH_RACING);
  }
  for (int k = 0; k < g_me.nh; k++) {
    const HorsePose *p = race_pose(g_me.lane[k]);
    if (live && p && p->valid && lane_of(g_me.id, k) >= 0) g_my_pose[k] = *p;
  }
}

static const HorsePose *my_pose(int k) {
  return k >= 0 && k < MY_MAX_HORSES && g_my_pose[k].valid ? &g_my_pose[k] : NULL;
}

static void update_me(void) {
  update_my_pose();
  const LocalRace *L = race_local();
  g_me.on_track = L->on_track;
  // which horses I race: fixed while I am in the shared race, else what my game shows
  if (lane_any(g_me.id) < 0) {
    if (g_lane_manual) {
      g_me.nh = 1;
      g_me.lane[0] = (uint8_t)g_manual_lane;
    } else if (L->on_track) {
      int n = L->own_n < MY_MAX_HORSES ? L->own_n : MY_MAX_HORSES;
      g_me.nh = (uint8_t)n;
      for (int k = 0; k < n; k++) g_me.lane[k] = (uint8_t)L->own_lanes[k];
      if (n && !g_role_chosen) g_me.racer = 1;
    }
  }
  // at the old track the mod puts the horses out itself, so being there with one counts
  if (L->course == COURSE_OLD && L->trailer_horse && !g_role_chosen) g_me.racer = 1;
  // ...as many as raced there last time
  if (L->course == COURSE_OLD && L->running && L->own_n > 0 && !g_old_want_set) g_old_want = L->own_n;
  bool lanes_ok = g_me.nh > 0;
  for (int k = 0; k < g_me.nh; k++) lanes_ok &= g_me.lane[k] < L->lanes;
  // still putting horses out of the trailer: not ready until they are all out
  bool placing = L->course == COURSE_OLD && L->trailer_horse && L->own_n < g_old_want;
  g_me.ready = g_me.racer && lanes_ok && L->on_track && !L->running && !placing;
  g_me.placing = placing;
  g_me.where = L->on_map ? WHERE_MAP : !L->on_track ? WHERE_ELSEWHERE
               : L->course == COURSE_OLD ? WHERE_OLD : WHERE_TRACK;
  // my horses' names, ages and colours (kept while they race)
  if (lane_any(g_me.id) < 0 && L->on_track) {
    for (int k = 0; k < MY_MAX_HORSES; k++) {
      int lane = k < g_me.nh ? g_me.lane[k] : -1;
      bool ok = lane >= 0 && lane < LOCAL_MAX_LANES;
      snprintf(g_me.hname[k], sizeof g_me.hname[k], "%s", ok ? L->lane_name[lane] : "");
      g_me.hage[k] = ok && L->lane_age[lane] >= 0 && L->lane_age[lane] < 255 ? (uint8_t)L->lane_age[lane] : 255;
      g_me.hmax[k] = ok && L->lane_max_age[lane] >= 0 && L->lane_max_age[lane] < 255 ? (uint8_t)L->lane_max_age[lane] : 255;
      const HorsePose *p = ok ? race_pose(lane) : NULL;
      if (p && p->valid) g_me.hcol[k] = p->cloth;
    }
  }
  int m = money_get();
  g_me.money = m;
  for (int i = 0; i < ITEMS; i++) g_me.items[i] = (int16_t)cargo_item_get(i);
  if (g_me.racer) {
    bool in = lane_any(g_me.id) >= 0;
    for (int k = 0; k < g_me.nh; k++) {
      const HorsePose *p = in ? my_pose(k) : race_pose(g_me.lane[k]);
      if (p && p->valid) g_me.progress[k] = p->progress;
    }
  }
}

// ---------------------------------------------------------------- travel

// Places the panel can take the truck (and the horses in its trailer) to: where it
// parks beside each, and where on screen its entrance is once parked there.
typedef struct {
  const char *label;
  float x, y;   // truck position on the map (Crispr+1202e8,2f8,28)
  float ex, ey; // its entrance on screen, world units
} Place;
static const Place k_places[] = {
    {"Race track", 3190.0f, 3718.0f, 153.0f, 71.0f},
    {"Old track", 4246.0f, 4038.0f, 162.0f, 64.0f},
};
static int g_travel = -1;   // place being travelled to
static int64_t g_travel_ms; // when to drive in

static void travel_start(int i) {
  uint64_t a;
  if (!cargo_ok() || !scan_resolve("Crispr+1202e8,2f8,28", &a)) {
    note("could not find your truck");
    return;
  }
  int32_t v[2];
  memcpy(&v[0], &k_places[i].x, 4);
  memcpy(&v[1], &k_places[i].y, 4);
  if (!scan_write_i32(a, v[0]) || !scan_write_i32(a + 4, v[1])) {
    note("could not move your truck");
    return;
  }
  hmp_log("mp: truck moved to the %s (%.0f,%.0f)", k_places[i].label, k_places[i].x, k_places[i].y);
  g_travel = i;
  g_travel_ms = now_ms() + 700; // let the camera catch up, then drive in
}

static void travel_step(int64_t now) {
  if (g_travel < 0 || now < g_travel_ms) return;
  const LocalRace *L = race_local();
  if (L->on_map) hmp_click_world(k_places[g_travel].ex, k_places[g_travel].ey);
  g_travel = -1;
}

// The main track: a racer with no horse entered is taken to the Paddock, where the mod
// drags a horse from the trailer into the corral (the game's $25 entry, as the player
// would) and goes back to the track. Twice at most per visit to the track; in the
// Paddock it only acts when it brought the player there.
static bool g_auto_enter = true;
static int g_enter_trips, g_enter_drags;
static int64_t g_enter_ms;

static void paddock_step(int64_t now) {
  const LocalRace *L = race_local();
  if (L->on_map) { // a new visit
    g_enter_trips = g_enter_drags = 0;
    return;
  }
  if (!g_auto_enter || !g_me.racer || g_lane_manual || now < g_enter_ms || lane_any(g_me.id) >= 0) return;
  if (L->on_track && L->course == COURSE_MAIN && !L->running && L->own_n == 0) {
    if (g_enter_trips >= 2) return;
    int m = money_get();
    if (m >= 0 && m < 25) {
      g_enter_trips = 2;
      note("You need $25 to enter a horse at the race track");
      return;
    }
    g_enter_trips++;
    g_enter_drags = 0;
    g_enter_ms = now + 3000;
    hmp_click_world(PADDOCK_SIGN_X, PADDOCK_SIGN_Y);
    hmp_log("mp: to the Paddock to enter a horse (trip %d)", g_enter_trips);
  } else if (L->in_paddock && g_enter_trips > 0 && g_enter_trips <= 2) {
    g_enter_ms = now + 3000;
    if (L->paddock_entered) {
      hmp_click_world(TRACK_SIGN_X, TRACK_SIGN_Y);
      hmp_log("mp: horse entered, back to the track");
    } else if (L->trailer_n > 0 && g_enter_drags < 2 && g_enter_drags < L->trailer_n + 1) {
      // a horse the game refuses (hungry, tired) stays in the trailer: next try, the next horse
      int k = g_enter_drags % L->trailer_n;
      g_enter_drags++;
      g_enter_ms = now + 5000;
      hmp_drag_world_hold(L->trailer_x[k], L->trailer_y[k], (PADDOCK_X0 + PADDOCK_X1) / 2, (PADDOCK_Y0 + PADDOCK_Y1) / 2, 70, 60);
      hmp_log("mp: entering a horse in the Paddock (try %d)", g_enter_drags);
    } else {
      g_enter_trips = 3; // no more this visit
      note(L->trailer_horse ? "The Paddock would not take your horse (hungry or tired? see Options)"
                            : "No horse in your trailer to enter");
      hmp_click_world(TRACK_SIGN_X, TRACK_SIGN_Y);
    }
  }
}

static void race_actions(int64_t now) {
  State *s = &g_st;
  const LocalRace *L = race_local();
  int my_lane = lane_any(g_me.id);
  // a new race of mine: no finishes yet
  if (my_lane >= 0 && g_me.fin_race != s->race_id) {
    g_me.fin_race = s->race_id;
    for (int k = 0; k < MY_MAX_HORSES; k++) g_me.fin_frames[k] = -1;
  }
  // The Old Abandoned Track sends the horses back to the trailer after every race: put
  // them on the start line again (a drag each, as the player would), as many as raced
  // last time, ready for the next one.
  static int64_t s_place_ms;
  bool before_start = s->phase == PH_LOBBY || s->phase == PH_COUNTDOWN ||
                      (s->phase == PH_RACING && my_lane >= 0 && g_started_race != s->race_id);
  int want = my_lane >= 0 ? lanes_of(g_me.id) : g_old_want; // in a race: only its horses
  if (g_me.racer && L->course == COURSE_OLD && L->trailer_horse && !L->running && before_start &&
      L->own_n < want && now >= s_place_ms) {
    s_place_ms = now + 4000;
    // The game leaves a horse where it is dropped (no slots): the first on the outline,
    // each next one a row below the lowest out (a horse dropped at y stands on y + 34).
    float drop_y = OLD_DROP_Y;
    for (int k = 0; k < L->own_n; k++)
      if (L->ground[L->own_lanes[k]] - 8.0f > drop_y) drop_y = L->ground[L->own_lanes[k]] - 8.0f;
    if (drop_y > OLD_DROP_Y + 26.0f * (MY_MAX_HORSES - 1)) drop_y = OLD_DROP_Y + 26.0f * (MY_MAX_HORSES - 1);
    hmp_drag_world(L->trailer_wx, L->trailer_wy, OLD_DROP_X, drop_y);
    hmp_log("mp: putting a horse on the old track's start line (%d of %d out)", L->own_n, want);
  }
  paddock_step(now);
  if ((s->phase == PH_COUNTDOWN || s->phase == PH_RACING) && my_lane >= 0 &&
      g_started_race != s->race_id) {
    int64_t local_start = s->start_at - g_offset;
    // The Race! button only shows once a Win? bet is chosen in the game.
    if (now >= local_start - 900 && g_clicked_win_race != s->race_id) {
      g_clicked_win_race = s->race_id;
      if (L->course == COURSE_MAIN && L->on_track && !L->running && L->bet_lane < 0 &&
          g_me.lane[0] < L->lanes && L->win_y[g_me.lane[0]] > 0)
        hmp_click_world(212.0f, L->win_y[g_me.lane[0]]);
    }
    if (now >= local_start) {
      if (g_start_try_race != s->race_id) {
        g_start_try_race = s->race_id;
        g_start_tries = 0;
        g_next_try_ms = now;
      }
      if (!L->on_track) {
        g_started_race = s->race_id;
        note("could not start your race: be on the race track before the start");
      } else if (L->running) {
        g_started_race = s->race_id; // the player started it a moment early
      } else if (L->race_button) {
        g_started_race = s->race_id;
        hmp_click_world(L->race_wx, L->race_wy); // Race!
        hmp_log("mp: starting my local race for race %u", s->race_id);
      } else if (now >= g_next_try_ms) {
        // No Race! button yet: no bet chosen, or the bookie has a tip to finish
        // (new bet types come with one). Choose the bet, or click the tip on.
        if (g_start_tries++ >= 15) {
          g_started_race = s->race_id;
          note("could not start your race: no Race! button in your game");
        } else if (L->course == COURSE_OLD) {
          // waiting for my horse to be put on the start line (above)
        } else if (L->bet_lane < 0 && g_me.lane[0] < L->lanes && L->win_y[g_me.lane[0]] > 0) {
          hmp_click_world(212.0f, L->win_y[g_me.lane[0]]);
        } else {
          hmp_click_world(278.0f, 70.0f); // the bookie's speech box
        }
        g_next_try_ms = now + 400;
      }
    }
  }
  // my horses finished in my game
  for (int h = 0; h < g_me.nh; h++) {
    int lane = g_me.lane[h];
    if (s->phase != PH_RACING || lane_of(g_me.id, h) < 0 || g_started_race != s->race_id ||
        !L->running || g_me.fin_frames[h] >= 0 || lane >= LOCAL_MAX_LANES || L->finish_frame[lane] < 0)
      continue;
    // Races run 4 to 8 furlongs: times are scaled to 8 furlongs (400 world units) so
    // they compare.
    float k = L->course_w > 50.0f ? 400.0f / L->course_w : 1.0f;
    g_me.fin_frames[h] = (int32_t)lrintf((float)L->finish_frame[lane] * k);
    hmp_log("mp: my horse %d finished race %u in %d frames (%d as 8 furlongs)", h + 1, s->race_id,
            L->finish_frame[lane], g_me.fin_frames[h]);
  }
  // the stake is taken when the race starts
  if (s->phase == PH_RACING && g_locked_race != s->race_id) {
    g_locked_race = s->race_id;
    g_last_stake = 0;
    if (g_me.bet > 0 && lane_of(g_me.bet_on, g_me.bet_horse) >= 0) {
      int m = money_get();
      int stake = m < 0 ? 0 : (g_me.bet < m ? g_me.bet : m);
      if (stake > 0 && money_set(m - stake)) {
        g_me.bet = stake;
        g_me.bet_race = s->race_id;
        g_last_stake = stake;
        g_last_bet_on = g_me.bet_on;
        g_last_bet_horse = g_me.bet_horse;
        hmp_log("mp: staked $%d on race %u", stake, s->race_id);
      } else {
        note("could not take your bet (no money?)");
      }
    }
  }
  // The shared race is over: click the ticket of my game's race (it waits for that,
  // even with horses still out on the track), which takes my game back to the
  // betting booth, ready for the next race.
  if (s->phase == PH_RESULTS && g_started_race == s->race_id && g_ticket_race != s->race_id) {
    g_ticket_race = s->race_id;
    g_ticket_tries = 0;
    g_ticket_ms = now + 1500;
  }
  if (g_ticket_race == s->race_id && g_ticket_tries < 5 && now >= g_ticket_ms) {
    if (L->on_track && L->running) {
      g_ticket_tries++;
      g_ticket_ms = now + 1500;
      if (L->course == COURSE_OLD) {
        hmp_click_world(L->restart_wx, L->restart_wy); // Restart: the horse goes back
        hmp_log("mp: clicking Restart on the old track");
      } else {
        hmp_click_world(160.0f, 168.0f);
        hmp_log("mp: clicking my race's ticket");
      }
    } else {
      g_ticket_tries = 5; // back at the booth (or away from the track)
    }
  }
  // winnings
  if (s->phase == PH_RESULTS && g_paid_race != s->race_id) {
    g_paid_race = s->race_id;
    g_last_payout = 0;
    for (int i = 0; i < s->n; i++) {
      if (s->p[i].id != g_me.id) continue;
      int pay = s->payout[i];
      if (pay > 0) {
        int m = money_get();
        if (m >= 0 && money_set(m + pay)) g_last_payout = pay;
        hmp_log("mp: paid $%d for race %u", pay, s->race_id);
      }
    }
    if (g_me.bet_race == s->race_id) { // settled: a new race needs a new bet
      g_me.bet = 0;
      g_me.bet_on = 0;
      g_me.bet_horse = 0;
      g_me.bet_race = 0;
    }
  }
}


static void send_my_horse(void) {
  State *s = &g_st;
  const LocalRace *L = race_local();
  // Before a race, my horses on the start line, ten times a second, for everyone's
  // line-up (sent as race 0); in a race, every other frame.
  bool lineup = s->phase == PH_LOBBY && g_me.racer && g_me.nh > 0 && L->on_track && !L->running;
  if (lineup) {
    if (g_frame_n % 6) return;
  } else {
    if (!(s->phase == PH_COUNTDOWN || s->phase == PH_RACING || s->phase == PH_RESULTS)) return;
    if (lane_any(g_me.id) < 0 || (g_frame_n & 1)) return;
  }
  for (int h = 0; h < g_me.nh; h++) {
    const HorsePose *p = lineup ? race_pose(g_me.lane[h]) : my_pose(h);
    if (!p || !p->valid || (!lineup && lane_of(g_me.id, h) < 0)) continue;
    static uint8_t buf[8192];
    PoseHdr ph = {lineup ? 0 : s->race_id, (uint32_t)L->frames, (uint8_t)h, {0}};
    memcpy(buf, &ph, sizeof ph);
    int n = pose_encode(p, buf + sizeof ph, (int)(sizeof buf - sizeof ph - 64));
    if (n < 0) {
      g_pose_fail++;
      continue;
    }
    g_pose_bytes = n;
    if (n > g_pose_max) g_pose_max = n;
    if (g_mode == MODE_CLIENT) {
      send_pk(&g_host_addr, PK_POSE, buf, sizeof ph + (size_t)n);
    } else {
      for (int i = 0; i < MP_MAX; i++)
        if (g_slot[i].used && !g_slot[i].local)
          send_pk(&g_slot[i].addr, PK_POSE, buf, sizeof ph + (size_t)n);
    }
  }
}

// My truck on the map: 20 times a second while I drive, now and then elsewhere (so
// others see it parked where I left the map).
static void send_my_truck(void) {
  if (g_frame_n % (map_on_now() ? 3 : 30)) return;
  static uint8_t buf[1024];
  int n = map_encode(buf, (int)sizeof buf, (uint32_t)now_ms());
  if (n <= 0) return;
  if (g_mode == MODE_CLIENT) {
    send_pk(&g_host_addr, PK_TRUCK, buf, (size_t)n);
  } else {
    for (int i = 0; i < MP_MAX; i++)
      if (g_slot[i].used && !g_slot[i].local) send_pk(&g_slot[i].addr, PK_TRUCK, buf, (size_t)n);
  }
}

// ---------------------------------------------------------------- drawing

static Rgba rgb(int r, int g, int b) { return (Rgba){(uint8_t)r, (uint8_t)g, (uint8_t)b, 255}; }
#define C_INK rgb(30, 30, 30)
#define C_DIM rgb(115, 115, 115)
#define C_RED rgb(200, 40, 60)
#define C_GREEN rgb(20, 130, 40)
#define C_BLUE rgb(69, 97, 232)
#define C_PAPER ((Rgba){252, 250, 240, 240})

static int stake_on(uint32_t racer, int h, bool locked_only) {
  int sum = 0;
  for (int i = 0; i < g_st.n; i++) {
    const Info *p = &g_st.p[i];
    if (p->bet_on != racer || p->bet_horse != h || p->bet <= 0) continue;
    if (locked_only && p->bet_race != g_st.race_id) continue;
    sum += p->bet;
  }
  return sum;
}

// Each lane's stake, kept from the race: the bets are settled (cleared) once the
// results are in. Updated every frame while a race runs.
static int g_lane_stake[RACE_LANES];
static uint32_t g_lane_stake_race;
static void keep_lane_stakes(void) {
  if (g_st.phase != PH_RACING) return;
  g_lane_stake_race = g_st.race_id;
  int k = 0; // in the order entries() lists them: the lanes that hold a horse
  for (int i = 0; i < RACE_LANES; i++)
    if (g_st.lane_id[i]) g_lane_stake[k++] = stake_on(g_st.lane_id[i], g_st.lane_horse[i], true);
}

static int pool_now(bool locked_only) {
  int sum = 0;
  for (int i = 0; i < g_st.n; i++) {
    const Info *p = &g_st.p[i];
    if (!p->bet_on || p->bet <= 0 || (locked_only && p->bet_race != g_st.race_id)) continue;
    sum += p->bet;
  }
  return sum;
}

// The horses on screen: in a race, its lanes; before one, the line-up so far (every
// racer's horses on a start line, in the order the host will give them lanes).
typedef struct {
  uint32_t id;
  int h;
} Entry;

static int entries(Entry *e) {
  const State *s = &g_st;
  int n = 0;
  if (s->phase != PH_LOBBY) {
    for (int i = 0; i < RACE_LANES; i++)
      if (s->lane_id[i]) e[n++] = (Entry){s->lane_id[i], s->lane_horse[i]};
    return n;
  }
  for (int k = 0; k < MY_MAX_HORSES; k++)
    for (int i = 0; i < s->n && n < RACE_LANES; i++) {
      const Info *p = &s->p[i];
      if (p->racer && p->on_track && p->nh > k) e[n++] = (Entry){p->id, k};
    }
  return n;
}

static const HorsePose *entry_pose(const Entry *e) {
  const State *s = &g_st;
  bool lobby = s->phase == PH_LOBBY;
  if (e->id == g_me.id) {
    if (!lobby) return my_pose(e->h);
    const HorsePose *p = e->h < g_me.nh ? race_pose(g_me.lane[e->h]) : NULL;
    return p && p->valid ? p : NULL;
  }
  Remote *rm = remote_for(e->id, e->h, false);
  if (!rm || rm->race != (lobby ? 0u : s->race_id) || now_ms() - rm->ms > 2000) return NULL;
  return &rm->pose;
}

static Rgba entry_col(const Entry *e) {
  const Info *p = player(e->id);
  if (p && e->h < MY_MAX_HORSES && p->hcol[e->h].a) return p->hcol[e->h];
  const HorsePose *hp = entry_pose(e);
  return hp ? hp->cloth : rgb(120, 120, 120);
}

// The record book: every horse that raced while I watched, and every player's bets.
// Each player keeps their own book from the results they see, in HMP_HOME/records.txt,
// so it lasts from one session to the next. Horses go by owner and horse name (player
// ids change with each session).
typedef struct {
  char owner[NAME_LEN];
  char name[16];
  int races, wins, podium, best; // podium: 1st to 3rd; best: frames, -1 none
} Rec;
typedef struct {
  char name[NAME_LEN];
  int bets, won; // bets placed, bets that paid
  int net;       // money won minus money staked (a pool taken counts as won)
} Bettor;
#define REC_MAX 200
#define BETTOR_MAX 64
static Rec g_rec[REC_MAX];
static int g_nrec;
static Bettor g_bettor[BETTOR_MAX];
static int g_nbettor;
static uint32_t g_rec_race;
static bool g_board; // the Records box is open

static void records_path(char *out, size_t n) { snprintf(out, n, "%s/records.txt", hmp_home()); }

static void rec_key(uint32_t id, int h, char owner[NAME_LEN], char name[16]) {
  const Info *p = player(id);
  snprintf(owner, NAME_LEN, "%s", p ? p->name : "?");
  if (p && h >= 0 && h < MY_MAX_HORSES && p->hname[h][0]) snprintf(name, 16, "%s", p->hname[h]);
  else snprintf(name, 16, "Horse %d", h + 1);
}

static Rec *rec_find(const char *owner, const char *name, bool create) {
  for (int i = 0; i < g_nrec; i++)
    if (!strcmp(g_rec[i].owner, owner) && !strcmp(g_rec[i].name, name)) return &g_rec[i];
  if (!create) return NULL;
  if (g_nrec >= REC_MAX) { // full: the horse with the fewest races makes room
    int k = 0;
    for (int i = 1; i < g_nrec; i++)
      if (g_rec[i].races < g_rec[k].races) k = i;
    g_rec[k] = g_rec[--g_nrec];
  }
  Rec *r = &g_rec[g_nrec++];
  memset(r, 0, sizeof *r);
  snprintf(r->owner, sizeof r->owner, "%s", owner);
  snprintf(r->name, sizeof r->name, "%s", name);
  r->best = -1;
  return r;
}

static Rec *rec_for(uint32_t id, int h, bool create) {
  char owner[NAME_LEN], name[16];
  rec_key(id, h, owner, name);
  return rec_find(owner, name, create);
}

static Bettor *bettor_find(const char *name, bool create) {
  for (int i = 0; i < g_nbettor; i++)
    if (!strcmp(g_bettor[i].name, name)) return &g_bettor[i];
  if (!create || g_nbettor >= BETTOR_MAX) return NULL;
  Bettor *b = &g_bettor[g_nbettor++];
  memset(b, 0, sizeof *b);
  snprintf(b->name, sizeof b->name, "%s", name);
  return b;
}

// Names are kept free of tabs and line breaks (the file is one record a line).
static void clean_field(char *t) {
  for (; *t; t++)
    if (*t == '\t' || *t == '\n' || *t == '\r') *t = ' ';
}

static void records_load(void) {
  char path[1024], line[256];
  records_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    char *field[8];
    int n = 0;
    for (char *c = line, *tok; n < 8 && (tok = strsep(&c, "\t"));) field[n++] = tok;
    if (n == 7 && !strcmp(field[0], "H")) {
      Rec *r = rec_find(field[1], field[2], true);
      r->races = atoi(field[3]);
      r->wins = atoi(field[4]);
      r->podium = atoi(field[5]);
      r->best = atoi(field[6]);
    } else if (n == 5 && !strcmp(field[0], "B")) {
      Bettor *b = bettor_find(field[1], true);
      if (!b) continue;
      b->bets = atoi(field[2]);
      b->won = atoi(field[3]);
      b->net = atoi(field[4]);
    }
  }
  fclose(f);
  hmp_log("mp: record book: %d horses, %d bettors", g_nrec, g_nbettor);
}

static void records_save(void) {
  char path[1024], tmp[1040];
  records_path(path, sizeof path);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "w");
  if (!f) return;
  fprintf(f, "# Horsey MP record book: H owner horse races wins podium best-frames / B name bets won net\n");
  for (int i = 0; i < g_nrec; i++)
    fprintf(f, "H\t%s\t%s\t%d\t%d\t%d\t%d\n", g_rec[i].owner, g_rec[i].name, g_rec[i].races, g_rec[i].wins,
            g_rec[i].podium, g_rec[i].best);
  for (int i = 0; i < g_nbettor; i++)
    fprintf(f, "B\t%s\t%d\t%d\t%d\n", g_bettor[i].name, g_bettor[i].bets, g_bettor[i].won, g_bettor[i].net);
  if (fclose(f) == 0) rename(tmp, path);
}

// Each player's stake in the race on now, noted while it runs: by the results a
// player may already have settled theirs (the host's own does so at once).
static struct {
  uint32_t id;
  int bet;
} g_stake_seen[MP_MAX];
static uint32_t g_stake_seen_race;

static int stake_seen(uint32_t id) {
  if (g_stake_seen_race != g_st.race_id) return 0;
  for (int i = 0; i < MP_MAX; i++)
    if (g_stake_seen[i].id == id) return g_stake_seen[i].bet;
  return 0;
}

static void update_records(void) {
  const State *s = &g_st;
  if (s->phase == PH_COUNTDOWN || s->phase == PH_RACING) {
    if (g_stake_seen_race != s->race_id) memset(g_stake_seen, 0, sizeof g_stake_seen);
    g_stake_seen_race = s->race_id;
    for (int i = 0; i < s->n && i < MP_MAX; i++)
      if (s->p[i].bet_race == s->race_id && s->p[i].bet > 0) g_stake_seen[i] = (typeof(g_stake_seen[0])){s->p[i].id, s->p[i].bet};
  }
  if (s->phase != PH_RESULTS || g_rec_race == s->race_id) return;
  g_rec_race = s->race_id;
  for (int i = 0; i < RACE_LANES; i++) {
    if (!s->lane_id[i]) continue;
    char owner[NAME_LEN], name[16];
    rec_key(s->lane_id[i], s->lane_horse[i], owner, name);
    clean_field(owner);
    clean_field(name);
    Rec *r = rec_find(owner, name, true);
    r->races++;
    // the host's places count, also when nobody finished (ranked by distance then)
    bool fin = s->lane_frames[i] >= 0;
    if (s->lane_place[i] == 1) r->wins++;
    if (s->lane_place[i] >= 1 && s->lane_place[i] <= 3) r->podium++;
    if (fin && (r->best < 0 || s->lane_frames[i] < r->best)) r->best = s->lane_frames[i];
  }
  for (int i = 0; i < s->n; i++) {
    const Info *p = &s->p[i];
    int stake = p->bet_race == s->race_id && p->bet > 0 ? p->bet : stake_seen(p->id);
    bool bet = stake > 0;
    if (!bet && s->payout[i] <= 0) continue;
    char nm[NAME_LEN];
    snprintf(nm, sizeof nm, "%s", p->name);
    clean_field(nm);
    Bettor *b = bettor_find(nm, true);
    if (!b) continue;
    if (bet) b->bets++;
    if (bet && s->payout[i] > 0) b->won++;
    b->net += s->payout[i] - stake;
  }
  records_save();
}

// Pari-mutuel odds: what a winning stake gets back, as a multiple ("3.2x"), from the
// pool as it stands. "--" when nobody has backed the horse yet.
static void odds_text(char *out, size_t n, int stake, int pool) {
  if (stake <= 0 || pool <= 0) snprintf(out, n, "--");
  else if (pool >= stake * 100) snprintf(out, n, "99x");
  else snprintf(out, n, "%.1fx", (double)pool / stake);
}

static const char *place_name(int p) {
  static const char *s[] = {"", "1st", "2nd", "3rd", "4th", "5th", "6th", "7th", "8th"};
  return p >= 0 && p <= 8 ? s[p] : "";
}

// UI state
static bool g_lineup;          // the line-up view is open (before a race)
static uint32_t g_hide_race;   // the player left this race's view for their own game
static bool g_sel;             // a horse is picked for its inspect card
static uint32_t g_sel_id;
static int g_sel_h;
static bool g_options;         // the panel's Options are open
static float g_mouse_x = -1, g_mouse_y = -1; // output px

static void toggle_back(uint32_t id, int h) {
  bool mine = g_me.bet_on == id && g_me.bet_horse == h;
  g_me.bet_on = mine ? 0 : id;
  g_me.bet_horse = (uint8_t)h;
  if (!mine && g_me.bet <= 0) g_me.bet = g_me.money >= 5 || g_me.money < 0 ? 5 : g_me.money;
}

// The inspect card of the picked horse: before a race, big at the top right with the
// horse drawn twice its size; during one, small at the bottom right (clear of the
// places by the post).
static void draw_card(SDL_Renderer *r, const Entry *en, int lane) {
  const State *s = &g_st;
  const Info *p = player(en->id);
  bool lobby = s->phase == PH_LOBBY;
  float W = ui_width(), H = ui_height(), cw = 196;
  float ch = lobby ? 214 : s->phase == PH_COUNTDOWN ? 104 : 84;
  float cx = W - cw - 8, cy = lobby ? 30 : H - ch - 6;
  Rgba col = entry_col(en);
  ui_rect(cx, cy, cw, ch, C_PAPER);
  ui_frame(cx, cy, cw, ch, 2, col);
  if (ui_button(cx + cw - 18, cy + 5, 13, 13, "x", false, true)) g_sel = false;
  const HorsePose *hp = entry_pose(en);
  float x = cx + 10, y = cy + 8;
  if (lobby) { // the horse, twice its size on the track, live
    float k = ui_scale();
    if (hp) view_horse(r, hp, (cx + cw / 2) * k, (cy + 104) * k, 2.0f * k, lane + 1);
    else ui_text(cx + 50, cy + 60, 8, C_DIM, "(not in view)");
    y = cy + 112;
  }
  char nm[32];
  if (p && en->h < MY_MAX_HORSES && p->hname[en->h][0]) snprintf(nm, sizeof nm, "%s", p->hname[en->h]);
  else snprintf(nm, sizeof nm, "Horse %d", en->h + 1);
  ui_text(x, y, lobby ? 14 : 11, col, "%s", nm);
  y += lobby ? 20 : 15;
  ui_text(x, y, 8, C_INK, "%.16s's horse, lane %d", p ? p->name : "?", lane + 1);
  y += 13;
  if (lobby) {
    if (p && en->h < MY_MAX_HORSES && p->hage[en->h] != 255)
      ui_text(x, y, 8, C_INK, "Age %d days (too old at %d)", p->hage[en->h], p->hmax[en->h]);
    else
      ui_text(x, y, 8, C_DIM, "Age not known");
    y += 13;
  }
  const Rec *rc = rec_for(en->id, en->h, false);
  if (rc && rc->races)
    ui_text(x, y, 8, C_INK, "%d race%s, %d win%s, %d top 3, best %.2fs", rc->races, rc->races == 1 ? "" : "s",
            rc->wins, rc->wins == 1 ? "" : "s", rc->podium, rc->best >= 0 ? rc->best / 60.0 : 0.0);
  else
    ui_text(x, y, 8, C_DIM, "No races in my record book yet");
  y += 13;
  // where it is now
  char st[48];
  if (lobby) {
    snprintf(st, sizeof st, "%s", !p ? "" : p->ready ? "Ready on the start line"
                                  : p->placing ? "Coming out of the trailer"
                                               : "On the start line");
  } else if (s->phase == PH_RESULTS) {
    if (s->lane_frames[lane] >= 0) snprintf(st, sizeof st, "Came %s in %.2fs", place_name(s->lane_place[lane]), s->lane_frames[lane] / 60.0);
    else snprintf(st, sizeof st, "Did not finish (%s)", place_name(s->lane_place[lane]));
  } else if (s->lane_frames[lane] >= 0) {
    snprintf(st, sizeof st, "Finished in %.2fs", s->lane_frames[lane] / 60.0);
  } else if (hp && s->phase == PH_RACING) {
    float pr = hp->progress < 0 ? 0 : hp->progress;
    snprintf(st, sizeof st, "%d%% of the way", (int)lrintf(pr * 100));
  } else {
    snprintf(st, sizeof st, "At the start");
  }
  ui_text(x, y, 8, C_BLUE, "%s", st);
  y += lobby ? 15 : 13;
  if (!lobby && s->phase != PH_COUNTDOWN) {
    ui_area(cx, cy, cw, ch);
    return; // bets are closed
  }
  // betting on it
  int stake = stake_on(en->id, en->h, !lobby && s->phase != PH_COUNTDOWN);
  bool mine = g_me.bet_on == en->id && g_me.bet_horse == en->h;
  bool can = lobby || s->phase == PH_COUNTDOWN;
  if (ui_button(x, y, 92, 15, mine ? "Backed" : "Back it", mine, can)) toggle_back(en->id, en->h);
  char od[12];
  odds_text(od, sizeof od, stake, pool_now(false));
  ui_text(x + 100, y + 4, 8, C_DIM, "$%d on it, pays %s", stake, od);
  ui_area(cx, cy, cw, ch); // a click on the card stays on the card
}

static void draw_race_view(SDL_Renderer *r) {
  State *s = &g_st;
  bool lobby = s->phase == PH_LOBBY;
  Entry e[RACE_LANES];
  int ne = entries(e);
  RaceView v;
  memset(&v, 0, sizeof v);
  v.lanes = ne;
  float leader = -1e9f;
  bool live = s->phase == PH_RACING || s->phase == PH_RESULTS;
  for (int i = 0; i < ne; i++) {
    ViewLane *L = &v.lane[i];
    L->used = true;
    horse_name(L->name, sizeof L->name, e[i].id, e[i].h, true);
    L->pose = entry_pose(&e[i]);
    L->col = entry_col(&e[i]);
    if (lobby) {
      L->frames = -1;
      continue;
    }
    L->frames = s->lane_frames[i];
    if (s->phase == PH_RESULTS) {
      L->place = s->lane_place[i];
    } else if (s->lane_frames[i] >= 0) { // provisional place as horses come in
      int place = 1;
      for (int k = 0; k < RACE_LANES; k++)
        if (k != i && s->lane_id[k] && s->lane_frames[k] >= 0 &&
            (s->lane_frames[k] < s->lane_frames[i] ||
             (s->lane_frames[k] == s->lane_frames[i] && k < i)))
          place++;
      L->place = place;
    }
    if (live && L->pose && L->pose->valid && L->pose->progress > leader) leader = L->pose->progress;
  }
  float target = 39;
  if (live && leader > -1e8f) {
    target = view_track_x(leader) - 170;
    if (target < 39) target = 39;
    if (target > 356) target = 356;
  }
  g_cam += (target - g_cam) * 0.08f;
  v.cam_x = g_cam;
  view_race(r, g_out_w, g_out_h, &v);

  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, g_click, g_click_x, g_click_y);
  float W = ui_width(), H = ui_height();
  float wu = (float)g_out_w / 320.0f / ui_scale(); // UI units per world unit
  // the picked horse, and the one under the mouse
  int sel = g_sel ? -1 : -2;
  for (int i = 0; i < ne && g_sel; i++)
    if (e[i].id == g_sel_id && e[i].h == g_sel_h) sel = i;
  if (sel == -1) g_sel = false; // it left
  int hover = -1;
  float band_t[RACE_LANES], band_b[RACE_LANES];
  for (int i = 0; i < ne; i++) {
    view_lane_band(i, ne, &band_t[i], &band_b[i]);
    band_t[i] *= wu;
    band_b[i] *= wu;
    if (ui_hover(0, band_t[i], W, band_b[i] - band_t[i])) hover = i;
  }
  // not through the panel (drawn over the lanes' left ends)
  if (g_mouse_x >= g_panel_x0 && g_mouse_x < g_panel_x1 && g_mouse_y >= g_panel_y0 && g_mouse_y < g_panel_y1)
    hover = -1;
  if (hover >= 0 && hover != sel) ui_rect(0, band_t[hover], W, band_b[hover] - band_t[hover], (Rgba){255, 255, 255, 60});
  if (sel >= 0) ui_frame(1, band_t[sel], W - 2, band_b[sel] - band_t[sel], 2, rgb(255, 200, 40));

  if (lobby) { // the line-up
    const char *t = "THE LINE-UP";
    ui_rect(W / 2 - 150, 4, 300, 36, C_PAPER);
    ui_text((W - ui_text_w(14, t)) / 2, 8, 14, C_INK, "%s", t);
    char sub[96];
    int placing = 0;
    for (int i = 0; i < s->n; i++) placing += s->p[i].racer && s->p[i].placing;
    if (!ne) snprintf(sub, sizeof sub, "No horses on a start line yet");
    else if (placing) snprintf(sub, sizeof sub, "%d horse%s so far, more coming out", ne, ne == 1 ? "" : "s");
    else snprintf(sub, sizeof sub, "%d horse%s. Click one to inspect it.", ne, ne == 1 ? "" : "s");
    ui_text((W - ui_text_w(8, sub)) / 2, 27, 8, C_DIM, "%s", sub);
    if (ui_button(W - 128, 8, 120, 16, "Back to my game", false, true)) g_lineup = false;
    if (g_mode == MODE_HOST) {
      int ready = 0;
      for (int i = 0; i < s->n; i++) ready += s->p[i].racer && s->p[i].ready;
      if (ui_button(W - 128, H - 26, 120, 18, "Start race", false, ready > 0)) g_start_request = true;
    }
  }
  // the host can end the race at any time (top right, clear of the lanes' name tags)
  bool end_btn = s->phase == PH_RACING && g_mode == MODE_HOST;
  if (end_btn && ui_button(W - 96, 8, 88, 16, "End race", false, true)) {
    g_end_request = true;
    hmp_log("mp: the host ended race %u", s->race_id);
  }
  // anyone can go back to their own game during a race or its results (Escape too)
  if (!lobby && ui_button(W - 128 - (end_btn ? 96 : 0), 8, 120, 16, "Back to my game", false, true)) {
    g_hide_race = s->race_id;
    hmp_log("mp: left the view of race %u", s->race_id);
  }
  int64_t to_start = s->start_at - host_now();
  if (s->phase == PH_COUNTDOWN || (s->phase == PH_RACING && to_start > -1000)) {
    char t[16];
    if (to_start > 0) snprintf(t, sizeof t, "%d", (int)((to_start + 999) / 1000));
    else snprintf(t, sizeof t, "GO!");
    float size = 40;
    ui_text((W - ui_text_w(size, t)) / 2, 50, size, rgb(255, 255, 255), "%s", t);
  }
  if (s->phase == PH_RESULTS) {
    int used = ne;
    float bw = 320, bh = 40 + 14.0f * (float)(used > 4 ? used : 4) + 40, bx = (W - bw) / 2;
    float by = used > 4 ? 60 : 110;
    ui_rect(bx, by, bw, bh, C_PAPER);
    ui_frame(bx, by, bw, bh, 1, C_DIM);
    ui_text(bx + 10, by + 8, 14, C_INK, "Race %u results", s->race_id);
    float y = by + 32;
    for (int place = 1; place <= RACE_LANES; place++)
      for (int i = 0; i < RACE_LANES; i++) {
        if (!s->lane_id[i] || s->lane_place[i] != place) continue;
        char t[32], nm[40];
        horse_name(nm, sizeof nm, s->lane_id[i], s->lane_horse[i], true);
        if (s->lane_frames[i] >= 0) snprintf(t, sizeof t, "%.2fs", s->lane_frames[i] / 60.0);
        else snprintf(t, sizeof t, "did not finish");
        Rgba c = s->lane_id[i] == g_me.id ? C_BLUE : C_INK;
        ui_text(bx + 10, y, 8, c, "%d.", place);
        ui_text(bx + 30, y, 8, c, "%s", nm);
        ui_text(bx + bw - 10 - ui_text_w(8, t), y, 8, c, "%s", t);
        y += 14;
      }
    y += 4;
    uint32_t wid = 0;
    int wh = 0;
    for (int i = 0; i < RACE_LANES; i++)
      if (s->lane_id[i] && s->lane_place[i] == 1) {
        wid = s->lane_id[i];
        wh = s->lane_horse[i];
      }
    bool my_bet_won = g_last_stake > 0 && g_last_bet_on == wid && g_last_bet_horse == wh;
    if (s->pool_to_owner && wid == g_me.id) {
      ui_text(bx + 10, y, 8, C_GREEN, "Nobody backed your winner: you take the $%d pool!", s->pool);
    } else if (my_bet_won && g_last_payout > g_last_stake) {
      ui_text(bx + 10, y, 8, C_GREEN, "Your bet won $%d from a $%d pool!", g_last_payout, s->pool);
    } else if (my_bet_won) {
      ui_text(bx + 10, y, 8, C_GREEN, "Your horse won! Nobody bet against you: $%d.", g_last_payout);
    } else if (g_last_stake > 0) {
      ui_text(bx + 10, y, 8, C_RED, "You lost your $%d bet.", g_last_stake);
      if (s->pool_to_owner) {
        y += 12;
        ui_text(bx + 10, y, 8, C_DIM, "Nobody backed the winner: its owner took the pool.");
      }
    } else if (s->pool_to_owner) {
      ui_text(bx + 10, y, 8, C_DIM, "Nobody backed the winner: its owner took the $%d pool.", s->pool);
    } else {
      ui_text(bx + 10, y, 8, C_DIM, "Betting pool: $%d", s->pool);
    }
  }
  if (sel >= 0) draw_card(r, &e[sel], sel);
  // a click on a lane picks its horse (again: puts the card away)
  if (hover >= 0 && ui_area(0, band_t[hover], W, band_b[hover] - band_t[hover])) {
    if (sel == hover) {
      g_sel = false;
    } else {
      g_sel = true;
      g_sel_id = e[hover].id;
      g_sel_h = e[hover].h;
    }
  }
  ui_end();
  race_draw_cursor(r);
}

// ---------------------------------------------------------------- trades

static float separator(float x, float y, float w);
static uint32_t g_trade_seen[16]; // trades already applied or noted (done or called off)
static int g_trade_seen_n;
static float g_trade_x0, g_trade_y0, g_trade_x1, g_trade_y1; // the trade box, output px
static float g_board_x0, g_board_y0, g_board_x1, g_board_y1; // the Records box, output px
static int64_t g_trade_note_ms;
static char g_trade_note[160];

static bool trade_seen(uint32_t id) {
  for (int i = 0; i < 16; i++)
    if (g_trade_seen[i] == id) return true;
  return false;
}

static void trade_mark(uint32_t id) { g_trade_seen[g_trade_seen_n++ % 16] = id; }

// My trade: asked, open, or just done or called off.
static const Trade *my_trade(void) {
  const Trade *best = NULL;
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    if (t->status == TR_FREE || (t->a != g_me.id && t->b != g_me.id)) continue;
    if (t->status == TR_ASKED || t->status == TR_OPEN) return t;
    if (!best) best = t;
  }
  return best;
}

static void trade_start(uint32_t with) {
  if (with == g_me.id || !player(with)) return;
  g_me.trade_with = with;
  g_me.trade_req++;
  g_me.trade_no = 0;
  g_me.trade_ok = 0;
  memset(&g_me.offer, 0, sizeof g_me.offer);
  hmp_log("mp: asking %.16s to trade", player(with)->name);
}

static void trade_stop(void) {
  g_me.trade_with = 0;
  g_me.trade_ok = 0;
  memset(&g_me.offer, 0, sizeof g_me.offer);
}

static void trade_say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void trade_say(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_trade_note, sizeof g_trade_note, fmt, ap);
  va_end(ap);
  g_trade_note_ms = now_ms();
  hmp_log("mp: %s", g_trade_note);
}

// ---- what is in the trucks

// My trailer (read every quarter second), and the trailers of the others, which they
// send while they trade (PK_CARGO).
static CargoAnimal g_my_cargo[CARGO_MAX];
static int g_my_ncargo;
typedef struct {
  uint32_t id;
  int n;
  CargoAnimal a[CARGO_MAX];
} PlayerCargo;
static PlayerCargo g_cargo[MP_MAX];

static const CargoAnimal *cargo_of(uint32_t who, uint32_t key) {
  if (!key) return NULL;
  if (who == g_me.id) {
    for (int i = 0; i < g_my_ncargo; i++)
      if (g_my_cargo[i].key == key) return &g_my_cargo[i];
    return NULL;
  }
  for (int k = 0; k < MP_MAX; k++)
    if (g_cargo[k].id == who)
      for (int i = 0; i < g_cargo[k].n; i++)
        if (g_cargo[k].a[i].key == key) return &g_cargo[k].a[i];
  return NULL;
}

static void on_cargo(uint32_t from, const uint8_t *body, int len) {
  if (len < 4 || body[0] > CARGO_MAX || len != 4 + body[0] * (int)sizeof(CargoAnimal)) return;
  PlayerCargo *pc = NULL;
  for (int k = 0; k < MP_MAX && !pc; k++)
    if (g_cargo[k].id == from) pc = &g_cargo[k];
  for (int k = 0; k < MP_MAX && !pc; k++)
    if (!g_cargo[k].id || !player(g_cargo[k].id)) pc = &g_cargo[k];
  if (!pc) return;
  pc->id = from;
  pc->n = body[0];
  memcpy(pc->a, body + 4, (size_t)pc->n * sizeof(CargoAnimal));
  for (int i = 0; i < pc->n; i++) {
    pc->a[i].name[sizeof pc->a[i].name - 1] = 0;
    pc->a[i].kind[sizeof pc->a[i].kind - 1] = 0;
  }
}

// Everyone else (through the host), or one player.
static void send_all(int type, const void *body, size_t len) {
  if (g_mode == MODE_CLIENT) {
    send_pk(&g_host_addr, type, body, len);
  } else {
    for (int i = 0; i < MP_MAX; i++)
      if (g_slot[i].used && !g_slot[i].local) send_pk(&g_slot[i].addr, type, body, len);
  }
}

static void send_to(uint32_t id, int type, const void *body, size_t len) {
  if (g_mode == MODE_CLIENT) {
    send_pk(&g_host_addr, type, body, len);
  } else {
    Slot *s = slot_by_id(id);
    if (s && !s->local) send_pk(&s->addr, type, body, len);
  }
}

static bool in_trade(void) {
  const Trade *t = my_trade();
  return g_me.trade_with || (t && (t->status == TR_ASKED || t->status == TR_OPEN));
}

// Every quarter second: what is in my trailer, sent to the others while I trade.
static void cargo_tick(void) {
  if (g_frame_n % 15) return;
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
  for (int k = 0; k < OFFER_ANIMALS; k++) // an animal I offered has left the trailer
    if (g_me.offer.animal[k] && !cargo_of(g_me.id, g_me.offer.animal[k])) g_me.offer.animal[k] = 0;
  if (!in_trade()) return;
  uint8_t buf[4 + sizeof g_my_cargo] = {(uint8_t)g_my_ncargo};
  memcpy(buf + 4, g_my_cargo, (size_t)g_my_ncargo * sizeof(CargoAnimal));
  send_all(PK_CARGO, buf, 4 + (size_t)g_my_ncargo * sizeof(CargoAnimal));
}

// ---- animals on their way

typedef struct __attribute__((packed)) {
  uint32_t to, trade;
  uint8_t idx; // which of the trade's animals
  uint8_t ok;  // PK_GOT: 1 it is in their trailer, 0 their game could not make it
  uint16_t len; // PK_ANIMAL: the packed animal follows
} AnimalHdr;

#define PARCEL_CAP 4096
typedef struct {
  bool used;
  uint32_t to, trade;
  uint8_t idx;
  char name[16];
  int len;
  uint8_t data[PARCEL_CAP];
  int64_t first_ms, last_ms;
} Parcel;
#define OUT_MAX 16 // two trades of four animals each, and loans going back, at once
static Parcel g_out[OUT_MAX]; // animals I gave, until the other game has them
static struct {
  uint32_t trade, from;
} g_expect[8]; // trades whose animals I may receive
static int g_expect_n;
static uint32_t g_got[32]; // trade * 8 + idx of animals I received
static int g_got_n;
static bool g_deaf; // test (mp deaf 1): ignore animals sent to me

static void parcel_send(Parcel *p) {
  static uint8_t buf[sizeof(AnimalHdr) + PARCEL_CAP];
  AnimalHdr h = {p->to, p->trade, p->idx, 0, (uint16_t)p->len};
  memcpy(buf, &h, sizeof h);
  memcpy(buf + sizeof h, p->data, (size_t)p->len);
  send_to(p->to, PK_ANIMAL, buf, sizeof h + (size_t)p->len);
  p->last_ms = now_ms();
}

// An animal that could not be delivered goes back into my trailer.
static void parcel_back(Parcel *p, const char *why) {
  const Info *o = player(p->to);
  char nm[16];
  if (cargo_unpack(p->data, p->len, nm))
    trade_say("%s %s, so %s is back in your trailer", o ? o->name : "They", why, p->name);
  else
    trade_say("%s %s, and %s could not be put back!", o ? o->name : "They", why, p->name);
  p->used = false;
}

// ---- loans: an animal lent, not given (a stud for breeding, say). The lender keeps a
// copy of it as it left. The borrower can give it back (Records box) or the lender ask
// for it; when the borrower is not around, the lender can take the copy back instead.
// Both sides keep their loans in HMP_HOME/loans.dat. Players go by name (their ids
// change every session). A returned animal travels as a parcel with idx | 0x80.
#define LOAN_MAX 8
#define RETURN_BIT 0x80
typedef struct {
  bool used;
  bool mine;            // I lent it out (else I borrowed it)
  char other[NAME_LEN]; // the borrower or the lender
  char name[16];        // the animal
  uint32_t trade;
  uint8_t idx;
  bool sending;         // borrower: on its way back
  int64_t since;        // when it was lent (time())
  int len;              // lender: the animal as it left, to take back
  uint8_t data[PARCEL_CAP];
} Loan;
static Loan g_loan[LOAN_MAX];

static void loans_path(char *out, size_t n) { snprintf(out, n, "%s/loans.dat", hmp_home()); }

static void loans_save(void) {
  char path[1024], tmp[1040];
  loans_path(path, sizeof path);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return;
  uint32_t magic = 0x314e4c48u, n = LOAN_MAX, sz = sizeof(Loan); // "HLN1"
  fwrite(&magic, 4, 1, f);
  fwrite(&n, 4, 1, f);
  fwrite(&sz, 4, 1, f);
  fwrite(g_loan, sizeof g_loan, 1, f);
  if (fclose(f) == 0) rename(tmp, path);
}

static void loans_load(void) {
  char path[1024];
  loans_path(path, sizeof path);
  FILE *f = fopen(path, "rb");
  if (!f) return;
  uint32_t magic = 0, n = 0, sz = 0;
  if (fread(&magic, 4, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && fread(&sz, 4, 1, f) == 1 &&
      magic == 0x314e4c48u && n == LOAN_MAX && sz == sizeof(Loan) && fread(g_loan, sizeof g_loan, 1, f) == 1) {
    for (int i = 0; i < LOAN_MAX; i++) g_loan[i].sending = false;
  } else {
    memset(g_loan, 0, sizeof g_loan);
  }
  fclose(f);
}

static Loan *loan_new(void) {
  for (int i = 0; i < LOAN_MAX; i++)
    if (!g_loan[i].used) {
      memset(&g_loan[i], 0, sizeof g_loan[i]);
      g_loan[i].used = true;
      g_loan[i].since = (int64_t)time(NULL);
      return &g_loan[i];
    }
  return NULL;
}

static Loan *loan_find(bool mine, const char *other, uint32_t trade, int idx) {
  for (int i = 0; i < LOAN_MAX; i++) {
    Loan *l = &g_loan[i];
    if (l->used && l->mine == mine && l->trade == trade && l->idx == idx && (!other || !strcmp(l->other, other)))
      return l;
  }
  return NULL;
}

static const Info *player_named(const char *name) {
  for (int i = 0; i < g_st.n; i++)
    if (!strcmp(g_st.p[i].name, name) && g_st.p[i].id != g_me.id) return &g_st.p[i];
  return NULL;
}

// Borrower: send it back (it must be in my trailer).
static void loan_give_back(Loan *l) {
  const Info *o = player_named(l->other);
  if (!o) {
    trade_say("%s is not here: %s goes back when they are", l->other, l->name);
    return;
  }
  CargoAnimal c[CARGO_MAX];
  int n = cargo_list(c, CARGO_MAX), k = -1;
  for (int i = 0; i < n && k < 0; i++)
    if (!strcmp(c[i].name, l->name)) k = i;
  if (k < 0) {
    trade_say("Put %s in your truck's trailer to give it back to %s", l->name, l->other);
    return;
  }
  Parcel *p = NULL;
  for (int j = 0; j < OUT_MAX && !p; j++)
    if (!g_out[j].used) p = &g_out[j];
  int len = p ? cargo_pack(c[k].key, p->data, PARCEL_CAP) : -1;
  if (len <= 0 || !cargo_remove(c[k].key)) {
    trade_say("%s could not be packed to go back", l->name);
    return;
  }
  p->used = true;
  p->to = o->id;
  p->trade = l->trade;
  p->idx = (uint8_t)(l->idx | RETURN_BIT);
  p->len = len;
  snprintf(p->name, sizeof p->name, "%s", l->name);
  p->first_ms = now_ms();
  parcel_send(p);
  l->sending = true;
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
  trade_say("Giving %s back to %s...", l->name, l->other);
}

// Lender: ask for it back, or (borrower gone) take my copy back.
static void loan_call_back(Loan *l) {
  const Info *o = player_named(l->other);
  if (o) {
    uint8_t b[9];
    memcpy(b, &o->id, 4);
    memcpy(b + 4, &l->trade, 4);
    b[8] = l->idx;
    send_to(o->id, PK_LOAN, b, sizeof b);
    trade_say("Asked %s to give %s back", l->other, l->name);
    return;
  }
  char nm[16];
  if (!cargo_unpack(l->data, l->len, nm)) {
    trade_say("%s could not be made again in your game", l->name);
    return;
  }
  trade_say("%s is back in your trailer (%s keeps theirs: they are not here to give it back)", nm, l->other);
  l->used = false;
  loans_save();
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
}

static void on_loan_call(const Hdr *h, const uint8_t *body, int len) {
  if (len != 9) return;
  uint32_t trade;
  memcpy(&trade, body + 4, 4);
  const Info *o = player(h->from);
  Loan *l = o ? loan_find(false, o->name, trade, body[8]) : NULL;
  if (!l || l->sending) return;
  trade_say("%s asks for %s back", o->name, l->name);
  loan_give_back(l);
}

static void parcels_tick(void) {
  int64_t now = now_ms();
  for (int i = 0; i < OUT_MAX; i++) {
    Parcel *p = &g_out[i];
    if (!p->used) continue;
    if (now - p->first_ms > 60000) {
      parcel_back(p, "did not get the animal in a minute");
      for (int k = 0; k < LOAN_MAX && (p->idx & RETURN_BIT); k++)
        if (g_loan[k].used && !g_loan[k].mine && g_loan[k].trade == p->trade) g_loan[k].sending = false;
    }
    else if (now - p->last_ms > 700) parcel_send(p);
  }
}

static void on_animal(const Hdr *h, const uint8_t *body, int len) {
  AnimalHdr a;
  if (len < (int)sizeof a) return;
  memcpy(&a, body, sizeof a);
  if ((int)sizeof a + a.len != len || a.to != g_me.id || g_deaf || (a.idx & ~RETURN_BIT) >= OFFER_ANIMALS) return;
  bool expected = false;
  const Info *sender = player(h->from);
  Loan *back = NULL; // a loan of mine coming back
  if (a.idx & RETURN_BIT) {
    back = sender ? loan_find(true, sender->name, a.trade, a.idx & 7) : NULL;
    expected = back != NULL;
  }
  for (int k = 0; k < 8 && !(a.idx & RETURN_BIT); k++)
    if (g_expect[k].trade == a.trade && g_expect[k].from == h->from) expected = true;
  if (!expected) { // not from a trade I made with them (or not yet seen done)
    if (a.idx & RETURN_BIT) { // a loan that is over: I have it back (1), or I took my copy back (2)
      bool had = false;
      for (int k = 0; k < 32; k++) had |= g_got[k] == ((a.trade * 8u + (a.idx & 7)) ^ 0x80000000u);
      AnimalHdr got = {h->from, a.trade, a.idx, had ? 1 : 2, 0};
      send_to(h->from, PK_GOT, &got, sizeof got);
    }
    return;
  }
  uint32_t tag = (a.trade * 8u + (a.idx & 7)) ^ (a.idx & RETURN_BIT ? 0x80000000u : 0);
  bool have = false;
  for (int k = 0; k < 32; k++)
    if (g_got[k] == tag) have = true;
  uint8_t ok = 1;
  if (!have) {
    char nm[16];
    const Info *o = player(h->from);
    ok = cargo_unpack(body + sizeof a, a.len, nm);
    if (ok) {
      g_got[g_got_n++ % 32] = tag;
      if (back) {
        back->used = false;
        loans_save();
        trade_say("%s is back from %s", nm, o ? o->name : "them");
      } else {
        trade_say("%s from %s is in your trailer now", nm, o ? o->name : "them");
      }
      g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
    } else {
      trade_say("An animal from %s could not be made in your game; it goes back to them", o ? o->name : "them");
    }
  }
  AnimalHdr got = {h->from, a.trade, a.idx, ok, 0};
  send_to(h->from, PK_GOT, &got, sizeof got);
}

static void on_got(const Hdr *h, const uint8_t *body, int len) {
  AnimalHdr a;
  if (len != (int)sizeof a) return;
  memcpy(&a, body, sizeof a);
  if (a.to != g_me.id) return;
  for (int i = 0; i < OUT_MAX; i++) {
    Parcel *p = &g_out[i];
    if (!p->used || p->to != h->from || p->trade != a.trade || p->idx != a.idx) continue;
    if (a.ok) {
      hmp_log("mp: %s arrived", p->name);
      p->used = false;
      if (p->idx & RETURN_BIT) {
        const Info *o = player(h->from);
        Loan *l = o ? loan_find(false, o->name, p->trade, p->idx & 7) : NULL;
        if (l) {
          l->used = false;
          loans_save();
        }
        if (a.ok == 2) trade_say("%s had taken %s back already: the loan is over", o ? o->name : "They", p->name);
        else trade_say("%s is back with %s", p->name, o ? o->name : "them");
      }
    } else {
      parcel_back(p, "could not take the animal");
      if (p->idx & RETURN_BIT)
        for (int k = 0; k < LOAN_MAX; k++)
          if (g_loan[k].used && !g_loan[k].mine && g_loan[k].trade == p->trade) g_loan[k].sending = false;
    }
  }
}

// ---- offers

static const char *k_item_label[ITEMS] = {"Lassos", "Shovels", "Shots", "Fences", "Balloon"};

// "$60, 3 lassos and Jackie", "nothing"
static void offer_text(char *out, size_t n, const Offer *o, uint32_t giver) {
  const char *part[2 + ITEMS + OFFER_ANIMALS];
  char buf[2 + ITEMS + OFFER_ANIMALS][40];
  int np = 0;
  if (o->cash) snprintf(buf[np], sizeof buf[np], "$%d", o->cash), np++;
  for (int i = 0; i < ITEMS; i++)
    if (o->item[i]) snprintf(buf[np], sizeof buf[np], "%d %s", o->item[i], cargo_item_name(i, o->item[i])), np++;
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!o->animal[k]) continue;
    const CargoAnimal *c = cargo_of(giver, o->animal[k]);
    snprintf(buf[np], sizeof buf[np], "%s%s", c ? c->name : "an animal", o->lend & (1u << k) ? " (lent)" : "");
    np++;
  }
  for (int i = 0; i < np; i++) part[i] = buf[i];
  out[0] = 0;
  if (!np) snprintf(out, n, "nothing");
  for (int i = 0; i < np; i++)
    snprintf(out + strlen(out), n - strlen(out), "%s%s", i == 0 ? "" : i == np - 1 ? " and " : ", ", part[i]);
}

// Trade history: every trade I made, in HMP_HOME/trades.txt (one line each); the
// last few are shown in the Records box.
#define HIST_N 6
static char g_hist[HIST_N][200];
static int g_nhist;

static void hist_path(char *out, size_t n) { snprintf(out, n, "%s/trades.txt", hmp_home()); }

static void hist_keep(const char *line) {
  if (g_nhist == HIST_N) {
    memmove(g_hist[0], g_hist[1], sizeof g_hist[0] * (HIST_N - 1));
    g_nhist--;
  }
  snprintf(g_hist[g_nhist++], sizeof g_hist[0], "%s", line);
}

static void hist_load(void) {
  char path[1024], line[256];
  hist_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (line[0]) hist_keep(line);
  }
  fclose(f);
}

static void hist_add(const char *with, const char *gave, const char *got) {
  char when[32], line[256];
  time_t now = time(NULL);
  strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&now));
  snprintf(line, sizeof line, "%s  %.16s: gave %s, got %s", when, with, gave, got);
  hist_keep(line);
  char path[1024];
  hist_path(path, sizeof path);
  FILE *f = fopen(path, "a");
  if (f) {
    fprintf(f, "%s\n", line);
    fclose(f);
  }
}

// Each frame: apply a trade the host has marked done, once.
static void trade_update(void) {
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    bool mine_a = t->a == g_me.id, mine_b = t->b == g_me.id;
    if (!(mine_a || mine_b) || trade_seen(t->id)) continue;
    uint32_t other_id = mine_a ? t->b : t->a;
    const Info *other = player(other_id);
    const char *on = other ? other->name : "them";
    if (t->status == TR_DONE) {
      trade_mark(t->id);
      Offer give = mine_a ? t->oa : t->ob, get = mine_a ? t->ob : t->oa;
      char g1[160], g2[160];
      offer_text(g1, sizeof g1, &give, g_me.id); // names first: mine leave the trailer
      offer_text(g2, sizeof g2, &get, other_id);
      int m = money_get();
      bool ok = true;
      if (give.cash || get.cash) ok &= m >= 0 && money_set(m - give.cash + get.cash < 0 ? 0 : m - give.cash + get.cash);
      for (int k = 0; k < ITEMS; k++)
        if (give.item[k] || get.item[k]) ok &= cargo_item_add(k, get.item[k] - give.item[k]);
      g_expect[g_expect_n++ % 8].trade = t->id; // their animals may come now
      g_expect[(g_expect_n - 1) % 8].from = other_id;
      int missing = 0;
      for (int k = 0; k < OFFER_ANIMALS; k++) {
        if (!give.animal[k]) continue;
        Parcel *p = NULL;
        for (int j = 0; j < OUT_MAX && !p; j++)
          if (!g_out[j].used) p = &g_out[j];
        const CargoAnimal *c = cargo_of(g_me.id, give.animal[k]);
        int len = p ? cargo_pack(give.animal[k], p->data, PARCEL_CAP) : -1;
        if (len <= 0 || !c || !cargo_remove(give.animal[k])) {
          missing++;
          continue;
        }
        p->used = true;
        p->to = other_id;
        p->trade = t->id;
        p->idx = (uint8_t)k;
        p->len = len;
        snprintf(p->name, sizeof p->name, "%s", c->name);
        p->first_ms = now_ms();
        if (give.lend & (1u << k)) { // lent: keep a copy, to take back if need be
          Loan *l = loan_new();
          if (l) {
            l->mine = true;
            snprintf(l->other, sizeof l->other, "%s", on);
            snprintf(l->name, sizeof l->name, "%s", c->name);
            l->trade = t->id;
            l->idx = (uint8_t)k;
            l->len = len;
            memcpy(l->data, p->data, (size_t)len);
          }
        }
        parcel_send(p);
      }
      for (int k = 0; k < OFFER_ANIMALS; k++) { // borrowed: theirs to have back
        if (!get.animal[k] || !(get.lend & (1u << k))) continue;
        const CargoAnimal *c = cargo_of(other_id, get.animal[k]);
        Loan *l = loan_new();
        if (!l) continue;
        l->mine = false;
        snprintf(l->other, sizeof l->other, "%s", on);
        snprintf(l->name, sizeof l->name, "%s", c ? c->name : "?");
        l->trade = t->id;
        l->idx = (uint8_t)k;
      }
      loans_save();
      bool animals_in = false;
      for (int k = 0; k < OFFER_ANIMALS; k++) animals_in |= get.animal[k] != 0;
      hist_add(on, g1, g2);
      trade_say("Traded with %.16s: gave %s, got %s%s%s", on, g1, g2,
                animals_in ? " (animals on their way)" : "",
                !ok ? " (could not change your game!)" : missing ? " (an animal was no longer in your trailer)" : "");
      g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
      trade_stop();
    } else if (t->status == TR_OFF) {
      trade_mark(t->id);
      if (g_me.trade_with == other_id && (!mine_a || g_me.trade_req == t->req)) {
        trade_say("The trade with %.16s is off", on);
        trade_stop();
      }
      if (g_me.trade_no == other_id) g_me.trade_no = 0;
    }
  }
}

static void offer_row(float x, float y, const char *what, int have, bool mine, int *v, int step, int big) {
  ui_text(x, y + 3, 8, C_INK, "%s", what);
  if (!mine) {
    ui_text(x + 70, y + 3, 8, *v ? C_INK : C_DIM, what[0] == 'C' ? "$%d" : "%d", *v);
    return;
  }
  if (ui_button(x + 52, y, 16, 14, "-", false, *v > 0)) *v = *v - step < 0 ? 0 : *v - step;
  ui_text(x + 72, y + 3, 8, C_INK, what[0] == 'C' ? "$%d" : "%d", *v);
  if (ui_button(x + 112, y, 16, 14, "+", false, *v + step <= have)) *v += step;
  if (big && ui_button(x + 130, y, 28, 14, "+100", false, *v + big <= have)) *v += big;
  if (!big) ui_text(x + 134, y + 3, 8, C_DIM, "of %d", have);
  if (*v > have && have >= 0) *v = have;
}

// My offer: cash, the tools I have, and animals from my trailer. Returns the y below.
static float my_offer_rows(float x, float y, Offer *my, char *tip, size_t tn) {
  int cash = my->cash;
  offer_row(x, y, "Cash", g_me.money, true, &cash, 10, 100);
  my->cash = cash;
  y += 17;
  for (int i = 0; i < ITEMS; i++) {
    int have = g_me.items[i] > 0 ? g_me.items[i] : 0, v = my->item[i];
    if (!have && !v) continue;
    offer_row(x, y, k_item_label[i], have, true, &v, 1, 0);
    my->item[i] = (int16_t)v;
    y += 17;
  }
  y += 2;
  ui_text(x, y, 8, C_DIM, g_my_ncargo ? "FROM YOUR TRAILER" : "Your trailer is empty");
  y += 12;
  int picked = 0;
  for (int k = 0; k < OFFER_ANIMALS; k++) picked += my->animal[k] != 0;
  for (int i = 0; i < g_my_ncargo; i++) {
    const CargoAnimal *c = &g_my_cargo[i];
    int slot = -1;
    for (int k = 0; k < OFFER_ANIMALS; k++)
      if (my->animal[k] == c->key) slot = k;
    float bx = x + (float)(i % 2) * 94, by = y + (float)(i / 2) * 16;
    char lab[24];
    snprintf(lab, sizeof lab, "%.12s", c->name);
    if (ui_button(bx, by, 90, 14, lab, slot >= 0, slot >= 0 || picked < OFFER_ANIMALS)) {
      if (slot >= 0) {
        my->animal[slot] = 0;
      } else {
        for (int k = 0; k < OFFER_ANIMALS; k++)
          if (!my->animal[k]) {
            my->animal[k] = c->key;
            break;
          }
      }
    }
    if (ui_hover(bx, by, 90, 14))
      snprintf(tip, tn, "%s: %s, %d of %d days", c->name, c->kind[0] ? c->kind : "animal", c->age, c->max_age);
  }
  y += (float)((g_my_ncargo + 1) / 2) * 16;
  // each animal picked: given (the default) or only lent
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!my->animal[k]) continue;
    const CargoAnimal *c = cargo_of(g_me.id, my->animal[k]);
    bool lend = my->lend & (1u << k);
    ui_text(x, y + 3, 8, C_DIM, "%.12s:", c ? c->name : "?");
    if (ui_button(x + 96, y, 40, 13, "give", !lend, true)) my->lend &= (uint8_t)~(1u << k);
    if (ui_button(x + 140, y, 40, 13, "lend", lend, true)) my->lend |= (uint8_t)(1u << k);
    if (ui_hover(x + 140, y, 40, 13))
      snprintf(tip, tn, "Lend: it comes back when they give it back or you ask");
    y += 15;
  }
  return y;
}

// What they give, as text. Returns the y below.
static float their_offer_rows(float x, float y, const Offer *o, uint32_t them) {
  ui_text(x, y + 3, 8, o->cash ? C_INK : C_DIM, "Cash");
  ui_text(x + 70, y + 3, 8, o->cash ? C_INK : C_DIM, "$%d", o->cash);
  y += 17;
  bool any = false;
  for (int i = 0; i < ITEMS; i++) {
    if (!o->item[i]) continue;
    ui_text(x, y + 3, 8, C_INK, "%s", k_item_label[i]);
    ui_text(x + 70, y + 3, 8, C_INK, "%d", o->item[i]);
    y += 14;
    any = true;
  }
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!o->animal[k]) continue;
    const CargoAnimal *c = cargo_of(them, o->animal[k]);
    if (c) {
      float w = ui_text(x, y + 3, 8, C_BLUE, "%.15s", c->name);
      if (o->lend & (1u << k)) ui_text(x + w + 4, y + 3, 8, C_GREEN, "lent to you, %d of %d days", c->age, c->max_age);
      else ui_text(x + w + 4, y + 3, 8, C_DIM, "%s, %d of %d days", c->kind[0] ? c->kind : "animal", c->age, c->max_age);
    } else {
      ui_text(x, y + 3, 8, C_BLUE, "an animal");
    }
    y += 14;
    any = true;
  }
  if (!any) {
    ui_text(x, y + 3, 8, C_DIM, "nothing else yet");
    y += 14;
  }
  return y;
}

// The trade box in the middle of the screen: a request, the two offers, Accept.
static void draw_trade(SDL_Renderer *r, bool click) {
  g_trade_x0 = g_trade_y0 = g_trade_x1 = g_trade_y1 = 0;
  const Trade *t = my_trade();
  bool noting = g_trade_note[0] && now_ms() - g_trade_note_ms < 8000;
  if (!t && !noting && !g_me.trade_with) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, click, g_click_x, g_click_y);
  float W = ui_width(), bw = 400, x0 = (W - bw) / 2, y0 = 30, pad = 10, x = x0 + pad, y = y0 + pad;
  static float last_h = 60;
  ui_rect(x0, y0, bw, last_h, C_PAPER);
  ui_frame(x0, y0, bw, last_h, 1, rgb(160, 150, 130));
  bool a = t && t->a == g_me.id;
  const Info *o = t ? player(a ? t->b : t->a) : player(g_me.trade_with);
  const char *on = o ? o->name : "?";
  if (!t || t->status == TR_DONE || t->status == TR_OFF) {
    if (g_me.trade_with && !t) { // asked, the host has not seen it yet
      ui_text(x, y, 10, C_INK, "Asking %.16s to trade...", on);
      y += 18;
      if (ui_button(x, y, 60, 14, "Cancel", false, true)) trade_stop();
      y += 18;
    } else {
      // the note can be long: two lines
      char l1[80], l2[96];
      snprintf(l1, sizeof l1, "%s", g_trade_note);
      l2[0] = 0;
      if (strlen(g_trade_note) > 70) {
        int cut = 70;
        while (cut > 30 && g_trade_note[cut] != ' ') cut--;
        snprintf(l1, sizeof l1, "%.*s", cut, g_trade_note);
        snprintf(l2, sizeof l2, "%s", g_trade_note + cut + 1);
      }
      ui_text(x, y, 8, C_INK, "%s", l1);
      y += 12;
      if (l2[0]) ui_text(x, y, 8, C_INK, "%s", l2), y += 12;
      y += 2;
      if (ui_button(x, y, 40, 14, "OK", false, true)) g_trade_note[0] = 0;
      y += 18;
    }
  } else if (t->status == TR_ASKED && a) {
    ui_text(x, y, 10, C_INK, "Asking %.16s to trade...", on);
    y += 16;
    ui_text(x, y, 8, C_DIM, "Waiting for them to answer.");
    y += 14;
    if (ui_button(x, y, 60, 14, "Cancel", false, true)) trade_stop();
    y += 18;
  } else if (t->status == TR_ASKED) {
    ui_text(x, y, 10, C_INK, "%.16s wants to trade with you", on);
    y += 18;
    if (ui_button(x, y, 60, 14, "Trade", true, true)) {
      g_me.trade_with = t->a;
      g_me.trade_ok = 0;
      memset(&g_me.offer, 0, sizeof g_me.offer);
    }
    if (ui_button(x + 66, y, 76, 14, "No thanks", false, true)) g_me.trade_no = t->a;
    y += 18;
  } else { // open: the two offers
    ui_text(x, y, 10, C_BLUE, "Trade with %.16s", on);
    y += 18;
    float cx = x + 200;
    ui_text(x, y, 8, C_DIM, "YOU GIVE");
    ui_text(cx, y, 8, C_DIM, "%.16s GIVES", on);
    y += 14;
    const Offer *mine_seen = a ? &t->oa : &t->ob, *theirs = a ? &t->ob : &t->oa;
    Offer my = g_me.offer;
    char tip[80] = "";
    float ly = my_offer_rows(x, y, &my, tip, sizeof tip);
    float ry = their_offer_rows(cx, y, theirs, a ? t->b : t->a);
    y = ly > ry ? ly : ry;
    ui_text(x, y, 8, C_DIM, "%s", tip[0] ? tip : "");
    if (!tip[0]) ui_text(x, y, 8, C_DIM, "You have $%d", g_me.money);
    y += 12;
    if (memcmp(&my, &g_me.offer, sizeof my)) g_me.offer = my;
    bool synced = !memcmp(mine_seen, &g_me.offer, sizeof g_me.offer);
    uint32_t h = trade_hash(t);
    bool i_ok = g_me.trade_ok == h, they_ok = o && o->trade_ok == h;
    y = separator(x, y, bw - 2 * pad);
    ui_text(x, y, 8, i_ok ? C_GREEN : C_DIM, i_ok ? "You accepted" : "You have not accepted");
    ui_text(cx, y, 8, they_ok ? C_GREEN : C_DIM, they_ok ? "%.16s accepted" : "%.16s has not accepted", on);
    y += 14;
    if (ui_button(x, y, 80, 15, i_ok ? "Accepted" : "Accept", i_ok, synced))
      g_me.trade_ok = i_ok ? 0 : h;
    if (ui_button(x + 86, y, 60, 15, "Cancel", false, true)) trade_stop();
    ui_text(x + 154, y + 4, 8, C_DIM, "%s", !synced ? "sending your offer..." : they_ok && !i_ok ? "Accept to trade" : "");
    y += 20;
    ui_text(x, y, 8, C_DIM, "Accept is for these offers: after any change, accept again.");
    y += 12;
  }
  last_h = y - y0 + 4;
  g_trade_x0 = x0 * ui_scale();
  g_trade_y0 = y0 * ui_scale();
  g_trade_x1 = (x0 + bw) * ui_scale();
  g_trade_y1 = (y0 + last_h) * ui_scale();
  ui_end();
}

// ---------------------------------------------------------------- the map

// What another player is doing, under their name on the map ("" while they drive:
// the map says driving or stopped).
static void doing_of(const Info *p, char *out, size_t n) {
  const State *s = &g_st;
  bool on = s->phase == PH_COUNTDOWN || s->phase == PH_RACING;
  out[0] = 0;
  if (on && lane_any(p->id) >= 0) snprintf(out, n, "racing in race %u", s->race_id);
  else if (p->where == WHERE_MAP) out[0] = 0;
  else if (p->where == WHERE_OLD && p->placing) snprintf(out, n, "putting horses out at the Old track");
  else if (p->where == WHERE_OLD && p->nh) snprintf(out, n, "at the Old track, %d horse%s out", p->nh, p->nh == 1 ? "" : "s");
  else if (p->where == WHERE_OLD) snprintf(out, n, "at the Old track");
  else if (p->where == WHERE_TRACK) snprintf(out, n, "at the race track");
  else snprintf(out, n, "off the map");
  if (on && lane_any(p->id) < 0 && p->bet > 0 && p->bet_on)
    snprintf(out + strlen(out), n - strlen(out), "%s$%d bet on race %u", out[0] ? ", " : "", p->bet, s->race_id);
}

static void map_players(void) {
  static const Rgba k_col[] = {{69, 97, 232, 255}, {200, 40, 60, 255}, {20, 150, 60, 255},
                               {230, 150, 20, 255}, {150, 60, 200, 255}, {20, 160, 170, 255},
                               {120, 90, 60, 255}, {90, 90, 90, 255}};
  map_begin_players();
  for (int i = 0; i < g_st.n; i++) {
    const Info *p = &g_st.p[i];
    if (p->id == g_me.id) continue;
    char d[120];
    doing_of(p, d, sizeof d);
    const char *said = chat_recent(p->id);
    if (said[0]) snprintf(d, sizeof d, "\"%.100s\"", said);
    map_player(p->id, p->name, d, k_col[i % 8]);
  }
}

// Session setup (at the end of the file), for the panel.
static void set_name(const char *name);
static void cfg_save(void);
static bool start_host(int port);
static bool start_join(const char *addr);
static void leave_session(const char *why);
static char g_relay_str[96]; // the relay to meet through, "" none

// ---------------------------------------------------------------- typing

// A line the player types into (the join code, their name, chat). While one has the
// keyboard, keys go to it and not to the game.
typedef struct {
  char s[64];
  int max;      // longest it may get (< sizeof s)
  bool entered; // Return was pressed: the owner reads s and clears this
} Field;
static Field *g_focus;

static void field_draw(float x, float y, float w, Field *f, const char *placeholder) {
  bool on = g_focus == f;
  ui_rect(x, y, w, 14, rgb(255, 255, 255));
  ui_frame(x, y, w, 14, 1, on ? C_BLUE : rgb(160, 150, 130));
  bool caret = on && (g_frame_n / 30) % 2 == 0;
  if (f->s[0]) ui_text(x + 3, y + 3, 8, C_INK, "%s%s", f->s, caret ? "_" : "");
  else ui_text(x + 3, y + 3, 8, C_DIM, "%s", on ? (caret ? "_" : "") : placeholder);
  if (ui_area(x, y, w, 14)) g_focus = f;
}

// US keyboard: the character a key types, 0 none.
static char key_char(uint32_t key, bool shift) {
  if (key >= 'a' && key <= 'z') return (char)(shift ? key - 32 : key);
  static const char plain[] = "1234567890-=[];',./` ", shifted[] = "!@#$%^&*()_+{}:\"<>?~ ";
  const char *p = key < 128 ? strchr(plain, (int)key) : NULL;
  if (!p || !key) return 0;
  return shift ? shifted[p - plain] : *p;
}

// A key while a field has the keyboard. Always taken.
static void field_key(const SDL_KeyboardEvent *k) {
  if (k->type != SDL_EVENT_KEY_DOWN || !g_focus) return;
  Field *f = g_focus;
  size_t n = strlen(f->s);
  if (k->scancode == 42) { // Backspace
    if (n) f->s[n - 1] = 0;
  } else if (k->scancode == 40 || k->scancode == 88) { // Return, keypad Enter
    f->entered = true;
    g_focus = NULL;
  } else if (k->scancode == 41) { // Escape
    g_focus = NULL;
  } else {
    char c = key_char(k->key, (k->mod & 0x3) != 0);
    int max = f->max > 0 && f->max < (int)sizeof f->s ? f->max : (int)sizeof f->s - 1;
    if (c && (int)n < max) {
      f->s[n] = c;
      f->s[n + 1] = 0;
    }
  }
}

// ---------------------------------------------------------------- chat

// One line at a time (PK_CHAT, 96 bytes of text), passed on by the host. The last
// lines show at the bottom of the screen for a while, and over the sender's truck
// on the map. T (or the panel's Say box) starts a line; the panel has quick shouts.
#define CHAT_LINES 6
#define CHAT_LEN 96
typedef struct {
  uint32_t id;
  char who[NAME_LEN + 1];
  char text[CHAT_LEN];
  int64_t ms;
} ChatLine;
static ChatLine g_chat[CHAT_LINES]; // newest first
static Field g_chat_field = {.max = 80};
static const char *k_shouts[] = {"Go go go!", "Nice horse!", "Rematch?", "Ha ha!", "Good race!"};

static void chat_add(uint32_t id, const char *who, const char *text) {
  memmove(&g_chat[1], &g_chat[0], sizeof g_chat[0] * (CHAT_LINES - 1));
  ChatLine *c = &g_chat[0];
  c->id = id;
  snprintf(c->who, sizeof c->who, "%s", who);
  snprintf(c->text, sizeof c->text, "%s", text);
  c->ms = now_ms();
  hmp_log("chat: %s: %s", c->who, c->text);
}

static void chat_send(const char *text) {
  static int64_t last;
  while (*text == ' ') text++;
  if (!*text || !in_session() || now_ms() - last < 400) return;
  last = now_ms();
  char body[CHAT_LEN] = {0};
  snprintf(body, sizeof body, "%s", text);
  send_all(PK_CHAT, body, sizeof body);
  chat_add(g_me.id, g_me.name, body);
}

static void on_chat(const Hdr *h, const uint8_t *body, int len) {
  if (len != CHAT_LEN) return;
  char text[CHAT_LEN];
  memcpy(text, body, sizeof text);
  text[CHAT_LEN - 1] = 0;
  for (char *p = text; *p; p++)
    if ((unsigned char)*p < ' ' || (unsigned char)*p > '~') *p = '?';
  const Info *p = player(h->from);
  chat_add(h->from, p ? p->name : "someone", text);
}

// Their last line, while it is fresh ("" none).
static const char *chat_recent(uint32_t id) {
  for (int i = 0; i < CHAT_LINES; i++)
    if (g_chat[i].id == id && g_chat[i].ms && now_ms() - g_chat[i].ms < 6000) return g_chat[i].text;
  return "";
}

// The chat lines at the bottom of the screen, and the line being typed (T).
static void draw_chat(SDL_Renderer *r, bool click) {
  bool typing = g_focus == &g_chat_field;
  int64_t now = now_ms();
  int show = 0;
  for (int i = 0; i < CHAT_LINES; i++)
    if (g_chat[i].ms && (typing || now - g_chat[i].ms < 12000)) show = i + 1;
  if (!show && !typing) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, click && typing, g_click_x, g_click_y);
  float x = 100, y = ui_height() - 24;
  if (g_panel_x1 > 0) x = g_panel_x1 / ui_scale() + 10; // beside the open panel, not over it
  if (typing) {
    ui_rect(x - 4, y - 3, 300, 20, C_PAPER);
    ui_text(x, y + 3, 8, C_DIM, "Say");
    field_draw(x + 24, y, 268, &g_chat_field, "");
    y -= 4;
  }
  for (int i = 0; i < show; i++) {
    const ChatLine *c = &g_chat[i];
    y -= 13;
    char line[160];
    snprintf(line, sizeof line, "%s: %s", c->who, c->text);
    float w = ui_text_w(8, line);
    ui_rect(x - 4, y - 2, w + 8, 12, (Rgba){252, 250, 240, 200});
    float nw = ui_text(x, y, 8, c->id == g_me.id ? C_GREEN : C_BLUE, "%s:", c->who);
    ui_text(x + nw + 4, y, 8, C_INK, "%s", c->text);
  }
  ui_end();
}

// The Records box (panel: Records): the best horses in my record book, and who has
// done best at betting.
static int rec_rank(const void *a, const void *b) {
  const Rec *x = a, *y = b;
  if (x->wins != y->wins) return y->wins - x->wins;
  if (x->podium != y->podium) return y->podium - x->podium;
  int bx = x->best < 0 ? 1 << 30 : x->best, by = y->best < 0 ? 1 << 30 : y->best;
  if (bx != by) return bx - by;
  return y->races - x->races;
}
static int bettor_rank(const void *a, const void *b) {
  const Bettor *x = a, *y = b;
  return y->net - x->net;
}

static void draw_board(SDL_Renderer *r, bool click) {
  g_board_x0 = g_board_y0 = g_board_x1 = g_board_y1 = 0;
  if (!g_board) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, click, g_click_x, g_click_y);
  float bw = 330, x0 = g_panel_x1 > 0 ? g_panel_x1 / ui_scale() + 10 : 10, y0 = 30;
  if (g_trade_y1 > 0) y0 = g_trade_y1 / ui_scale() + 6; // under the trade box (last frame's)
  if (x0 + bw > ui_width() - 4) x0 = ui_width() - 4 - bw;
  float x = x0 + 10, y = y0 + 10, w = bw - 20;
  static float last_h = 100;
  ui_rect(x0, y0, bw, last_h, C_PAPER);
  ui_frame(x0, y0, bw, last_h, 1, rgb(160, 150, 130));
  ui_text(x, y, 10, C_BLUE, "RECORD BOOK");
  if (ui_button(x + w - 44, y - 2, 44, 13, "Close", false, true)) g_board = false;
  y += 18;
  Rec top[REC_MAX];
  int n = g_nrec;
  memcpy(top, g_rec, sizeof top[0] * (size_t)n);
  qsort(top, (size_t)n, sizeof top[0], rec_rank);
  ui_text(x, y, 8, C_DIM, "Horse");
  ui_text(x + 104, y, 8, C_DIM, "Owner");
  ui_text(x + 180, y, 8, C_DIM, "Won");
  ui_text(x + 210, y, 8, C_DIM, "Top3");
  ui_text(x + 246, y, 8, C_DIM, "Best");
  y += 12;
  if (!n) {
    ui_text(x, y, 8, C_DIM, "No races yet. Every race you see goes in here.");
    y += 12;
  }
  for (int i = 0; i < n && i < 10; i++) {
    const Rec *rc = &top[i];
    Rgba c = !strcmp(rc->owner, g_me.name) ? C_BLUE : C_INK;
    ui_text(x, y, 8, c, "%d. %.10s", i + 1, rc->name);
    ui_text(x + 104, y, 8, C_DIM, "%.10s", rc->owner);
    ui_text(x + 180, y, 8, c, "%d/%d", rc->wins, rc->races);
    ui_text(x + 214, y, 8, c, "%d", rc->podium);
    if (rc->best >= 0) ui_text(x + 246, y, 8, c, "%.2fs", rc->best / 60.0);
    else ui_text(x + 246, y, 8, C_DIM, "-");
    y += 12;
  }
  y = separator(x, y + 2, w);
  Bettor bt[BETTOR_MAX];
  int nb = g_nbettor;
  memcpy(bt, g_bettor, sizeof bt[0] * (size_t)nb);
  qsort(bt, (size_t)nb, sizeof bt[0], bettor_rank);
  ui_text(x, y, 8, C_DIM, "Bettor");
  ui_text(x + 104, y, 8, C_DIM, "Bets won");
  ui_text(x + 180, y, 8, C_DIM, "Up / down");
  y += 12;
  if (!nb) {
    ui_text(x, y, 8, C_DIM, "No bets yet.");
    y += 12;
  }
  for (int i = 0; i < nb && i < 6; i++) {
    const Bettor *b = &bt[i];
    ui_text(x, y, 8, !strcmp(b->name, g_me.name) ? C_BLUE : C_INK, "%d. %.14s", i + 1, b->name);
    ui_text(x + 104, y, 8, C_INK, "%d of %d", b->won, b->bets);
    ui_text(x + 180, y, 8, b->net > 0 ? C_GREEN : b->net < 0 ? C_RED : C_DIM, "%s$%d", b->net < 0 ? "-" : "+",
            b->net < 0 ? -b->net : b->net);
    y += 12;
  }
  y = separator(x, y + 2, w);
  ui_text(x, y, 8, C_DIM, "Loans");
  y += 12;
  int nl = 0;
  for (int i = 0; i < LOAN_MAX; i++) {
    Loan *l = &g_loan[i];
    if (!l->used) continue;
    nl++;
    bool here = player_named(l->other) != NULL;
    if (l->mine) {
      ui_text(x, y + 2, 8, C_INK, "%.12s lent to %.10s", l->name, l->other);
      if (ui_button(x + w - 70, y, 70, 12, here ? "Ask back" : "Take back", false, true)) loan_call_back(l);
    } else {
      ui_text(x, y + 2, 8, C_INK, "%.12s from %.10s", l->name, l->other);
      if (ui_button(x + w - 70, y, 70, 12, l->sending ? "Sending" : "Give back", l->sending, here && !l->sending))
        loan_give_back(l);
    }
    y += 14;
  }
  if (!nl) {
    ui_text(x, y, 8, C_DIM, "None. In a trade, an animal can be lent: it comes back.");
    y += 12;
  }
  y = separator(x, y + 2, w);
  ui_text(x, y, 8, C_DIM, "My last trades");
  y += 12;
  if (!g_nhist) {
    ui_text(x, y, 8, C_DIM, "None yet. Click a player's truck to trade.");
    y += 12;
  }
  for (int i = g_nhist - 1; i >= 0 && i >= g_nhist - 4; i--) {
    // "2026-12-05 19:40  Bob: gave ..., got ...": the day is left out, the rest
    // cut to the box (whole in trades.txt)
    const char *l = strlen(g_hist[i]) > 11 ? g_hist[i] + 11 : g_hist[i];
    ui_text(x, y, 8, C_INK, "%.52s", l);
    y += 12;
  }
  y += 4;
  ui_text(x, y, 8, C_DIM, "Kept in this copy's records.txt and trades.txt.");
  y += 12;
  last_h = y - y0 + 6;
  ui_area(x0, y0, bw, last_h); // a click in the box stays in the box
  g_board_x0 = x0 * ui_scale();
  g_board_y0 = y0 * ui_scale();
  g_board_x1 = (x0 + bw) * ui_scale();
  g_board_y1 = (y0 + last_h) * ui_scale();
  ui_end();
}

// Each frame: a line typed in the Say box (panel or T) goes out.
static void chat_update(void) {
  if (g_chat_field.entered) {
    g_chat_field.entered = false;
    chat_send(g_chat_field.s);
    g_chat_field.s[0] = 0;
  }
}

// ---------------------------------------------------------------- the panel

// What the player should do or wait for now: one line, and a hint under it.
static void status_line(char *t, size_t tn, char *hint, size_t hn, Rgba *col) {
  const State *s = &g_st;
  const LocalRace *L = race_local();
  int64_t to_start = s->start_at - host_now();
  hint[0] = 0;
  *col = C_INK;
  const Info *host = s->n ? &s->p[0] : NULL; // the host is the first in the list
  if (g_mode == MODE_OFF) {
    snprintf(t, tn, "Not in a session");
    snprintf(hint, hn, "Host a game or join one with its code.");
    *col = C_RED;
    return;
  }
  if (!in_session()) {
    snprintf(t, tn, "Joining %s...", g_host_str);
    snprintf(hint, hn, "Is the host's game running?");
    *col = C_RED;
    return;
  }
  if (s->phase == PH_COUNTDOWN) {
    snprintf(t, tn, "Race %u starts in %d...", s->race_id, (int)((to_start + 999) / 1000));
    *col = C_BLUE;
    return;
  }
  if (s->phase == PH_RACING) {
    snprintf(t, tn, "Race %u is on!", s->race_id);
    *col = C_BLUE;
    return;
  }
  if (s->phase == PH_RESULTS) {
    snprintf(t, tn, "Race %u is over", s->race_id);
    snprintf(hint, hn, "The next one can start in a moment.");
    return;
  }
  bool host_me = g_mode == MODE_HOST;
  if (!g_me.racer && g_role_chosen) {
    snprintf(t, tn, "You are watching");
    snprintf(hint, hn, "Press Back on a horse to bet on it.");
    return;
  }
  if (L->running && lane_any(g_me.id) < 0) {
    snprintf(t, tn, "Finish the race in your game first");
    *col = C_RED;
    return;
  }
  if (L->on_map) {
    snprintf(t, tn, "Pick a track below");
    snprintf(hint, hn, "The Old track needs no entry fee.");
    return;
  }
  if (!L->on_track) {
    snprintf(t, tn, "Go to a track to race");
    snprintf(hint, hn, "Open the map; the panel then offers Go to.");
    return;
  }
  if (g_me.placing) {
    snprintf(t, tn, "Putting your horses out (%d of %d)", L->own_n, g_old_want);
    *col = C_BLUE;
    return;
  }
  if (!g_me.nh) {
    snprintf(t, tn, L->course == COURSE_OLD ? "Put a horse on the start line" : "Enter your horse in the Paddock");
    snprintf(hint, hn, L->course == COURSE_OLD ? "Drag it from the trailer to the outline." : "Then come back to the Track.");
    *col = C_RED;
    return;
  }
  if (g_me.ready) {
    snprintf(t, tn, "Ready!");
    if (host_me) snprintf(hint, hn, "Press Start race when everyone is ready.");
    else snprintf(hint, hn, "Waiting for %.16s to start the race.", host ? host->name : "the host");
    *col = C_GREEN;
    return;
  }
  snprintf(t, tn, "Almost ready...");
}

static float separator(float x, float y, float w) {
  ui_rect(x, y + 3, w, 1, rgb(200, 195, 180));
  return y + 8;
}

static void draw_panel(SDL_Renderer *r) {
  State *s = &g_st;
  const LocalRace *L = race_local();
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, g_click, g_click_x, g_click_y);
  float x0 = 6, y0 = ui_height() * 0.155f, pw = 310, pad = 8; // below the game's money box
  float x = x0 + pad, y = y0 + pad, w = pw - 2 * pad, lh = 13;
  static float last_h = 200;
  ui_rect(x0, y0, pw, last_h, C_PAPER);
  ui_frame(x0, y0, pw, last_h, 1, rgb(160, 150, 130));
  bool lobby = s->phase == PH_LOBBY;
  bool locked = s->phase == PH_RACING || s->phase == PH_RESULTS;

  // header: title, connection, hide
  ui_text(x, y, 10, C_BLUE, "HORSEY MP");
  const char *conn = g_mode == MODE_HOST ? "hosting" : g_mode == MODE_OFF ? "offline" : in_session() ? "joined" : "joining";
  Rgba cc = g_mode == MODE_OFF || (g_mode == MODE_CLIENT && !in_session()) ? C_RED : C_GREEN;
  ui_rect(x + 98, y + 2, 6, 6, cc);
  ui_text(x + 108, y + 1, 8, C_DIM, "%s", conn);
  if (ui_button(x + w - 58, y - 1, 58, 12, "Hide (Tab)", false, true)) g_panel = false;
  y += 16;
  ui_text(x, y, 8, C_INK, "%s", g_me.name);
  if (g_me.money >= 0) ui_text(x + w - ui_text_w(8, "$000000"), y, 8, C_GREEN, "$%d", g_me.money);
  y += lh;
  // how others join, and leaving
  int rs = net_relay_state();
  if (g_mode == MODE_HOST && rs == NET_RELAY_READY) {
    float tw = ui_text(x, y + 2, 8, C_DIM, "Room code");
    float cw = ui_text(x + tw + 6, y, 11, C_BLUE, "%s", net_relay_code());
    ui_text(x + tw + cw + 12, y + 2, 8, C_DIM, "give it to friends");
  } else if (g_mode == MODE_HOST && rs == NET_RELAY_WAITING) {
    ui_text(x, y + 2, 8, C_DIM, "Getting a room code from the relay...");
  } else if (g_mode == MODE_HOST) {
    char ip[64];
    net_lan_ip(ip, sizeof ip);
    ui_text(x, y + 2, 8, C_DIM, "Nearby players join %s:%d", ip[0] ? ip : "?", net_port());
  } else {
    ui_text(x, y + 2, 8, C_DIM, "In %s", g_host_str);
  }
  if (ui_button(x + w - 40, y, 40, 12, "Leave", false, true)) leave_session("left the session");
  y += 15;
  y = separator(x, y, w);

  // what now
  char t[80], hint[96];
  Rgba sc;
  status_line(t, sizeof t, hint, sizeof hint, &sc);
  ui_text(x, y, 11, sc, "%s", t);
  y += 16;
  if (hint[0]) {
    ui_text(x, y, 8, C_DIM, "%s", hint);
    y += lh;
  }
  y = separator(x, y, w);

  // racing or watching
  ui_text(x, y + 3, 8, C_DIM, "I want to");
  if (ui_button(x + 78, y, 70, 14, "Race", g_me.racer, lobby)) {
    g_me.racer = 1;
    g_role_chosen = true;
  }
  if (ui_button(x + 152, y, 70, 14, "Watch", !g_me.racer, lobby)) {
    g_me.racer = 0;
    g_role_chosen = true;
  }
  y += 18;
  if (g_me.racer && L->course == COURSE_OLD && L->on_track) { // how many the mod puts out
    ui_text(x, y + 3, 8, C_DIM, "Horses");
    for (int i = 1; i <= MY_MAX_HORSES; i++) {
      char l[4];
      snprintf(l, sizeof l, "%d", i);
      if (ui_button(x + 78 + 22.0f * (float)(i - 1), y, 18, 14, l, g_old_want == i, lobby)) {
        g_old_want = i;
        g_old_want_set = true;
      }
    }
    y += 18;
  }
  if (race_local()->on_map && lobby) { // travel: truck, trailer and horses
    ui_text(x, y + 3, 8, C_DIM, "Go to");
    float bx = x + 78;
    for (int i = (int)(sizeof k_places / sizeof k_places[0]) - 1; i >= 0; i--) {
      float bw = ui_text_w(8, k_places[i].label) + 14;
      if (ui_button(bx, y, bw, 14, k_places[i].label, false, true)) travel_start(i);
      bx += bw + 4;
    }
    y += 18;
  }
  Entry e[RACE_LANES];
  int ne = entries(e);
  if (lobby && in_session()) {
    char l[48] = "See the line-up";
    if (g_lineup) snprintf(l, sizeof l, "Back to my game");
    else if (ne) snprintf(l, sizeof l, "See the line-up (%d horse%s)", ne, ne == 1 ? "" : "s");
    if (ui_button(x, y, w, 15, l, g_lineup, ne > 0 || g_lineup)) {
      g_lineup = !g_lineup;
      g_cam = 39;
    }
    y += 19;
  } else if (in_session()) { // a race is on: watch it, or go back to the game
    bool hidden = g_hide_race == s->race_id;
    const char *l = hidden ? (s->phase == PH_RESULTS ? "See the results" : "Watch the race") : "Back to my game";
    if (ui_button(x, y, w, 15, l, !hidden, true)) {
      g_hide_race = hidden ? 0 : s->race_id;
      g_cam = 39;
    }
    y += 19;
  }
  y = separator(x, y, w);

  // the horses: in the line-up, or in the race
  if (lobby) ui_text(x, y, 8, C_INK, "LINE-UP");
  else ui_text(x, y, 8, C_INK, "RACE %u", s->race_id);
  int pool = locked ? s->pool : pool_now(false);
  if (s->phase == PH_RACING) pool = pool_now(true);
  ui_text(x + w - 80, y, 8, C_DIM, "pool $%d", pool);
  y += lh;
  for (int i = 0; i < ne; i++) {
    const Info *p = player(e[i].id);
    Rgba col = entry_col(&e[i]);
    bool sel = g_sel && g_sel_id == e[i].id && g_sel_h == e[i].h;
    if (sel) ui_rect(x - 2, y - 2, w + 4, 13, (Rgba){255, 220, 120, 160});
    ui_rect(x, y, 8, 8, col);
    char nm[24];
    if (p && e[i].h < MY_MAX_HORSES && p->hname[e[i].h][0]) snprintf(nm, sizeof nm, "%s", p->hname[e[i].h]);
    else snprintf(nm, sizeof nm, "Horse %d", e[i].h + 1);
    ui_text(x + 12, y, 8, e[i].id == g_me.id ? C_BLUE : C_INK, "%.10s", nm);
    ui_text(x + 86, y, 8, C_DIM, "%.7s", p ? p->name : "?");
    char st[24];
    if (lobby) snprintf(st, sizeof st, "%s", p && p->ready ? "ready" : p && p->placing ? "coming" : "busy");
    else if (s->phase == PH_RESULTS) snprintf(st, sizeof st, "%s", s->lane_frames[i] >= 0 ? place_name(s->lane_place[i]) : "DNF");
    else snprintf(st, sizeof st, "lane %d", i + 1);
    ui_text(x + 140, y, 8, C_DIM, "%s", st);
    int stake = s->phase == PH_RESULTS && g_lane_stake_race == s->race_id && i < RACE_LANES
                    ? g_lane_stake[i] : stake_on(e[i].id, e[i].h, locked);
    ui_text(x + 186, y, 8, stake ? C_INK : C_DIM, "$%d", stake);
    if (s->phase != PH_RESULTS) {
      char od[12];
      odds_text(od, sizeof od, stake, pool);
      ui_text(x + 218, y, 8, stake ? C_GREEN : C_DIM, "%s", od);
    }
    bool mine = g_me.bet_on == e[i].id && g_me.bet_horse == e[i].h;
    if (ui_button(x + w - 44, y - 2, 44, 12, mine ? "Backed" : "Back", mine, lobby || s->phase == PH_COUNTDOWN))
      toggle_back(e[i].id, e[i].h);
    else if (ui_area(x, y - 2, w - 48, 12)) { // the row itself: inspect the horse
      g_sel = !sel;
      g_sel_id = e[i].id;
      g_sel_h = e[i].h;
      if (!sel && lobby) g_lineup = true;
    }
    y += lh;
  }
  // racers with no horse on a start line, and who is watching
  char watchers[96] = "";
  for (int i = 0; i < s->n; i++) {
    const Info *p = &s->p[i];
    bool in = false;
    for (int k = 0; k < ne; k++) in |= e[k].id == p->id;
    if (in) continue;
    if (p->racer) {
      const char *where = p->where == WHERE_MAP ? "on the map" : p->where == WHERE_OLD ? "at the old track, no horse out"
                          : p->where == WHERE_TRACK ? "at the race track, no horse entered" : "on the way";
      ui_text(x + 12, y, 8, C_DIM, "%.10s: %s", p->name, where);
      y += lh;
    } else {
      size_t len = strlen(watchers);
      snprintf(watchers + len, sizeof watchers - len, "%s%.10s", len ? ", " : "", p->name);
    }
  }
  if (!ne && !watchers[0]) {
    ui_text(x + 12, y, 8, C_DIM, "Nobody yet");
    y += lh;
  }
  if (watchers[0]) {
    ui_text(x, y, 8, C_DIM, "Watching: %.60s", watchers);
    y += lh;
  }
  y = separator(x, y, w);

  // my bet
  bool can_bet = (lobby || s->phase == PH_COUNTDOWN) && g_me.bet_race == 0;
  ui_text(x, y + 3, 8, C_DIM, "My bet");
  if (ui_button(x + 78, y, 22, 14, "-", false, can_bet && g_me.bet > 0)) g_me.bet = g_me.bet > 5 ? g_me.bet - 5 : 0;
  ui_text(x + 106, y + 3, 10, C_INK, "$%d", g_me.bet);
  if (ui_button(x + 150, y, 22, 14, "+", false, can_bet)) g_me.bet += 5;
  if (ui_button(x + 176, y, 34, 14, "+25", false, can_bet)) g_me.bet += 25;
  if (ui_button(x + 214, y, 34, 14, "All", false, can_bet && g_me.money > 0)) g_me.bet = g_me.money;
  if (g_me.money >= 0 && g_me.bet > g_me.money && g_me.bet_race == 0) g_me.bet = g_me.money;
  y += 18;
  if (g_me.bet > 0 && g_me.bet_on) {
    char nm[48];
    horse_name(nm, sizeof nm, g_me.bet_on, g_me.bet_horse, true);
    ui_text(x, y, 8, C_INK, "on %s%s", nm, g_me.bet_race ? "" : ", taken at the start");
    if (s->phase != PH_RESULTS) {
      // what it would pay now: my stake's share of the pool, if this horse wins
      bool counted = false; // is my stake in the host's state yet?
      for (int i = 0; i < s->n; i++)
        if (s->p[i].id == g_me.id) counted = s->p[i].bet_on == g_me.bet_on && s->p[i].bet_horse == g_me.bet_horse && s->p[i].bet == g_me.bet;
      int on = stake_on(g_me.bet_on, g_me.bet_horse, locked) + (counted ? 0 : g_me.bet);
      int all = (locked ? pool_now(true) : pool_now(false)) + (counted ? 0 : g_me.bet);
      y += lh;
      if (on > 0) ui_text(x, y, 8, C_GREEN, "If it wins now: about $%lld back", (long long)all * g_me.bet / on);
    }
  } else if (g_me.bet > 0) {
    ui_text(x, y, 8, C_RED, "Press Back on a horse to bet on it.");
  } else {
    ui_text(x, y, 8, C_DIM, "No bet yet.");
  }
  y += lh;

  // the host's buttons
  if (g_mode == MODE_HOST) {
    y = separator(x, y, w);
    if (lobby) {
      int ready = 0, horses = 0;
      for (int i = 0; i < s->n; i++)
        if (s->p[i].racer && s->p[i].ready) {
          ready++;
          horses += s->p[i].nh;
        }
      if (ui_button(x, y, 120, 18, "Start race", false, ready > 0)) g_start_request = true;
      ui_text(x + 128, y + 5, 8, C_DIM, "%d racer%s ready, %d horse%s", ready, ready == 1 ? "" : "s",
              horses > RACE_LANES ? RACE_LANES : horses, horses == 1 ? "" : "s");
      y += 22;
    } else if (s->phase == PH_RACING) {
      if (ui_button(x, y, 120, 18, "End race", false, true)) g_end_request = true;
      y += 22;
    }
  }

  // chat
  y = separator(x, y, w);
  ui_text(x, y + 3, 8, C_DIM, "Say (T)");
  field_draw(x + 52, y, w - 52, &g_chat_field, "a line to everyone");
  y += 17;
  {
    float bx = x;
    for (size_t i = 0; i < sizeof k_shouts / sizeof k_shouts[0]; i++) {
      float bw = ui_text_w(8, k_shouts[i]) + 8;
      if (bx + bw > x + w) { // next row
        bx = x;
        y += 15;
      }
      if (ui_button(bx, y, bw, 12, k_shouts[i], false, in_session())) chat_send(k_shouts[i]);
      bx += bw + 3;
    }
    y += 16;
  }

  // options
  y = separator(x, y, w);
  if (ui_button(x, y, 80, 12, g_options ? "Options -" : "Options +", g_options, true)) g_options = !g_options;
  if (ui_button(x + 86, y, 64, 12, "Records", g_board, true)) g_board = !g_board;
  y += 16;
  if (g_options) {
    int care = race_care();
    ui_text(x, y + 2, 8, C_DIM, "Keep horses");
    static const char *lab[3] = {"fed", "rested", "young"};
    static const float bw[3] = {40, 56, 52};
    float bx = x + 92;
    for (int i = 0; i < 3; i++) {
      if (ui_button(bx, y, bw[i], 12, lab[i], care & (1 << i), true)) race_set_care(care ^ (1 << i));
      bx += bw[i] + 4;
    }
    y += 16;
    ui_text(x, y + 2, 8, C_DIM, "Race track entry");
    if (ui_button(x + 120, y, 120, 12, g_auto_enter ? "mod enters my horse" : "I enter it myself", g_auto_enter, true))
      g_auto_enter = !g_auto_enter;
    y += 16;
    if (g_me.racer) { // no horse of my own: race the game's horse in a lane (tests)
      ui_text(x, y + 2, 8, C_DIM, "Test: race lane");
      int lanes = L->on_track && L->lanes > 0 ? L->lanes : 4;
      for (int i = 0; i < lanes && i < 6; i++) {
        char l[4];
        snprintf(l, sizeof l, "%d", i + 1);
        bool on = g_lane_manual && g_manual_lane == i;
        if (ui_button(x + 120 + 20.0f * (float)i, y, 16, 12, l, on, lobby)) {
          g_lane_manual = !on;
          g_manual_lane = i;
        }
      }
      y += 16;
    }
  }
  if (g_note[0] && now_ms() - g_note_ms < 8000) {
    ui_text(x, y, 8, C_DIM, "%.44s", g_note);
    y += lh;
  }
  last_h = y - y0 + 4;
  g_panel_x0 = x0 * ui_scale();
  g_panel_y0 = y0 * ui_scale();
  g_panel_x1 = (x0 + pw) * ui_scale();
  g_panel_y1 = (y0 + last_h) * ui_scale();
  ui_end();
  g_click = false;
}

// Not in a session: my name, and hosting or joining a game.
static Field g_name_field = {.max = NAME_LEN - 1}, g_join_field = {.max = 40};
static bool g_off_panel; // the panel is closed until the player opens it (Tab)

static void draw_badge(SDL_Renderer *r);
static void draw_offline(SDL_Renderer *r) {
  if (!g_off_panel) {
    draw_badge(r);
    return;
  }
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, g_click, g_click_x, g_click_y);
  float x0 = 6, y0 = ui_height() * 0.155f, pw = 310, pad = 8;
  float x = x0 + pad, y = y0 + pad, w = pw - 2 * pad;
  static float last_h = 120;
  ui_rect(x0, y0, pw, last_h, C_PAPER);
  ui_frame(x0, y0, pw, last_h, 1, rgb(160, 150, 130));
  ui_text(x, y, 10, C_BLUE, "HORSEY MP");
  ui_rect(x + 98, y + 2, 6, 6, C_RED);
  ui_text(x + 108, y + 1, 8, C_DIM, "offline");
  if (ui_button(x + w - 58, y - 1, 58, 12, "Hide (Tab)", false, true)) g_off_panel = false;
  y += 18;
  ui_text(x, y + 3, 8, C_DIM, "Your name");
  if (g_focus != &g_name_field && !g_name_field.entered) snprintf(g_name_field.s, sizeof g_name_field.s, "%s", g_me.name);
  field_draw(x + 70, y, 140, &g_name_field, "your name");
  if (g_name_field.entered || (g_focus != &g_name_field && strcmp(g_name_field.s, g_me.name))) {
    g_name_field.entered = false;
    if (g_name_field.s[0] && strcmp(g_name_field.s, g_me.name)) {
      set_name(g_name_field.s);
      cfg_save();
    }
  }
  y += 18;
  y = separator(x, y, w);
  ui_text(x, y, 11, C_INK, "Play with friends");
  y += 16;
  bool relay = g_relay_str[0] != 0;
  if (ui_button(x, y, 100, 16, "Host a game", true, true)) start_host(relay ? 0 : DEFAULT_PORT);
  ui_text(x + 108, y + 4, 8, C_DIM, relay ? "Gives you a code for friends." : "For players nearby.");
  y += 22;
  ui_text(x, y + 3, 8, C_DIM, "Join");
  field_draw(x + 40, y, 170, &g_join_field, relay ? "code or address" : "address, like 192.168.1.5");
  bool join = ui_button(x + 216, y, 50, 14, "Join", false, g_join_field.s[0] != 0);
  if (g_join_field.entered) {
    g_join_field.entered = false;
    join = g_join_field.s[0] != 0;
  }
  if (join) start_join(g_join_field.s);
  y += 18;
  if (!relay) {
    ui_text(x, y, 8, C_DIM, "Over the internet: set a relay (see the README).");
    y += 12;
  }
  if (g_note[0] && now_ms() - g_note_ms < 8000) {
    ui_text(x, y, 8, C_RED, "%.50s", g_note);
    y += 12;
  }
  last_h = y - y0 + 4;
  g_panel_x0 = x0 * ui_scale();
  g_panel_y0 = y0 * ui_scale();
  g_panel_x1 = (x0 + pw) * ui_scale();
  g_panel_y1 = (y0 + last_h) * ui_scale();
  ui_end();
  g_click = false;
}

static void draw_badge(SDL_Renderer *r) {
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, g_click, g_click_x, g_click_y);
  float y = ui_height() * 0.155f;
  char t[80], hint[96];
  Rgba sc;
  status_line(t, sizeof t, hint, sizeof hint, &sc);
  float tw = ui_text_w(8, t);
  ui_rect(6, y, 72 + tw, 14, C_PAPER);
  if (ui_button(8, y + 1, 60, 12, "MP (Tab)", false, true)) {
    if (g_mode == MODE_OFF) g_off_panel = true;
    else g_panel = true;
  }
  ui_text(74, y + 3, 8, sc, "%s", t);
  g_panel_x0 = 6 * ui_scale();
  g_panel_y0 = y * ui_scale();
  g_panel_x1 = (78 + tw) * ui_scale();
  g_panel_y1 = (y + 14) * ui_scale();
  ui_end();
  g_click = false;
}

// ---------------------------------------------------------------- frame

void mp_frame(SDL_Renderer *r, int out_w, int out_h, int win_w, int win_h) {
  g_frame_n++;
  if (out_w > 0) g_out_w = out_w;
  if (out_h > 0) g_out_h = out_h;
  if (win_w > 0) g_win_w = win_w;
  if (win_h > 0) g_win_h = win_h;
  if (g_mode != MODE_OFF) {
    net_tick();
    if (net_relay_state() == NET_RELAY_FAILED) {
      int e = net_relay_error();
      leave_session(e == NET_RELAY_NO_ROOM ? "no game with that code (check it with the host)"
                    : e == NET_RELAY_FULL  ? "that game is full"
                    : e == NET_RELAY_BUSY  ? "the relay is full, try later"
                                           : "the relay does not answer");
      g_off_panel = true;
    }
  }
  if (g_mode == MODE_OFF) {
    draw_offline(r);
    return;
  }
  int64_t now = now_ms();
  update_me();
  receive(now);
  if (g_mode == MODE_HOST) {
    host_update(now);
  } else {
    if (now - g_last_info_ms >= 100) {
      g_last_info_ms = now;
      send_pk(&g_host_addr, PK_INFO, &g_me, sizeof g_me);
    }
    int64_t every = now - g_joined_ms < 5000 ? 250 : 2000;
    if (now - g_last_ping_ms >= every) {
      g_last_ping_ms = now;
      Ping p = {now, 0};
      send_pk(&g_host_addr, PK_PING, &p, sizeof p);
    }
  }
  travel_step(now);
  if (in_session()) {
    race_actions(now);
    send_my_horse();
    send_my_truck();
    keep_lane_stakes();
    update_records();
    if (g_st.phase == PH_RACING && g_frame_n % 300 == 0) {
      char buf[256];
      int k = snprintf(buf, sizeof buf,
                       "mp: race %u, my progress %.3f, pose %d B (max %d, %d too big, %d bad in);"
                       " horses heard:",
                       g_st.race_id, (double)g_me.progress[0], g_pose_bytes, g_pose_max, g_pose_fail,
                       g_pose_bad);
      for (int i = 0; i < REMOTE_MAX && k < (int)sizeof buf - 48; i++)
        if (g_remote[i].id && g_remote[i].race == g_st.race_id)
          k += snprintf(buf + k, sizeof buf - (size_t)k, " %08x#%d %.3f (%lld ms ago)", g_remote[i].id,
                        g_remote[i].horse + 1, (double)g_remote[i].pose.progress,
                        (long long)(now - g_remote[i].ms));
      hmp_log("%s", buf);
    }
  }
  State *s = &g_st;
  // The mod's race screen covers the game during a race, and before one while the
  // player looks at the line-up.
  bool view = in_session() && (s->phase == PH_LOBBY ? g_lineup : g_hide_race != s->race_id);
  if (view != g_view_on) {
    g_view_on = view;
    race_set_hidden(view);
    if (view) g_cam = 39;
    hmp_log("mp: %s", view ? (s->phase == PH_LOBBY ? "showing the line-up" : "showing the race")
                           : "back to the game");
  }
  map_set_enabled(!view);
  map_mouse(g_mouse_x, g_mouse_y);
  map_players();
  map_end_frame(r);
  cargo_tick();
  trade_update();
  parcels_tick();
  // One click, one box: the topmost under it (by last frame's boxes) gets it. Top
  // down: the trade box, the Records box, the panel, the race view.
  bool click = g_click;
  float qx = g_click_x, qy = g_click_y;
#define CLICK_IN(n) (qx >= n##_x0 && qx < n##_x1 && qy >= n##_y0 && qy < n##_y1)
  bool click_trade = click && CLICK_IN(g_trade);
  bool click_board = click && !click_trade && CLICK_IN(g_board);
  bool click_below = click && !click_trade && !click_board;
  bool click_panel = click_below && CLICK_IN(g_panel);
#undef CLICK_IN
  g_click = click_below && !click_panel;
  if (view) draw_race_view(r);
  g_click = click_below;
  if (g_panel && (!view || s->phase == PH_RESULTS || s->phase == PH_COUNTDOWN || s->phase == PH_LOBBY))
    draw_panel(r);
  else if (!view) draw_badge(r);
  else g_panel_x0 = g_panel_y0 = g_panel_x1 = g_panel_y1 = 0;
  if (!view) draw_board(r, click_board);
  else g_board_x0 = g_board_y0 = g_board_x1 = g_board_y1 = 0;
  draw_trade(r, click_trade);
  chat_update();
  draw_chat(r, click_below);
  g_click = false; // a click is for this frame's buttons only
}

bool mp_event(const SDL_Event *e) {
  if (g_focus && (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP)) {
    field_key(&e->key); // typing: the game does not see these keys
    return true;
  }
  if (g_focus && e->type == SDL_EVENT_TEXT_INPUT) return true;
  if (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) {
    if (e->key.scancode == 43) { // Tab
      if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) {
        if (g_mode == MODE_OFF) g_off_panel = !g_off_panel;
        else g_panel = !g_panel;
      }
      return true;
    }
    if (e->key.scancode == 41 && g_view_on) { // Escape: leave the line-up or the race
      if (e->type == SDL_EVENT_KEY_DOWN) {
        if (g_st.phase == PH_LOBBY) g_lineup = false;
        else g_hide_race = g_st.race_id;
      }
      return true;
    }
    if (e->key.key == 't' && in_session()) { // T: say something
      if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) g_focus = &g_chat_field;
      return true;
    }
    return g_view_on; // the shared race is on screen: keep keys from the game
  }
  if (e->type == SDL_EVENT_MOUSE_MOTION) {
    g_mouse_x = e->motion.x * (float)g_out_w / (float)(g_win_w ? g_win_w : 1);
    g_mouse_y = e->motion.y * (float)g_out_h / (float)(g_win_h ? g_win_h : 1);
    return false; // the game draws the cursor, so it follows the mouse
  }
  if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP) {
    float px = e->button.x * (float)g_out_w / (float)(g_win_w ? g_win_w : 1);
    float py = e->button.y * (float)g_out_h / (float)(g_win_h ? g_win_h : 1);
    g_mouse_x = px;
    g_mouse_y = py;
    if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) g_focus = NULL; // a click on a field takes it again
    bool inside = (px >= g_panel_x0 && px < g_panel_x1 && py >= g_panel_y0 && py < g_panel_y1) ||
                  (px >= g_trade_x0 && px < g_trade_x1 && py >= g_trade_y0 && py < g_trade_y1) ||
                  (px >= g_board_x0 && px < g_board_x1 && py >= g_board_y0 && py < g_board_y1);
    if ((inside || g_view_on) && e->type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
        e->button.button == SDL_BUTTON_LEFT) {
      g_click = true;
      g_click_x = px;
      g_click_y = py;
    }
    // a click on another player's truck on the map: ask them to trade
    if (!inside && !g_view_on && in_session() && e->button.button == SDL_BUTTON_LEFT) {
      uint32_t id = map_truck_at(px, py);
      if (id && player(id)) {
        if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN && !trading(g_me.id) && g_me.trade_with != id) trade_start(id);
        return true;
      }
    }
    return inside || g_view_on;
  }
  if (e->type == SDL_EVENT_MOUSE_WHEEL) return g_view_on;
  return false;
}

// ---------------------------------------------------------------- setup

static void set_name(const char *name) {
  memset(g_me.name, 0, sizeof g_me.name);
  snprintf(g_me.name, sizeof g_me.name, "%s", name);
}

// HMP_BIND=127.0.0.1 keeps a test session on this Mac (and away from the firewall).
static const char *bind_addr(void) {
  const char *b = getenv("HMP_BIND");
  return b && *b ? b : "0.0.0.0";
}

// Settings kept between games: mp.cfg in the copy's folder, "key=value" lines.
//   name=Rider              my name in sessions
//   relay=host:port         the relay to meet through (else HMP_RELAY, else none)
static void cfg_path(char *out, size_t n) { snprintf(out, n, "%s/mp.cfg", hmp_home()); }

static void cfg_load(char *name, size_t nn) {
  char path[1024], line[160];
  cfg_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (!strncmp(line, "name=", 5) && line[5]) snprintf(name, nn, "%s", line + 5);
    else if (!strncmp(line, "relay=", 6)) snprintf(g_relay_str, sizeof g_relay_str, "%s", line + 6);
  }
  fclose(f);
}

static void cfg_save(void) {
  char path[1024];
  cfg_path(path, sizeof path);
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "name=%s\n", g_me.name);
  if (g_relay_str[0]) fprintf(f, "relay=%s\n", g_relay_str);
  fclose(f);
}

static void session_reset(void) {
  memset(&g_st, 0, sizeof g_st);
  memset(g_slot, 0, sizeof g_slot);
  g_st_ms = 0;
  g_offset = 0;
  g_best_rtt = 1 << 30;
}

// Host: through the relay when there is one (friends join with its code), else on
// this Mac's UDP port (friends on the same network join with its address).
static bool start_host(int port) {
  bool relay = g_relay_str[0] && port <= 0;
  if (relay ? !net_open(bind_addr(), 0) || !net_relay_open(g_relay_str, NULL) : !net_open(bind_addr(), port > 0 ? port : DEFAULT_PORT)) {
    note(relay ? "cannot reach the relay" : "cannot open the network port");
    return false;
  }
  g_mode = MODE_HOST;
  session_reset();
  char msg[96];
  if (relay) snprintf(msg, sizeof msg, "hosting: getting a room code...");
  else snprintf(msg, sizeof msg, "hosting on UDP port %d", net_port());
  note(msg);
  return true;
}

// A four-letter room code (through the relay) or HOST:PORT.
static bool is_code(const char *s) {
  if (strlen(s) != 4) return false;
  for (int i = 0; i < 4; i++)
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z'))) return false;
  return true;
}

static bool start_join(const char *addr) {
  bool code = is_code(addr);
  if (code && !g_relay_str[0]) {
    note("a room code needs a relay: set relay= in mp.cfg (README)");
    return false;
  }
  if (code) {
    if (!net_open(bind_addr(), 0) || !net_relay_open(g_relay_str, addr)) {
      net_close();
      note("cannot reach the relay");
      return false;
    }
    memset(&g_host_addr, 0, sizeof g_host_addr); // the host is tag 0 in the room
    snprintf(g_host_str, sizeof g_host_str, "room %.4s", net_relay_code());
  } else {
    if (!net_resolve(addr, &g_host_addr)) {
      note("cannot find that address");
      return false;
    }
    if (!net_open(bind_addr(), 0)) return false;
    snprintf(g_host_str, sizeof g_host_str, "%s", addr);
  }
  g_mode = MODE_CLIENT;
  session_reset();
  g_joined_ms = now_ms();
  char msg[96];
  snprintf(msg, sizeof msg, "joining %s", g_host_str);
  note(msg);
  return true;
}

// Back to playing alone.
static void leave_session(const char *why) {
  if (g_mode == MODE_CLIENT) send_pk(&g_host_addr, PK_BYE, NULL, 0);
  net_close();
  g_mode = MODE_OFF;
  session_reset();
  g_me.trade_with = 0;
  g_me.trade_ok = 0;
  g_view_on = false;
  race_set_hidden(false);
  if (why) note(why);
}

// "" or "yes": race my own horse. "lane N" or "N": race whatever is in lane N.
static void set_racer(const char *how) {
  g_me.racer = 1;
  g_role_chosen = true;
  g_lane_manual = false;
  if (!strncmp(how, "lane", 4)) how += 4;
  while (*how == ' ' || *how == '=') how++;
  int l = atoi(how);
  if (l >= 1 && l <= LOCAL_MAX_LANES) {
    g_lane_manual = true;
    g_manual_lane = l - 1;
  }
}

void mp_init(void) {
  g_me.id = arc4random();
  if (!g_me.id) g_me.id = 1;
  for (int k = 0; k < MY_MAX_HORSES; k++) {
    g_me.fin_frames[k] = -1;
    g_me.hage[k] = g_me.hmax[k] = 255;
  }
  const char *name = getenv("HMP_NAME");
  char def[NAME_LEN];
  snprintf(def, sizeof def, "Player%04u", (unsigned)(g_me.id % 10000));
  cfg_load(def, sizeof def);
  records_load();
  hist_load();
  loans_load();
  set_name(name && *name ? name : def);
  const char *relay = getenv("HMP_RELAY");
  if (relay && *relay) snprintf(g_relay_str, sizeof g_relay_str, "%s", relay);
  const char *lane = getenv("HMP_RACE"); // yes: my own horse; N: lane N by hand
  if (lane && *lane) set_racer(lane);
  const char *horses = getenv("HMP_HORSES"); // old track: horses to put out
  if (horses && atoi(horses) >= 1 && atoi(horses) <= MY_MAX_HORSES) {
    g_old_want = atoi(horses);
    g_old_want_set = true;
  }
  const char *host = getenv("HMP_HOST");
  const char *join = getenv("HMP_JOIN");
  // HMP_HOST=PORT hosts on that port; HMP_HOST=relay (or 1) through the relay if set
  if (host && *host) start_host(atoi(host) > 1 ? atoi(host) : g_relay_str[0] ? 0 : DEFAULT_PORT);
  else if (join && *join) start_join(join);
}

void mp_shutdown(void) {
  if (g_mode == MODE_CLIENT) send_pk(&g_host_addr, PK_BYE, NULL, 0);
}

bool mp_command(const char *cmd, const char *rest) {
  if (strcmp(cmd, "mp")) return false;
  char sub[16] = {0}, arg[64] = {0};
  int a2 = 0;
  sscanf(rest, "%15s %63s %d", sub, arg, &a2);
  if (!strcmp(sub, "host")) {
    if (g_mode == MODE_OFF) start_host(atoi(arg));
  } else if (!strcmp(sub, "join")) {
    if (g_mode == MODE_OFF) start_join(arg);
  } else if (!strcmp(sub, "name")) {
    set_name(arg);
    cfg_save();
  } else if (!strcmp(sub, "relay")) { // mp relay HOST:PORT (or "none")
    snprintf(g_relay_str, sizeof g_relay_str, "%s", strcmp(arg, "none") ? arg : "");
    cfg_save();
  } else if (!strcmp(sub, "leave")) {
    leave_session("left the session");
  } else if (!strcmp(sub, "race")) { // mp race | mp race LANE
    set_racer(arg);
  } else if (!strcmp(sub, "horses")) { // mp horses N: old track, horses to put out
    int n = atoi(arg);
    if (n >= 1 && n <= MY_MAX_HORSES) {
      g_old_want = n;
      g_old_want_set = true;
    }
  } else if (!strcmp(sub, "watch")) {
    g_me.racer = 0;
    g_role_chosen = true;
  } else if (!strcmp(sub, "bet")) { // mp bet NAME[#HORSE] AMOUNT | mp bet none
    g_me.bet_on = 0;
    g_me.bet_horse = 0;
    g_me.bet = 0;
    char *hash = strchr(arg, '#');
    int h = 0;
    if (hash) {
      *hash = 0;
      h = atoi(hash + 1) - 1;
      if (h < 0 || h >= MY_MAX_HORSES) h = 0;
    }
    for (int i = 0; i < g_st.n; i++)
      if (!strcasecmp(g_st.p[i].name, arg)) {
        g_me.bet_on = g_st.p[i].id;
        g_me.bet_horse = (uint8_t)h;
        g_me.bet = a2 > 0 ? a2 : 0;
      }
  } else if (!strcmp(sub, "start")) {
    g_start_request = true;
  } else if (!strcmp(sub, "go")) { // mp go track | old
    travel_start(!strcmp(arg, "old") ? 1 : 0);
  } else if (!strcmp(sub, "end")) { // host: end the race now, ranked as it stands
    g_end_request = true;
  } else if (!strcmp(sub, "panel")) {
    g_panel = atoi(arg) != 0;
  } else if (!strcmp(sub, "lineup")) { // mp lineup 0|1: the line-up view
    g_lineup = atoi(arg) != 0;
  } else if (!strcmp(sub, "type")) { // mp type TEXT|enter: keys as the mod sees real ones
    const char *t = rest + strspn(rest, " ");
    t += strcspn(t, " ");
    t += strspn(t, " ");
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_KEY_DOWN;
    if (!strcmp(t, "enter")) {
      ev.key.scancode = 40;
      mp_event(&ev);
    } else {
      static const char plain[] = "1234567890-=[];',./` ", shifted[] = "!@#$%^&*()_+{}:\"<>?~ ";
      for (; *t; t++) {
        char c = *t;
        const char *sp = strchr(shifted, c);
        bool up = (c >= 'A' && c <= 'Z') || (sp && c != ' ');
        ev.key.key = (c >= 'A' && c <= 'Z') ? (uint32_t)(c + 32) : sp && c != ' ' ? (uint32_t)plain[sp - shifted] : (uint32_t)c;
        ev.key.mod = up ? 1 : 0;
        ev.key.scancode = 4;
        mp_event(&ev);
      }
    }
  } else if (!strcmp(sub, "say")) { // mp say TEXT
    const char *t = rest + strspn(rest, " ");
    t += strcspn(t, " ");
    chat_send(t);
  } else if (!strcmp(sub, "tap")) { // mp tap X Y: a click at window X, Y as the mod sees a real one
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.x = (float)atof(arg);
    ev.button.y = (float)a2;
    bool used = mp_event(&ev);
    hmp_log("mp: tap at %s,%d %s", arg, a2, used ? "used by the mod" : "not used");
  } else if (!strcmp(sub, "trade")) { // mp trade NAME | mp trade none
    trade_stop();
    for (int i = 0; i < g_st.n; i++)
      if (!strcasecmp(g_st.p[i].name, arg)) trade_start(g_st.p[i].id);
  } else if (!strcmp(sub, "yes")) { // answer a request: trade
    const Trade *t = my_trade();
    if (t && t->status == TR_ASKED && t->b == g_me.id) {
      g_me.trade_with = t->a;
      g_me.trade_ok = 0;
      memset(&g_me.offer, 0, sizeof g_me.offer);
    }
  } else if (!strcmp(sub, "no")) { // answer a request: no thanks
    const Trade *t = my_trade();
    if (t && t->status == TR_ASKED && t->b == g_me.id) g_me.trade_no = t->a;
  } else if (!strcmp(sub, "offer")) { // mp offer CASH LASSOS
    g_me.offer.cash = atoi(arg);
    g_me.offer.item[0] = (int16_t)a2;
  } else if (!strcmp(sub, "lend")) { // mp lend N: offered animal N (1..) is lent, not given; mp lend 0: give all
    int k = atoi(arg);
    if (k <= 0) g_me.offer.lend = 0;
    else if (k <= OFFER_ANIMALS) g_me.offer.lend ^= (uint8_t)(1u << (k - 1));
    g_me.trade_ok = 0;
  } else if (!strcmp(sub, "loans")) { // mp loans: log them; mp loans back N: give back / ask back / take back loan N
    int k = 0;
    for (int i = 0; i < LOAN_MAX; i++)
      if (g_loan[i].used) {
        k++;
        hmp_log("mp: loan %d: %s %s %s (trade %u.%d)%s", k, g_loan[i].name, g_loan[i].mine ? "lent to" : "borrowed from",
                g_loan[i].other, g_loan[i].trade, g_loan[i].idx, g_loan[i].sending ? ", on its way back" : "");
        if (!strcmp(arg, "back") && k == a2) {
          if (g_loan[i].mine) loan_call_back(&g_loan[i]);
          else loan_give_back(&g_loan[i]);
        }
      }
    if (!k) hmp_log("mp: no loans");
  } else if (!strcmp(sub, "autoenter")) { // mp autoenter 0|1: the mod enters my horse at the race track
    g_auto_enter = atoi(arg) != 0;
  } else if (!strcmp(sub, "tool")) { // test: mp tool I N adds N of tool I (0 lasso .. 4 balloon); N = 0 takes it away
    int i = atoi(arg);
    bool ok = i >= 0 && i < ITEMS && (a2 ? cargo_item_add(i, a2) : cargo_item_forget(i)); // N = 0: none at all
    hmp_log("mp: tool %d %+d: %s, now %d", i, a2, ok ? "ok" : "failed", cargo_item_get(i));
  } else if (!strcmp(sub, "deaf")) { // test: mp deaf 1 ignores animals sent to me
    g_deaf = atoi(arg) != 0;
  } else if (!strcmp(sub, "item")) { // mp item I N: offer N of tool I (0 lasso .. 4 balloon)
    if (atoi(arg) >= 0 && atoi(arg) < ITEMS) g_me.offer.item[atoi(arg)] = (int16_t)a2;
  } else if (!strcmp(sub, "give")) { // mp give N: offer (or not) animal N of my trailer
    int i = atoi(arg) - 1, k;
    if (i >= 0 && i < g_my_ncargo) {
      for (k = 0; k < OFFER_ANIMALS && g_me.offer.animal[k] != g_my_cargo[i].key; k++) {}
      if (k < OFFER_ANIMALS) g_me.offer.animal[k] = 0;
      else
        for (k = 0; k < OFFER_ANIMALS; k++)
          if (!g_me.offer.animal[k]) {
            g_me.offer.animal[k] = g_my_cargo[i].key;
            break;
          }
    }
  } else if (!strcmp(sub, "accept")) {
    const Trade *t = my_trade();
    if (t && t->status == TR_OPEN) g_me.trade_ok = trade_hash(t);
  } else if (!strcmp(sub, "cargo")) { // mp cargo: log what is in my truck
    CargoAnimal c[CARGO_MAX];
    int n = cargo_list(c, CARGO_MAX);
    hmp_log("mp: cargo ok=%d, %d animal%s", cargo_ok(), n, n == 1 ? "" : "s");
    for (int i = 0; i < n; i++)
      hmp_log("mp:   %d. %s (%.8s, %d of %d days) key %08x", i + 1, c[i].name, c[i].kind, c[i].age, c[i].max_age, c[i].key);
    for (int i = 0; i < ITEMS; i++) hmp_log("mp:   %d %s", cargo_item_get(i), cargo_item_name(i, 2));
  } else if (!strcmp(sub, "clone") || !strcmp(sub, "drop")) { // tests: mp clone N, mp drop N
    CargoAnimal c[CARGO_MAX];
    int n = cargo_list(c, CARGO_MAX), i = atoi(arg) - 1;
    static uint8_t buf[1 << 16];
    char got[16];
    if (i < 0 || i >= n) {
      hmp_log("mp: no animal %s in the trailer", arg);
    } else if (sub[0] == 'd') {
      cargo_remove(c[i].key);
    } else {
      int len = cargo_pack(c[i].key, buf, (int)sizeof buf);
      bool ok = len > 0 && cargo_unpack(buf, len, got);
      hmp_log("mp: clone of %s: %d bytes, %s", c[i].name, len, ok ? "made" : "failed");
    }
  } else if (!strcmp(sub, "view")) { // mp view 0|1: the view of the race on now
    g_hide_race = atoi(arg) ? 0 : g_st.race_id;
  } else if (!strcmp(sub, "pick")) { // mp pick N: inspect horse N on screen (0: none)
    Entry e[RACE_LANES];
    int n = entries(e), i = atoi(arg) - 1;
    g_sel = i >= 0 && i < n;
    if (g_sel) {
      g_sel_id = e[i].id;
      g_sel_h = e[i].h;
    }
  } else if (!strcmp(sub, "options")) {
    g_options = atoi(arg) != 0;
  } else {
    hmp_log("mp: unknown command '%s'", sub);
  }
  return true;
}
