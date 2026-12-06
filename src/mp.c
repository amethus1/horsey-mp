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
//
// The mod's multiplayer is split over these files (shared declarations in
// mp_internal.h):
//   mp.c       the race: this player, the host's race, travel, the Paddock, poses;
//              the frame entry point and the "mp ..." console commands
//   proto.c    the packets (proto.h) and checking what comes off the network
//   session.c  hosting, joining, the relay, the roster, pings, parcels
//   trade.c    trades, offers, the trade box, loans, the trade history
//   records.c  the record book, stakes and odds, the payout split
//   panel.c    the panel, the race view, chat, the Records box, click routing
#include "mp_internal.h"
#include "horsecode.h"
#include "worldmap.h"
uintptr_t hmp_game_base(void); // hook.c

// ---------------------------------------------------------------- state

Info g_me;
// Which horses I race: my own, found by the game's mark on its lane (entered in the
// Paddock) or on the old track's start line, unless a lane was chosen by hand
// (HMP_RACE=N, mp race N, the panel): then the game's horse in that lane (tests).
bool g_lane_manual;
int g_manual_lane;
// Old track: how many horses to put out of the trailer (the panel's "Horses" row, mp
// horses N, HMP_HORSES; else as many as raced there last time).
int g_old_want = 1;
bool g_old_want_set;
// Until the player picks Watch or Race, entering their own horse makes them a racer.
bool g_role_chosen;

bool g_start_request;
bool g_end_request; // the host ends the race now (End race button, mp end)
bool g_next_request;
bool g_auto_start;
int g_repeat_stake;
uint32_t g_repeat_on;
int g_repeat_horse;
static int64_t g_auto_at; // host: when the race starts by itself (0 not yet)
static int64_t g_first_finish_ms;
static float g_lane_best[RACE_LANES]; // host: best progress of each lane's horse,
static int64_t g_lane_ms[RACE_LANES]; // and when it last gained STALL_GAIN

static Remote g_remote[REMOTE_MAX];
static int g_pose_bytes, g_pose_max, g_pose_fail, g_pose_bad; // for the log

static uint32_t g_clicked_win_race, g_started_race, g_locked_race, g_paid_race;
static uint32_t g_start_try_race; // the race whose start we are clicking towards
static int g_start_tries;
static int64_t g_next_try_ms;
static uint32_t g_ticket_race; // the race whose ticket we are clicking away
static int g_ticket_tries;
static int64_t g_ticket_ms;
int g_last_payout;
int g_last_stake;
uint32_t g_last_bet_on; // the horse my last stake was on
int g_last_bet_horse;
uint64_t g_frame_n;

char g_note[128];
int64_t g_note_ms;

int64_t now_ms(void) { return (int64_t)(SDL_GetTicksNS() / 1000000ull); }
int64_t host_now(void) { return now_ms() + g_offset; }

void note(const char *msg) {
  snprintf(g_note, sizeof g_note, "%s", msg);
  g_note_ms = now_ms();
  hmp_log("mp: %s", msg);
}

// ---------------------------------------------------------------- game money

// Only on the game build the mod knows (cargo_ok checks the instructions that use
// these places): elsewhere the same offsets could be anything.
int money_get(void) {
  if (!cargo_ok()) return -1;
  uint64_t a;
  int32_t v;
  if (!scan_resolve(MONEY_PATH, &a) || !scan_read(a, &v, 4) || v < 0 || v > 1000000000) return -1;
  return v;
}

bool money_set(int v) {
  uint64_t a;
  return v >= 0 && cargo_ok() && scan_resolve(MONEY_PATH, &a) && scan_write_i32(a, v);
}

// The shared race's lane of a player's horse h, or -1.
int lane_of(uint32_t id, int h) {
  if (!id) return -1;
  for (int i = 0; i < RACE_LANES; i++)
    if (g_st.lane_id[i] == id && g_st.lane_horse[i] == h) return i;
  return -1;
}

// The first lane of any of a player's horses, or -1.
int lane_any(uint32_t id) {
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
void horse_name(char *out, size_t cap, uint32_t id, int h, bool several) {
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

// ---------------------------------------------------------------- options

// The options mp.cfg keeps besides the session's own (session.c, cfg_load).
bool g_skip_tips; // click through the bookie's tips (Options)

// The bookie's tips: once a bet is chosen on the race track, the game hides Race! while
// he has more to say. With skip_tips on, click his speech box on (twice a second, 30
// times at most on one visit), as a player would.
static void skip_tips(void) {
  static int64_t s_next;
  static int s_clicks;
  const LocalRace *L = race_local();
  if (!g_skip_tips || !L->on_track || L->course != COURSE_MAIN) {
    s_clicks = 0;
    return;
  }
  if (L->running || L->bet_lane < 0 || L->race_button || s_clicks >= 30) return;
  int64_t now = now_ms();
  if (now < s_next) return;
  s_next = now + 500;
  s_clicks++;
  hmp_click_world(278.0f, 70.0f); // the bookie's speech box
}

void opt_load(const char *key, const char *v) {
  if (!strcmp(key, "autostart")) g_auto_start = atoi(v) != 0;
  else if (!strcmp(key, "skiptips")) g_skip_tips = atoi(v) != 0;
  else if (!strcmp(key, "horsecards")) g_horse_cards = atoi(v) != 0;
  else if (!strcmp(key, "horsecodes")) g_horse_codes = atoi(v) != 0;
  else if (!strcmp(key, "uisize")) ui_set_size(atoi(v));
  else if (!strcmp(key, "wider")) wm_set_wider(atoi(v));
  else if (!strcmp(key, "radar")) g_wild_radar = atoi(v) != 0;
  else if (!strcmp(key, "chimes")) g_chimes = atoi(v) != 0;
  else if (!strcmp(key, "mute")) sound_set_muted(atoi(v) != 0);
  else if (!strcmp(key, "panelx")) g_panel_ox = (float)atof(v);
  else if (!strcmp(key, "panely")) g_panel_oy = (float)atof(v);
}

void opt_save(char *out, size_t n) {
  snprintf(out, n,
           "autostart=%d\nchimes=%d\nmute=%d\nskiptips=%d\nhorsecards=%d\nhorsecodes=%d\nuisize=%d\nwider=%d\n"
           "radar=%d\npanelx=%.0f\npanely=%.0f\n",
           g_auto_start ? 1 : 0, g_chimes ? 1 : 0, sound_muted() ? 1 : 0, g_skip_tips ? 1 : 0, g_horse_cards ? 1 : 0,
           g_horse_codes ? 1 : 0, ui_size(), wm_wider(), g_wild_radar ? 1 : 0, g_panel_ox, g_panel_oy);
}

// Chimes for the start of a race: when the countdown begins, and at the start.
static void race_chimes(void) {
  static uint32_t s_ready, s_go;
  const State *s = &g_st;
  if (s->phase == PH_COUNTDOWN && s_ready != s->race_id) {
    s_ready = s->race_id;
    sound_chime(CHIME_READY);
  }
  int64_t since = host_now() - s->start_at;
  if ((s->phase == PH_COUNTDOWN || s->phase == PH_RACING) && s_go != s->race_id && since >= 0) {
    s_go = s->race_id;
    if (since < 2000) sound_chime(CHIME_GO); // (not for a race that was on when I came)
  }
}

// ---------------------------------------------------------------- host

void host_start(int64_t now) {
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
  hmp_log("mp: %s", msg); // everyone's panel shows the start
}

// Host, in the lobby: with auto-start on, once every racer is ready the race starts by
// itself AUTO_START_MS later (time to bet); anyone not ready any more calls it off.
void host_auto_start(int64_t now) {
  State *s = &g_st;
  int racers = 0, ready = 0;
  for (int i = 0; i < MP_MAX; i++) {
    const Info *p = &g_slot[i].info;
    if (!g_slot[i].used || !p->racer) continue;
    racers++;
    ready += p->ready;
  }
  if (!g_auto_start || s->phase != PH_LOBBY || !racers || ready < racers) {
    g_auto_at = 0;
    s->auto_in = 0;
    return;
  }
  if (!g_auto_at) {
    g_auto_at = now + AUTO_START_MS;
    hmp_log("mp: everyone is ready: the race starts by itself in %d s", AUTO_START_MS / 1000);
  }
  if (now >= g_auto_at) {
    g_auto_at = 0;
    s->auto_in = 0;
    host_start(now);
    return;
  }
  s->auto_in = (uint8_t)((g_auto_at - now + 999) / 1000);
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

  int64_t pool = pool_split(winner, win_horse);
  s->pool = (int32_t)pool;
  s->phase = PH_RESULTS;
  s->phase_end = now + RESULTS_MS;
  char msg[96], wn[32] = "nobody";
  if (winner) horse_name(wn, sizeof wn, winner, win_horse, lanes_of(winner) > 1);
  snprintf(msg, sizeof msg, "race %u over: %s wins, pool $%lld", s->race_id, wn, (long long)pool);
  hmp_log("mp: %s", msg); // everyone's panel shows the winner
}

void host_racing(int64_t now) {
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

// ---------------------------------------------------------------- receiving

void on_pose(const Hdr *h, const uint8_t *body, int len, const uint8_t *raw, int rawlen) {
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
  // at the old track the mod puts the horses out itself (if asked to), so being there
  // with one counts
  if (g_auto_enter && L->course == COURSE_OLD && L->trailer_horse && !g_role_chosen) g_me.racer = 1;
  // ...as many as raced there last time
  if (L->course == COURSE_OLD && L->running && L->own_n > 0 && !g_old_want_set) g_old_want = L->own_n;
  bool lanes_ok = g_me.nh > 0;
  for (int k = 0; k < g_me.nh; k++) lanes_ok &= g_me.lane[k] < L->lanes;
  // still putting horses out of the trailer: not ready until they are all out
  bool placing = g_auto_enter && L->course == COURSE_OLD && L->trailer_horse && L->own_n < g_old_want;
  g_me.ready = g_me.racer && lanes_ok && L->on_track && !L->running && !placing;
  g_me.placing = placing;
  g_me.where = L->on_map ? WHERE_MAP : !L->on_track ? WHERE_ELSEWHERE
               : L->course == COURSE_OLD ? WHERE_OLD : WHERE_TRACK;
  int scene = game_scene();
  if (scene < 0 || !game_scene_name(scene, g_me.place, sizeof g_me.place)) g_me.place[0] = 0;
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
      bool known = ok && genes_to_nibbles(L->lane_genes[lane], g_me.hgenes[k]);
      g_me.hgenes_ok = (uint8_t)(known ? g_me.hgenes_ok | (1u << k) : g_me.hgenes_ok & ~(1u << k));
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
const Place k_places[] = {
    {"Race track", 3190.0f, 3718.0f, 153.0f, 71.0f},
    {"Old track", 4246.0f, 4038.0f, 162.0f, 64.0f},
};
static int g_travel = -1;   // place being travelled to
static int64_t g_travel_ms; // when to drive in

void travel_start(int i) {
  // straight in through the game's own way into a place, where the build is known
  static const char *const k_game_name[] = {"Race Track", "Old Abandoned Track"};
  if (game_scene() == -1 && game_enter_scene(game_scene_find(k_game_name[i]))) {
    hmp_log("mp: went into the %s", k_places[i].label);
    g_travel = -1;
    return;
  }
  uint64_t a;
  if (!cargo_ok() || !scan_resolve(PATH_TRUCK_XY, &a)) {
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
  // (the truck is in the middle of the view: in a wider view the door is nearer it)
  float z = wm_zoom_now();
  if (L->on_map) hmp_click_world(160 + (k_places[g_travel].ex - 160) * z, 90 + (k_places[g_travel].ey - 90) * z);
  g_travel = -1;
}

// Entering horses for the player, only when asked to (Options: Enter horses, or
// HMP_AUTOENTER=1): off, the mod never moves a horse or the truck by itself. At the
// main track a racer with no horse entered is taken to the Paddock, where the mod
// drags a horse from the trailer into the corral (the game's $25 entry, as the player
// would) and goes back to the track. Twice at most per visit to the track; in the
// Paddock it only acts when it brought the player there. At the old track it puts the
// horses on the start line (race_actions).
bool g_auto_enter;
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
  // last time, ready for the next one (when the player asked the mod to enter horses).
  static int64_t s_place_ms;
  bool before_start = s->phase == PH_LOBBY || s->phase == PH_COUNTDOWN ||
                      (s->phase == PH_RACING && my_lane >= 0 && g_started_race != s->race_id);
  int want = my_lane >= 0 ? lanes_of(g_me.id) : g_old_want; // in a race: only its horses
  if (g_auto_enter && g_me.racer && L->course == COURSE_OLD && L->trailer_horse && !L->running && before_start &&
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
        g_repeat_stake = stake;
        g_repeat_on = g_me.bet_on;
        g_repeat_horse = g_me.bet_horse;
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

// The horses on screen: in a race, its lanes; before one, the line-up so far (every
// racer's horses on a start line, in the order the host will give them lanes).
int entries(Entry *e) {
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

const HorsePose *entry_pose(const Entry *e) {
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

Rgba entry_col(const Entry *e) {
  const Info *p = player(e->id);
  if (p && e->h < MY_MAX_HORSES && p->hcol[e->h].a) return p->hcol[e->h];
  const HorsePose *hp = entry_pose(e);
  return hp ? hp->cloth : rgb(120, 120, 120);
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
  else if (p->place[0]) snprintf(out, n, "at %s", place_text(p->place));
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

// ---------------------------------------------------------------- frame

void mp_frame(SDL_Renderer *r, int out_w, int out_h, int win_w, int win_h) {
  g_frame_n++;
  if (out_w > 0) g_out_w = out_w;
  if (out_h > 0) g_out_h = out_h;
  if (win_w > 0) g_win_w = win_w;
  if (win_h > 0) g_win_h = win_h;
  if (g_mode != MODE_OFF) {
    net_tick();
    session_tick();
    if (net_relay_state() == NET_RELAY_FAILED) {
      int e = net_relay_error();
      leave_session(e == NET_RELAY_NO_ROOM ? "no game with that code (check it with the host)"
                    : e == NET_RELAY_FULL  ? "that game is full"
                    : e == NET_RELAY_BUSY  ? "the relay is full, try later"
                    : e == NET_RELAY_NO_NAME ? "cannot find the relay (check relay= in mp.cfg)"
                    : e == NET_RELAY_MANY  ? "too many games from your address on the relay, try later"
                                           : "the relay does not answer");
      g_off_panel = true;
    }
  }
  cfg_tick();
  skip_tips();
  nearby_tick(g_mode == MODE_OFF && g_off_panel && g_tab == TAB_RACE);
  if (g_mode == MODE_OFF) {
    parcels_tick(); // animals from before the game closed, and ones that timed out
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
    race_chimes();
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
  sure_tick();
  panel_frame(r, view);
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
  g_me.id = plat_random32();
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
  parcels_load();
  set_name(name && *name ? name : def);
  const char *relay = getenv("HMP_RELAY");
  if (relay && *relay) snprintf(g_relay_str, sizeof g_relay_str, "%s", relay);
  const char *lane = getenv("HMP_RACE"); // yes: my own horse; N: lane N by hand
  if (lane && *lane) set_racer(lane);
  const char *horses = getenv("HMP_HORSES"); // old track: horses to put out
  if (horses && atoi(horses) >= 1 && atoi(horses) <= MY_MAX_HORSES) {
    g_old_want = atoi(horses);
    g_old_want_set = true;
    g_auto_enter = true; // (tests) the mod puts them out
  }
  const char *mute = getenv("MUTE"); // MUTE=1 (extra copies): no sound, chimes included
  if (mute && !strcmp(mute, "1")) sound_set_muted(true);
  const char *autoenter = getenv("HMP_AUTOENTER"); // 1: the mod enters my horses
  if (autoenter && *autoenter) g_auto_enter = atoi(autoenter) != 0;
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
  } else if (!strcmp(sub, "scene")) { // mp scene: log where I am and the game's locations
    char nm[48];
    int now = game_scene();
    hmp_log("mp: scene %d", now);
    for (int id = 0; id < 40; id++) {
      float x, y;
      if (game_scene_name(id, nm, sizeof nm) && game_scene_xy(id, &x, &y))
        hmp_log("mp:   %2d %-24s %.0f,%.0f%s", id, nm, x, y, id == now ? "  <- here" : "");
      else if (game_scene_name(id, nm, sizeof nm))
        hmp_log("mp:   %2d %s (not on the map)%s", id, nm, id == now ? "  <- here" : "");
    }
  } else if (!strcmp(sub, "enter")) { // mp enter N: go into location N (from the map)
    hmp_log("mp: enter %d: %s", atoi(arg), game_enter_scene(atoi(arg)) ? "done" : "not possible");
  } else if (!strcmp(sub, "go")) { // mp go track | old
    travel_start(!strcmp(arg, "old") ? 1 : 0);
  } else if (!strcmp(sub, "next")) { // host: the results are over, back to the lobby
    g_next_request = true;
  } else if (!strcmp(sub, "mute")) { // mp mute 0|1
    sound_set_muted(atoi(arg) != 0);
  } else if (!strcmp(sub, "chime")) { // mp chime N: play chime N (0 ready, 1 go, 2 trade, 3 chat)
    sound_chime(atoi(arg));
  } else if (!strcmp(sub, "rejoin")) {
    rejoin();
  } else if (!strcmp(sub, "autostart")) { // host: mp autostart 0|1
    g_auto_start = atoi(arg) != 0;
  } else if (!strcmp(sub, "end")) { // host: end the race now, ranked as it stands
    g_end_request = true;
  } else if (!strcmp(sub, "panel")) {
    g_panel = atoi(arg) != 0;
    g_off_panel = g_panel;
  } else if (!strcmp(sub, "chat")) { // mp chat: open the Say bar, as T does
    chat_open();
  } else if (!strcmp(sub, "esc")) { // mp esc: the Escape key, as the mod sees a real one
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.scancode = 41;
    ev.key.key = 27;
    bool used = mp_event(&ev);
    ev.type = SDL_EVENT_KEY_UP;
    mp_event(&ev);
    hmp_log("mp: escape %s", used ? "used by the mod" : "left to the game");
  } else if (!strcmp(sub, "lineup")) { // mp lineup 0|1: the line-up view
    g_lineup = atoi(arg) != 0;
  } else if (!strcmp(sub, "type")) {
    // mp type TEXT | enter | escape | backspace | paste | selectall: as the mod sees a
    // real keyboard (text as the system's text input sends it)
    const char *t = rest + strspn(rest, " ");
    t += strcspn(t, " ");
    t += strspn(t, " ");
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_KEY_DOWN;
    static const struct { const char *name; uint32_t sc, key; uint16_t mod; } keys[] = {
        {"enter", 40, 13, 0}, {"escape", 41, 27, 0}, {"backspace", 42, 8, 0},
        {"paste", 25, 'v', 0x0400}, {"selectall", 4, 'a', 0x0400}};
    bool special = false;
    for (size_t k = 0; k < sizeof keys / sizeof keys[0]; k++)
      if (!strcmp(t, keys[k].name)) {
        ev.key.scancode = keys[k].sc;
        ev.key.key = keys[k].key;
        ev.key.mod = keys[k].mod;
        mp_event(&ev);
        ev.type = SDL_EVENT_KEY_UP;
        mp_event(&ev);
        special = true;
      }
    if (!special) {
      ev.type = SDL_EVENT_TEXT_INPUT;
      ev.text.text = t;
      mp_event(&ev);
    }
  } else if (!strcmp(sub, "wheel")) { // mp wheel DY: the mouse wheel, as the mod sees it
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_WHEEL;
    ev.wheel.y = (float)atof(arg);
    hmp_log("mp: wheel %s %s", arg, mp_event(&ev) ? "used by the mod" : "not used");
  } else if (!strcmp(sub, "move")) { // mp move X Y: the mouse at window X, Y, as the mod sees it
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_MOTION;
    ev.motion.x = (float)atof(arg);
    ev.motion.y = (float)a2;
    mp_event(&ev);
  } else if (!strcmp(sub, "say")) { // mp say TEXT
    const char *t = rest + strspn(rest, " ");
    t += strcspn(t, " ");
    chat_send(t);
  } else if (!strcmp(sub, "wild")) { // mp wild: the wild animals on screen
    wm_debug();
  } else if (!strcmp(sub, "key")) { // mp key C: a letter key, down and up, as the mod sees a real one
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_KEY_DOWN;
    ev.key.key = (uint32_t)(unsigned char)arg[0];
    ev.key.scancode = arg[0] >= 'a' && arg[0] <= 'z' ? 4u + (uint32_t)(arg[0] - 'a') : 0;
    bool used = mp_event(&ev);
    ev.type = SDL_EVENT_KEY_UP;
    mp_event(&ev);
    hmp_log("mp: key %c %s", arg[0], used ? "used by the mod" : "left to the game");
  } else if (!strcmp(sub, "tap")) { // mp tap X Y [right]: a click at window X, Y as the mod sees a real one
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    ev.button.button = strstr(rest, "right") ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
    ev.button.x = (float)atof(arg);
    ev.button.y = (float)a2;
    bool used = mp_event(&ev);
    hmp_log("mp: tap at %s,%d %s", arg, a2, used ? "used by the mod" : "not used");
  } else if (!strcmp(sub, "up")) { // mp up X Y: the left button let go at window X, Y (after mp tap)
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
    ev.button.button = SDL_BUTTON_LEFT;
    ev.button.x = (float)atof(arg);
    ev.button.y = (float)a2;
    mp_event(&ev);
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
  } else if (!strcmp(sub, "skiptips")) { // mp skiptips 0|1
    g_skip_tips = atoi(arg) != 0;
  } else if (!strcmp(sub, "nearby")) { // mp nearby: log the games nearby | mp nearby N: join game N (1..)
    if (atoi(arg) > 0) join_nearby(atoi(arg) - 1);
    for (int i = 0; i < g_nnearby; i++)
      hmp_log("mp: nearby %d: %s's game, %d players, v%d%s%.4s", i + 1, g_nearby[i].b.name, g_nearby[i].b.players,
              g_nearby[i].b.version, g_nearby[i].b.flags & BEACON_RELAY ? ", room " : "", g_nearby[i].b.room);
  } else if (!strcmp(sub, "hover")) { // mp hover X Y: the mod's mouse at X,Y (window), as if moved there
    float k = g_win_w > 0 ? (float)g_out_w / (float)g_win_w : 1;
    g_mouse_x = (float)atof(arg) * k;
    g_mouse_y = (float)a2 * k;
  } else if (!strcmp(sub, "parent")) { // mp parent: as B over the hovered horse
    hmp_log("mp: parent %s", parent_key() ? "set or cleared" : "(no horse under the mouse)");
  } else if (!strcmp(sub, "cards")) { // mp cards 0|1: horse cards on hover
    g_horse_cards = atoi(arg) != 0;
  } else if (!strcmp(sub, "roster")) { // mp roster: log every animal, trailer and places
    static RosterAnimal r[256];
    int n = cargo_roster(r, 256);
    hmp_log("mp: roster %d", n);
    for (int i = 0; i < n; i++) {
      char where[48] = "Trailer";
      if (r[i].place >= 0 && !game_scene_name(r[i].place, where, sizeof where)) snprintf(where, sizeof where, "?");
      hmp_log("mp: roster %d %s (%d): %s %s %d/%d%s", i, where, r[i].place, r[i].a.kind, r[i].a.name, r[i].a.age,
              r[i].a.max_age, r[i].mine ? " mine" : "");
    }
  } else if (!strcmp(sub, "packs")) { // mp packs: check the save of every animal (horse codes)
    static RosterAnimal all[256];
    int n = cargo_roster(all, 256), bad = 0;
    for (int i = 0; i < n; i++) {
      uint8_t g[HORSE_GAME_MAX];
      char nm[16], why[96], hx[3 * 80 + 1] = "";
      int len = cargo_save_of(all[i].a.key, nm, g, (int)sizeof g);
      bool ok = len > 0 && horse_check(g, len, why, sizeof why);
      bad += !ok;
      for (int k = 240, w = 0; k < len && w < 3 * 79; k++) w += snprintf(hx + w, sizeof hx - (size_t)w, "%02x ", g[k]);
      hmp_log("mp: pack %s (%.6s, place %d): %d bytes %s%s | %s", nm, all[i].a.kind, all[i].place, len,
              ok ? "ok" : "BAD: ", ok ? "" : why, hx);
    }
    hmp_log("mp: packs: %d animals, %d bad", n, bad);
  } else if (!strcmp(sub, "cargo")) { // mp cargo: log what is in my truck
    CargoAnimal c[CARGO_MAX];
    int n = cargo_list(c, CARGO_MAX);
    hmp_log("mp: cargo ok=%d, %d animal%s", cargo_ok(), n, n == 1 ? "" : "s");
    for (int i = 0; i < n; i++) {
      char gl[160];
      genes_line(c[i].genes, gl, sizeof gl);
      hmp_log("mp:   %d. %s (%.8s, %d of %d days) key %08x dna %08x%s%s", i + 1, c[i].name, c[i].kind, c[i].age,
              c[i].max_age, c[i].key, cargo_dna(c[i].key), gl[0] ? ", genes: " : "", gl);
    }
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
  } else if (!strcmp(sub, "options")) { // mp options 0|1: the Options tab
    g_tab = atoi(arg) ? TAB_OPTIONS : TAB_RACE;
  } else if (!strcmp(sub, "tab")) { // mp tab race|records|options [subtab]
    g_tab = !strcmp(arg, "records") ? TAB_RECORDS : !strcmp(arg, "options") ? TAB_OPTIONS : TAB_RACE;
    const char *t = rest + strspn(rest, " ");
    t += strcspn(t, " ");
    t += strspn(t, " ");
    t += strcspn(t, " ");
    t += strspn(t, " ");
    static const char *subs[] = {"horses", "bettors", "loans", "trades", "mine"};
    for (int i = 0; i < 5; i++)
      if (!strcmp(t, subs[i])) g_rec_tab = i;
    static const char *osubs[] = {"view", "racing", "ranch"};
    for (int i = 0; i < 3; i++)
      if (!strcmp(t, osubs[i])) g_opt_tab = i;
  } else {
    hmp_log("mp: unknown command '%s'", sub);
  }
  return true;
}
