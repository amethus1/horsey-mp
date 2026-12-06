// What the mod draws over the game: the panel (with its Race, Records and Options
// tabs), the race and line-up view, the inspect card, the race HUD, chat, notices,
// and which box a click or key goes to.
#include "mp_internal.h"
#include "horsecode.h"
#include "profile.h"
#include "map.h"
#include "worldmap.h"

// UI
bool g_panel = true;
float g_panel_box[4]; // the panel as drawn on frame g_panel_frame (UI units)
uint64_t g_panel_frame;
bool g_view_on;
static float g_panel_x0, g_panel_y0, g_panel_x1, g_panel_y1; // output px, last frame
static float g_chat_x0, g_chat_y0, g_chat_x1, g_chat_y1;     // the Say bar while typing
static bool g_click;
float g_click_x, g_click_y; // output px
int g_out_w = 1440, g_out_h = 810, g_win_w = 1440, g_win_h = 810;
float g_cam = 39;

// UI state
bool g_lineup;          // the line-up view is open (before a race)
uint32_t g_hide_race;   // the player left this race's view for their own game
static int g_sel_step;  // arrow keys: the card goes to the next (+1) or last (-1) horse
static bool g_mouse_down; // the left button is held (dragging the scroll bar or panel)
static bool g_scroll_drag;
static float g_scroll_grab; // where on the thumb it was taken (UI units)
float g_panel_ox = -1, g_panel_oy = -1; // dragged panel position (UI units; <0 default)
static bool g_panel_drag, g_panel_moved;  // the title bar is held; it has moved since
static float g_panel_gx, g_panel_gy; // grab offset inside the title bar (UI units)
static float g_panel_dx, g_panel_dy; // where the mouse took it (UI units)
static int64_t g_copied_ms; // a Copy button says "Copied!" for a moment
static const char *g_copied_what;
bool g_sel;             // a horse is picked for its inspect card
uint32_t g_sel_id;
int g_sel_h;
int g_tab;              // the panel's tab: TAB_RACE, TAB_RECORDS, TAB_OPTIONS
int g_rec_tab;          // Records: 0 horses, 1 bettors, 2 loans, 3 trades, 4 my horses
int g_opt_tab;          // Options: 0 View, 1 Racing, 2 Ranch
static float g_scroll, g_scroll_max; // the tab's content, scrolled (UI units)
float g_mouse_x = -1, g_mouse_y = -1; // output px

#define C_BAND rgb(48, 162, 219)  // the game's blue: the panel
#define C_GOLD rgb(232, 168, 32)  // results
#define C_TEAL rgb(18, 150, 140)  // lent
#define C_AMBER rgb(222, 132, 20) // given

static Rgba tint(Rgba c) { // a pale wash of c
  return (Rgba){(uint8_t)(c.r * 0.13f + 255 * 0.87f), (uint8_t)(c.g * 0.13f + 255 * 0.87f),
                (uint8_t)(c.b * 0.13f + 255 * 0.87f), 255};
}

static void toggle_back(uint32_t id, int h) {
  bool mine = g_me.bet_on == id && g_me.bet_horse == h;
  g_me.bet_on = mine ? 0 : id;
  g_me.bet_horse = (uint8_t)h;
  if (!mine && g_me.bet <= 0) g_me.bet = g_me.money >= 5 || g_me.money < 0 ? 5 : g_me.money;
}

static void entry_name(char *out, size_t n, const Entry *en) {
  const Info *p = player(en->id);
  if (p && en->h < MY_MAX_HORSES && p->hname[en->h][0]) snprintf(out, n, "%s", p->hname[en->h]);
  else snprintf(out, n, "Horse %d", en->h + 1);
}

// ---------------------------------------------------------------- notices

// Short notices at the top of the screen, for a few seconds: the mod's notes (errors
// among them), players coming and going, races starting and won.
#define TOAST_N 3
typedef struct {
  char t[128];
  int64_t ms;
  int kind; // 0 news, 1 good, 2 a problem, 3 a race starting (the race view counts it down itself)
} Toast;
static Toast g_toast[TOAST_N]; // newest first

static void toast(int kind, const char *fmt, ...) HMP_PRINTF(2, 3);
static void toast(int kind, const char *fmt, ...) {
  memmove(&g_toast[1], &g_toast[0], sizeof g_toast[0] * (TOAST_N - 1));
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_toast[0].t, sizeof g_toast[0].t, fmt, ap);
  va_end(ap);
  g_toast[0].t[0] = (char)toupper((unsigned char)g_toast[0].t[0]);
  g_toast[0].ms = now_ms();
  g_toast[0].kind = kind;
}

static int note_kind(const char *t) {
  static const char *bad[] = {"could not", "cannot", "need", "would not", "no racer", "failed", "not ", "lost"};
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++)
    if (strstr(t, bad[i])) return 2;
  return strstr(t, "connected") ? 1 : 0;
}

// Each frame: new notes, and changes in who is here and in the race.
static void toast_watch(void) {
  static int64_t seen;
  if (g_note_ms != seen) {
    seen = g_note_ms;
    if (g_note[0]) toast(note_kind(g_note), "%s", g_note);
  }
  static uint32_t ids[MP_MAX];
  static char names[MP_MAX][NAME_LEN];
  static int n = -1; // -1: not in a session yet (the first roster is not news)
  static int phase = -1;
  static uint32_t race;
  const State *s = &g_st;
  if (!in_session()) {
    n = -1;
    phase = -1;
    return;
  }
  if (n >= 0) {
    for (int i = 0; i < s->n; i++) {
      bool old = false;
      for (int k = 0; k < n; k++) old |= ids[k] == s->p[i].id;
      if (!old && s->p[i].id != g_me.id) toast(1, "%.16s joined", s->p[i].name);
    }
    for (int k = 0; k < n; k++) {
      bool still = false;
      for (int i = 0; i < s->n; i++) still |= s->p[i].id == ids[k];
      if (!still) toast(0, "%.16s left", names[k]);
    }
  }
  n = s->n < MP_MAX ? s->n : MP_MAX;
  for (int i = 0; i < n; i++) {
    ids[i] = s->p[i].id;
    snprintf(names[i], sizeof names[i], "%s", s->p[i].name);
  }
  if (phase >= 0 && (s->phase != phase || s->race_id != race)) {
    if (s->phase == PH_COUNTDOWN) {
      toast(3, "Race %u starts in %d seconds", s->race_id, COUNTDOWN_MS / 1000);
    } else if (s->phase == PH_RESULTS) {
      for (int i = 0; i < RACE_LANES; i++)
        if (s->lane_id[i] && s->lane_place[i] == 1) {
          char nm[40];
          horse_name(nm, sizeof nm, s->lane_id[i], s->lane_horse[i], true);
          toast(s->lane_id[i] == g_me.id ? 1 : 0, "Race %u: %s wins!", s->race_id, nm);
        }
    }
  }
  phase = s->phase;
  race = s->race_id;
}

static void draw_toasts(SDL_Renderer *r, bool view) {
  int64_t now = now_ms();
  bool any = false;
  for (int i = 0; i < TOAST_N; i++) any |= g_toast[i].ms && now - g_toast[i].ms < 8000;
  if (!any) return;
  ui_begin(r, g_out_w, g_out_h, false, 0, 0);
  float W = ui_width();
  // clear of the line-up's title and the countdown
  float y = !view ? 6 : g_st.phase == PH_LOBBY ? 46 : 96;
  for (int i = 0; i < TOAST_N; i++) {
    const Toast *t = &g_toast[i];
    int64_t life = t->kind == 2 ? 8000 : 5000, age = now - t->ms;
    if (!t->ms || age >= life) continue;
    if (t->kind == 3 && view && g_st.phase == PH_COUNTDOWN) continue; // the big numbers say it
    float a = age > life - 600 ? (float)(life - age) / 600.0f : 1.0f;
    char cut[128];
    snprintf(cut, sizeof cut, "%s", t->t);
    float tw = ui_text_w(8, cut);
    if (tw > W - 60) tw = W - 60;
    float w = tw + 18, x = (W - w) / 2;
    Rgba side = t->kind == 2 ? C_RED : t->kind == 1 ? C_GREEN : C_BAND;
    side.a = (uint8_t)(255 * a);
    ui_rect(x + 2, y + 2, w, 15, (Rgba){40, 30, 10, (uint8_t)(70 * a)});
    ui_rect(x, y, w, 15, (Rgba){255, 253, 246, (uint8_t)(245 * a)});
    ui_rect(x, y, 4, 15, side);
    Rgba ink = C_INK;
    ink.a = (uint8_t)(255 * a);
    ui_text_fit(x + 10, y + 4, 8, ink, tw, "%s", cut);
    y += 18;
  }
  ui_end();
}

// ---------------------------------------------------------------- boxes over the lanes

// The race view's boxes (the board, the card, the results...), as drawn last frame in UI
// units: the lane under the mouse is not lit, or picked, through them.
#define COVER_N 12
static float g_cover[2][COVER_N][4];
static int g_ncover[2], g_cover_cur;

static void cover_add(float x, float y, float w, float h) {
  int c = g_cover_cur;
  if (ui_dry() || g_ncover[c] >= COVER_N) return;
  float *b = g_cover[c][g_ncover[c]++];
  b[0] = x, b[1] = y, b[2] = x + w, b[3] = y + h;
}

static bool chat_hit(float px, float py);
static bool covered(void) {
  float k = ui_scale(), mx = g_mouse_x / k, my = g_mouse_y / k;
  int p = g_cover_cur ^ 1;
  for (int i = 0; i < g_ncover[p]; i++)
    if (mx >= g_cover[p][i][0] && mx < g_cover[p][i][2] && my >= g_cover[p][i][1] && my < g_cover[p][i][3]) return true;
#define IN(n) (g_mouse_x >= n##_x0 && g_mouse_x < n##_x1 && g_mouse_y >= n##_y0 && g_mouse_y < n##_y1)
  return IN(g_panel) || IN(g_trade) || chat_hit(g_mouse_x, g_mouse_y) || wm_open();
#undef IN
}

// ---------------------------------------------------------------- the inspect card

// The picked horse's card: before a race, big at the top right with the horse drawn
// twice its size; during one, small at the bottom right (clear of the places by the
// post). < and > go through the horses. Returns the bottom of what it drew.
static float card_body(SDL_Renderer *r, const Entry *e, int ne, int lane, float cx, float cy, float cw) {
  const State *s = &g_st;
  const Entry *en = &e[lane];
  const Info *p = player(en->id);
  bool lobby = s->phase == PH_LOBBY;
  Rgba col = entry_col(en);
  // header: lane, < >, close
  ui_text_shadow(cx + 8, cy + 4, 8, rgb(255, 255, 255), "LANE %d OF %d", lane + 1, ne);
  if (ui_button(cx + cw - 58, cy + 2, 16, 12, "<", false, ne > 1)) {
    const Entry *o = &e[(lane + ne - 1) % ne];
    g_sel_id = o->id;
    g_sel_h = o->h;
  }
  if (ui_button(cx + cw - 40, cy + 2, 16, 12, ">", false, ne > 1)) {
    const Entry *o = &e[(lane + 1) % ne];
    g_sel_id = o->id;
    g_sel_h = o->h;
  }
  if (ui_button(cx + cw - 20, cy + 2, 16, 12, "x", false, true)) g_sel = false;
  float x = cx + 10, y = cy + 20, w = cw - 20;
  const HorsePose *hp = entry_pose(en);
  if (lobby) { // a stage: sky, grass, and the horse twice its size, live
    ui_rect(cx + 4, y, cw - 8, 58, rgb(130, 214, 255));
    ui_rect(cx + 4, y + 58, cw - 8, 30, rgb(176, 255, 125));
    ui_rect(cx + 4, y + 82, cw - 8, 1, rgb(217, 219, 48));
    float k = ui_scale();
    if (hp && !ui_dry()) view_horse(r, hp, (cx + cw / 2) * k, (y + 82) * k, 2.0f * k, lane + 1);
    else if (!hp) ui_text(cx + cw / 2 - 30, y + 40, 8, C_DIM, "(not in view)");
    y += 94;
  }
  char nm[32];
  entry_name(nm, sizeof nm, en);
  ui_text_fit(x, y, lobby ? 14 : 11, col, w, "%s", nm);
  y += lobby ? 20 : 15;
  ui_text_fit(x, y, 8, C_INK, w, "%.16s's horse", p ? p->name : "?");
  y += 12;
  if (lobby) {
    if (p && en->h < MY_MAX_HORSES && p->hage[en->h] != 255)
      ui_text_fit(x, y, 8, C_INK, w, "Age %d days (too old at %d)", p->hage[en->h], p->hmax[en->h]);
    else
      ui_text(x, y, 8, C_DIM, "Age not known");
    y += 12;
    // its genes, worked out as the game does: what stands out, as many as fit
    uint8_t card[CARD_GENES];
    genes_from_nibbles(p && en->h < MY_MAX_HORSES ? p->hgenes[en->h] : NULL, p && en->h < MY_MAX_HORSES && (p->hgenes_ok >> en->h & 1), card);
    char tags[CARD_GENES][24], line[96] = "";
    int nt = genes_ready() ? genes_traits(card, tags, CARD_GENES) : 0;
    for (int i = 0; i < nt; i++) {
      char next[96];
      snprintf(next, sizeof next, "%s%s%s", line, i ? ", " : "", tags[i]);
      if (ui_text_w(8, "Genes: ") + ui_text_w(8, next) > w) break;
      snprintf(line, sizeof line, "%s", next);
    }
    if (line[0]) {
      float gw = ui_text(x, y, 8, C_DIM, "Genes: ");
      ui_text(x + gw, y, 8, C_INK, "%s", line);
      if (ui_hover(x, y - 1, w, 11)) {
        char all[200];
        genes_line(card, all, sizeof all);
        ui_tooltip("Its genes, as the game reads them: %s.", all);
      }
      y += 12;
    }
  }
  const Rec *rc = rec_for(en->id, en->h, false);
  if (rc && rc->races) {
    ui_text_fit(x, y, 8, C_INK, w, "%d race%s, %d win%s, %d in the top 3", rc->races, rc->races == 1 ? "" : "s",
                rc->wins, rc->wins == 1 ? "" : "s", rc->podium);
    y += 12;
    if (lobby && rc->best >= 0) {
      ui_text(x, y, 8, C_INK, "Best time %.2fs", rc->best / 60.0);
      y += 12;
    }
  } else {
    ui_text_fit(x, y, 8, C_DIM, w, "No races in my record book yet");
    y += 12;
  }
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
  ui_text_fit(x, y + 1, 8, C_BLUE, w, "%s", st);
  y += 14;
  if (p && p->id != g_me.id) { // trade with its owner, from here as from the map
    char tl[40];
    snprintf(tl, sizeof tl, "Trade with %.16s", p->name);
    float tw = ui_text_w(8, tl) + 12;
    bool busy = trading(g_me.id) || g_me.trade_with;
    if (ui_button(x, y, tw, 14, tl, g_me.trade_with == p->id, !busy)) trade_start(p->id);
    y += 18;
  }
  if (!lobby && s->phase != PH_COUNTDOWN) return y; // bets are closed
  int stake = stake_on(en->id, en->h, !lobby && s->phase != PH_COUNTDOWN);
  bool mine = g_me.bet_on == en->id && g_me.bet_horse == en->h;
  if (ui_button_style(x, y, 70, 15, mine ? "Backed" : "Back it", BTN_PRIMARY, mine, true)) toggle_back(en->id, en->h);
  char od[12];
  odds_text(od, sizeof od, stake, pool_now(false));
  ui_text_fit(x + 78, y + 4, 8, C_DIM, w - 78, "$%d on it, pays %s", stake, od);
  return y + 19;
}

static void draw_card(SDL_Renderer *r, const Entry *e, int ne, int lane) {
  bool lobby = g_st.phase == PH_LOBBY;
  float W = ui_width(), H = ui_height(), cw = 244, cx = W - cw - 8;
  ui_set_dry(true);
  float h = card_body(r, e, ne, lane, cx, 0, cw) + 4;
  ui_set_dry(false);
  float cy = lobby ? 46 : H - h - 6;
  ui_box(cx, cy, cw, h, entry_col(&e[lane]), 16);
  cover_add(cx, cy, cw, h);
  card_body(r, e, ne, lane, cx, cy, cw);
  ui_area(cx, cy, cw, h); // a click on the card stays on the card
}

// ---------------------------------------------------------------- the race view

// While the race runs: a small board in the sky with every horse's progress (the ones
// off screen too), my bet, and Chat.
static void draw_hud(const Entry *e, int ne) {
  const State *s = &g_st;
  float x0 = 8, y0 = 8, w = 226, rowh = 9;
  float h = 15 + rowh * (float)(ne ? ne : 1) + 18;
  ui_box(x0, y0, w, h, C_BAND, 0);
  cover_add(x0, y0, w, h);
  ui_text(x0 + 6, y0 + 4, 8, C_BLUE, "RACE %u", s->race_id);
  char pl[24];
  snprintf(pl, sizeof pl, "pool $%d", pool_now(true));
  ui_text(x0 + w - 6 - ui_text_w(8, pl), y0 + 4, 8, C_DIM, "%s", pl);
  float tx = x0 + 16, tw = w - 30, y = y0 + 15, dot = 5;
  for (int i = 0; i < ne; i++) {
    const HorsePose *hp = entry_pose(&e[i]);
    float p = hp && hp->valid ? hp->progress : 0;
    if (s->lane_frames[i] >= 0) p = 1;
    p = p < 0 ? 0 : p > 1 ? 1 : p;
    bool hov = ui_hover(x0 + 2, y, w - 4, rowh);
    if (hov) ui_rect(x0 + 2, y, w - 4, rowh, (Rgba){255, 240, 190, 200});
    ui_text(x0 + 6, y + 1, 8, C_DIM, "%d", i + 1); // the lane
    ui_rect(tx, y + rowh / 2, tw, 1, rgb(214, 208, 192));
    float dx = tx + p * tw - dot / 2, dy = y + (rowh - dot) / 2;
    bool backed = g_me.bet > 0 && g_me.bet_on == e[i].id && g_me.bet_horse == e[i].h;
    if (backed) ui_rect(dx - 2, dy - 2, dot + 4, dot + 4, C_GREEN); // my bet
    if (e[i].id == g_me.id) ui_rect(dx - 1, dy - 1, dot + 2, dot + 2, C_GOLD); // mine
    ui_rect(dx, dy, dot, dot, entry_col(&e[i]));
    if (hov) {
      char nm[40];
      horse_name(nm, sizeof nm, e[i].id, e[i].h, true);
      ui_tooltip("Lane %d: %s. Click for its card.", i + 1, nm);
    }
    if (ui_area(x0 + 2, y, w - 4, rowh)) { // the row: that horse's card
      g_sel = true;
      g_sel_id = e[i].id;
      g_sel_h = e[i].h;
    }
    y += rowh;
  }
  ui_rect(tx + tw + 1, y0 + 14, 1, rowh * (float)ne + 2, C_INK); // the finish
  y += 4;
  bool bet = g_me.bet_race == s->race_id && g_me.bet > 0 && g_me.bet_on;
  if (bet) {
    char nm[40], od[12];
    horse_name(nm, sizeof nm, g_me.bet_on, g_me.bet_horse, true);
    odds_text(od, sizeof od, stake_on(g_me.bet_on, g_me.bet_horse, true), pool_now(true));
    ui_text_fit(x0 + 6, y + 1, 8, C_INK, w - 72, "$%d on %s, %s", g_me.bet, nm, od);
  } else {
    ui_text(x0 + 6, y + 1, 8, C_DIM, "No bet on this race");
  }
  float cb = ui_text_w(8, "Chat (T)") + 10;
  if (ui_button(x0 + w - cb - 6, y - 1, cb, 12, "Chat (T)", false, in_session())) chat_open();
  ui_area(x0, y0, w, h);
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
    L->mine = e[i].id == g_me.id;
    L->backed = g_me.bet > 0 && g_me.bet_on == e[i].id && g_me.bet_horse == e[i].h;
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
  g_cover_cur ^= 1; // this frame's boxes; the hover goes by last frame's
  g_ncover[g_cover_cur] = 0;
  // the picked horse, and the one under the mouse
  int sel = g_sel ? -1 : -2;
  for (int i = 0; i < ne && g_sel; i++)
    if (e[i].id == g_sel_id && e[i].h == g_sel_h) sel = i;
  if (sel >= 0 && g_sel_step && ne > 1) { // the arrow keys, as < and >
    sel = (sel + ne + g_sel_step) % ne;
    g_sel_id = e[sel].id;
    g_sel_h = e[sel].h;
  }
  g_sel_step = 0;
  if (sel == -1) g_sel = false; // it left
  int hover = -1;
  float band_t[RACE_LANES], band_b[RACE_LANES];
  for (int i = 0; i < ne; i++) {
    view_lane_band(i, ne, &band_t[i], &band_b[i]);
    band_t[i] *= wu;
    band_b[i] *= wu;
    if (ui_hover(0, band_t[i], W, band_b[i] - band_t[i])) hover = i;
  }
  if (covered()) hover = -1; // not through the boxes over the lanes
  if (hover >= 0 && hover != sel) ui_rect(0, band_t[hover], W, band_b[hover] - band_t[hover], (Rgba){255, 255, 255, 60});
  if (sel >= 0) ui_frame(1, band_t[sel], W - 2, band_b[sel] - band_t[sel], 2, rgb(255, 200, 40));

  if (lobby) { // the line-up
    const char *t = "THE LINE-UP";
    ui_box(W / 2 - 150, 4, 300, 36, C_BAND, 0);
    cover_add(W / 2 - 150, 4, 300, 36);
    ui_text((W - ui_text_w(14, t)) / 2, 8, 14, C_INK, "%s", t);
    char sub[96];
    int placing = 0;
    for (int i = 0; i < s->n; i++) placing += s->p[i].racer && s->p[i].placing;
    if (!ne) snprintf(sub, sizeof sub, "No horses on a start line yet");
    else if (placing) snprintf(sub, sizeof sub, "%d horse%s so far, more coming out", ne, ne == 1 ? "" : "s");
    else snprintf(sub, sizeof sub, "%d horse%s. Click one to inspect it.", ne, ne == 1 ? "" : "s");
    ui_text_fit((W - ui_text_w(8, sub)) / 2, 27, 8, C_DIM, 290, "%s", sub);
    float bk = ui_text_w(8, "Back to my game (Esc)") + 12;
    if (ui_button(W - bk - 8, 8, bk, 16, "Back to my game (Esc)", false, true)) g_lineup = false;
    cover_add(W - bk - 8, 8, bk, 16);
    if (g_mode == MODE_HOST) {
      cover_add(W - 128, H - 26, 120, 18);
      int ready = 0;
      for (int i = 0; i < s->n; i++) ready += s->p[i].racer && s->p[i].ready;
      if (ui_button_style(W - 128, H - 26, 120, 18, "Start race", BTN_PRIMARY, false, ready > 0)) g_start_request = true;
    }
  }
  // the host can end the race at any time (top right, clear of the lanes' name tags)
  bool end_btn = s->phase == PH_RACING && g_mode == MODE_HOST;
  if (end_btn) cover_add(W - 86, 8, 78, 16);
  if (!lobby) cover_add(W - ui_text_w(8, "Back to my game (Esc)") - 20 - (end_btn ? 86 : 0), 8, ui_text_w(8, "Back to my game (Esc)") + 12, 16);
  if (end_btn && ui_button_style(W - 86, 8, 78, 16, "End race", BTN_DANGER, false, true)) {
    g_end_request = true;
    hmp_log("mp: the host ended race %u", s->race_id);
  }
  // ... and after it, go on to the next one (once every game has seen the results)
  if (s->phase == PH_RESULTS && g_mode == MODE_HOST) {
    cover_add(W - 128, H - 26, 120, 18);
    bool can = host_now() >= s->phase_end - RESULTS_MS + RESULTS_MIN_MS;
    if (ui_button_style(W - 128, H - 26, 120, 18, "Next race", BTN_PRIMARY, false, can)) g_next_request = true;
  }
  // anyone can go back to their own game during a race or its results (Escape too)
  float bk = ui_text_w(8, "Back to my game (Esc)") + 12;
  if (!lobby && ui_button(W - bk - 8 - (end_btn ? 86 : 0), 8, bk, 16, "Back to my game (Esc)", false, true)) {
    g_hide_race = s->race_id;
    hmp_log("mp: left the view of race %u", s->race_id);
  }
  if (s->phase == PH_RACING) draw_hud(e, ne);
  int64_t to_start = s->start_at - host_now();
  if (s->phase == PH_COUNTDOWN || (s->phase == PH_RACING && to_start > -1000)) {
    char t[16];
    if (to_start > 0) snprintf(t, sizeof t, "%d", (int)((to_start + 999) / 1000));
    else snprintf(t, sizeof t, "GO!");
    // each number pops in big and settles; GO! in gold
    int64_t into = to_start > 0 ? 1000 - (to_start - 1) % 1000 : -to_start; // ms into this one
    float pop = into < 180 ? 1.0f - (float)into / 180.0f : 0;
    float size = 40 + 24 * pop;
    ui_text_shadow((W - ui_text_w(size, t)) / 2, 50 - 12 * pop, size, to_start > 0 ? rgb(255, 255, 255) : rgb(255, 205, 40),
                   "%s", t);
  }
  if (s->phase == PH_RESULTS) {
    int used = ne;
    float bw = 320, bh = 26 + 14.0f * (float)(used > 1 ? used : 1) + 26, bx = (W - bw) / 2;
    float by = used > 4 ? 60 : 110;
    bool second = g_last_stake > 0 && s->pool_to_owner;
    if (second) bh += 12;
    ui_box(bx, by, bw, bh, C_GOLD, 20);
    cover_add(bx, by, bw, bh);
    ui_text_shadow(bx + 10, by + 5, 11, rgb(255, 255, 255), "RACE %u RESULTS", s->race_id);
    float y = by + 26;
    int row = 0;
    for (int place = 1; place <= RACE_LANES; place++)
      for (int i = 0; i < RACE_LANES; i++) {
        if (!s->lane_id[i] || s->lane_place[i] != place) continue;
        char t[32], nm[40];
        horse_name(nm, sizeof nm, s->lane_id[i], s->lane_horse[i], true);
        if (s->lane_frames[i] >= 0) snprintf(t, sizeof t, "%.2fs", s->lane_frames[i] / 60.0);
        else snprintf(t, sizeof t, "did not finish");
        Rgba c = s->lane_id[i] == g_me.id ? C_BLUE : C_INK;
        if (row++ % 2) ui_rect(bx + 4, y - 2, bw - 8, 14, (Rgba){0, 0, 0, 12});
        Rgba pc = place == 1 ? C_BLUE : place == 2 ? C_RED : place == 3 ? C_GREEN : C_DIM;
        ui_pill(bx + 10, y + 1, pc, rgb(255, 255, 255), "%s", place_name(place));
        float tw = ui_text_w(8, t);
        ui_text_fit(bx + 44, y + 1, 8, c, bw - 64 - tw, "%s", nm);
        ui_text(bx + bw - 10 - tw, y + 1, 8, s->lane_frames[i] >= 0 ? c : C_DIM, "%s", t);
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
    float tx = bx + 10, tw = bw - 20;
    if (s->pool_to_owner && wid == g_me.id) {
      ui_text_fit(tx, y, 8, C_GREEN, tw, "Nobody backed your winner: you take the $%d pool!", s->pool);
    } else if (my_bet_won && g_last_payout > g_last_stake) {
      ui_text_fit(tx, y, 8, C_GREEN, tw, "Your bet won $%d from a $%d pool!", g_last_payout, s->pool);
    } else if (my_bet_won) {
      ui_text_fit(tx, y, 8, C_GREEN, tw, "Your horse won! Nobody bet against you: $%d.", g_last_payout);
    } else if (g_last_stake > 0) {
      ui_text(tx, y, 8, C_RED, "You lost your $%d bet.", g_last_stake);
      if (s->pool_to_owner) ui_text_fit(tx, y + 12, 8, C_DIM, tw, "Nobody backed the winner: its owner took the pool.");
    } else if (s->pool_to_owner) {
      ui_text_fit(tx, y, 8, C_DIM, tw, "Nobody backed the winner: its owner took the $%d pool.", s->pool);
    } else {
      ui_text(tx, y, 8, C_DIM, "Betting pool: $%d", s->pool);
    }
  }
  if (sel >= 0) draw_card(r, e, ne, sel);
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
}

// ---------------------------------------------------------------- typing

// A line the player types into (the join code, their name, chat). While one has the
// keyboard, keys go to it and not to the game. Characters come from the system's text
// input (any keyboard layout); a US layout from the keys is the fallback until the
// first text event shows up. Cmd/Ctrl+V pastes, +A selects all, +Backspace clears.
typedef struct {
  char s[64];
  int max;      // longest it may get (< sizeof s)
  bool entered; // Return was pressed: the owner reads s and clears this
  bool all;     // all selected: the next key replaces it
} Field;
static Field *g_focus;
static bool g_text_seen;     // text events arrive: printable keys are left to them
static char g_key_typed;     // fallback: the last character taken from a key, and when
static int64_t g_key_typed_ms;
static bool g_text_started;  // the mod turned the system's text input on

static void field_insert(Field *f, const char *t) {
  int max = f->max > 0 && f->max < (int)sizeof f->s ? f->max : (int)sizeof f->s - 1;
  if (f->all) {
    f->s[0] = 0;
    f->all = false;
  }
  size_t n = strlen(f->s);
  for (; *t && (int)n < max; t++) {
    unsigned char c = (unsigned char)*t;
    if (c >= ' ' && c <= '~') f->s[n++] = (char)c;
  }
  f->s[n] = 0;
}

static Field g_chat_field;
static void chat_paste_code(const char *text);

static void field_paste(Field *f) {
  char *c = SDL_GetClipboardText();
  if (!c) return;
  if (f == &g_chat_field && strstr(c, HORSE_CODE_TAG)) { // a horse code: shared, not typed
    chat_paste_code(c);
    SDL_free(c);
    return;
  }
  for (char *p = c; *p; p++)
    if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
  char *b = c;
  while (*b == ' ') b++;
  size_t n = strlen(b);
  while (n && b[n - 1] == ' ') b[--n] = 0;
  field_insert(f, b);
  SDL_free(c);
}

static void field_draw(float x, float y, float w, Field *f, const char *placeholder) {
  bool on = g_focus == f;
  ui_rect(x, y, w, 14, rgb(255, 255, 255));
  ui_frame(x, y, w, 14, 1, on ? C_BAND : rgb(160, 150, 130));
  bool caret = on && (g_frame_n / 30) % 2 == 0;
  if (f->s[0]) {
    const char *t = f->s; // the end of it, when it is longer than the box
    while (t[1] && ui_text_w(8, t) > w - 10) t++;
    if (f->all && on) ui_rect(x + 2, y + 2, ui_text_w(8, t) + 2, 10, rgb(180, 215, 250));
    ui_text(x + 3, y + 3, 8, C_INK, "%s%s", t, caret && !f->all ? "_" : "");
  } else {
    ui_text_fit(x + 3, y + 3, 8, C_DIM, w - 6, "%s", on ? (caret ? "_" : "") : placeholder);
  }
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

#define MOD_SHIFT 0x0003
#define MOD_CMD 0x0CC0 // Ctrl or Cmd (GUI)

// A key while a field has the keyboard. Always taken.
static void field_key(const SDL_KeyboardEvent *k) {
  if (k->type != SDL_EVENT_KEY_DOWN || !g_focus) return;
  Field *f = g_focus;
  size_t n = strlen(f->s);
  bool cmd = (k->mod & MOD_CMD) != 0;
  if (k->scancode == 42) { // Backspace
    if (f->all || cmd) f->s[0] = 0;
    else if (n) f->s[n - 1] = 0;
    f->all = false;
  } else if (k->scancode == 40 || k->scancode == 88) { // Return, keypad Enter
    f->entered = true;
    f->all = false;
    g_focus = NULL;
  } else if (k->scancode == 41) { // Escape
    f->all = false;
    g_focus = NULL;
  } else if (cmd && k->key == 'v') {
    field_paste(f);
  } else if (cmd && k->key == 'a') {
    f->all = f->s[0] != 0;
  } else if (cmd && k->key == 'c') {
    if (f->s[0]) SDL_SetClipboardText(f->s);
  } else if (!cmd && !g_text_seen) {
    char c = key_char(k->key, (k->mod & MOD_SHIFT) != 0);
    if (c) {
      char t[2] = {c, 0};
      field_insert(f, t);
      g_key_typed = c;
      g_key_typed_ms = now_ms();
    }
  }
}

// Text from the system's text input.
static void field_text(const char *t) {
  if (!g_focus || !t || !*t) return;
  if (!g_text_seen) { // the first one: its key was just taken already
    g_text_seen = true;
    if (t[0] == g_key_typed && !t[1] && now_ms() - g_key_typed_ms < 300) return;
  }
  field_insert(g_focus, t);
}

// ---------------------------------------------------------------- chat

// One line at a time (PK_CHAT, 96 bytes of text, sent until everyone has it), passed
// on by the host. The last lines show at the bottom of the screen for a while, and over
// the sender's truck on the map. T (or Chat on the panel) opens the Say bar, with quick
// shouts. A horse code pasted in the Say bar, or Chat by a horse in Records: Mine,
// shares that horse (PK_SHARE): its line says whose it is and what stands out in its
// genes, with Copy (its code) and Add (a horse born from it joins the trailer).
#define CHAT_LINES 6
#define CHAT_SHOW_MS 12000
#define SHARE_SHOW_MS 60000 // a shared horse stays longer, to have time to take it
typedef struct {
  uint32_t id;
  char who[NAME_LEN + 1];
  char text[CHAT_LEN];
  int64_t ms;
  // a shared horse (glen > 0): its name, its notes, the game's save of it
  uint16_t glen;
  bool added; // Add was pressed for it
  char hname[NAME_LEN];
  char top[56];    // its first notes, for the line ("" not known)
  char notes[200]; // all of them, for the tooltip
  uint8_t game[HORSE_GAME_MAX];
} ChatLine;
static ChatLine g_chat[CHAT_LINES]; // newest first
static Field g_chat_field = {.max = 80};
static const char *k_shouts[] = {"Go go go!", "Nice horse!", "Rematch?", "Ha ha!", "Good race!"};
// the buttons on shared horses' lines, last frame (output px): clicks on them are the chat's
static float g_chat_btn[CHAT_LINES][4];
static int g_nchat_btn;

static bool chat_hit(float px, float py) {
  if (px >= g_chat_x0 && px < g_chat_x1 && py >= g_chat_y0 && py < g_chat_y1) return true;
  for (int i = 0; i < g_nchat_btn; i++)
    if (px >= g_chat_btn[i][0] && px < g_chat_btn[i][2] && py >= g_chat_btn[i][1] && py < g_chat_btn[i][3]) return true;
  return false;
}

void chat_open(void) {
  if (in_session()) g_focus = &g_chat_field;
}

static void chat_add(uint32_t id, const char *who, const char *text) {
  memmove(&g_chat[1], &g_chat[0], sizeof g_chat[0] * (CHAT_LINES - 1));
  ChatLine *c = &g_chat[0];
  memset(c, 0, sizeof *c);
  c->id = id;
  snprintf(c->who, sizeof c->who, "%s", who);
  snprintf(c->text, sizeof c->text, "%s", text);
  c->ms = now_ms();
  hmp_log("chat: %s: %s", c->who, c->text);
}

// What stands out in a checked save's genes: the first two notes, and all of them.
static void share_notes(const uint8_t *g, char *top, size_t tn, char *all, size_t an) {
  top[0] = all[0] = 0;
  if (!genes_ready()) return;
  uint8_t a[GENES_N], b[GENES_N], card[CARD_GENES];
  char t[CARD_GENES][24];
  horse_genes(g, a, b);
  genes_card(a, b, card);
  int n = genes_traits(card, t, CARD_GENES);
  for (int i = 0; i < n && i < 2; i++) snprintf(top + strlen(top), tn - strlen(top), "%s%s", i ? ", " : "", t[i]);
  genes_line(card, all, an);
}

static void chat_share_add(uint32_t id, const char *who, const char *name, const uint8_t *g, int len) {
  char t[CHAT_LEN];
  snprintf(t, sizeof t, "shared %s", name); // (over their truck on the map)
  chat_add(id, who, t);
  ChatLine *c = &g_chat[0];
  snprintf(c->hname, sizeof c->hname, "%s", name);
  c->glen = (uint16_t)len;
  memcpy(c->game, g, (size_t)len);
  share_notes(g, c->top, sizeof c->top, c->notes, sizeof c->notes);
}

void chat_send(const char *text) {
  static int64_t last;
  while (*text == ' ') text++;
  if (!*text || !in_session() || now_ms() - last < 400) return;
  last = now_ms();
  char body[CHAT_LEN] = {0};
  snprintf(body, sizeof body, "%s", text);
  send_sure(0, PK_CHAT, body, sizeof body);
  chat_add(g_me.id, g_me.name, body);
}

// A horse into the chat, for everyone in the game.
static bool share_send(const char *name, const uint8_t *g, int len) {
  static int64_t last;
  static uint8_t body[SHARE_MAX], back[HORSE_GAME_MAX];
  char nm[NAME_LEN], why[120];
  if (!in_session()) {
    toast(2, "Join a game to share a horse in the chat");
    return false;
  }
  if (now_ms() - last < 1000) return false;
  int n = share_pack(name, g, len, body, (int)sizeof body);
  if (!n || !share_unpack(body, n, nm, back, (int)sizeof back, why, sizeof why)) { // (the name, as others see it)
    toast(2, "%s could not be shared", name);
    return false;
  }
  last = now_ms();
  send_sure(0, PK_SHARE, body, (size_t)n);
  chat_share_add(g_me.id, g_me.name, nm, g, len);
  return true;
}

// Text with a horse code, pasted in the Say bar: the horse goes to the chat.
static void chat_paste_code(const char *text) {
  uint8_t g[HORSE_GAME_MAX];
  char name[16], why[120];
  int len = horse_decode(text, name, g, (int)sizeof g, why, sizeof why);
  if (!len) {
    toast(2, "That horse code: %s", why);
    return;
  }
  if (share_send(name, g, len)) g_focus = NULL; // shared: the Say bar closes
}

void on_chat(const Hdr *h, const uint8_t *body, int len) {
  if (len != CHAT_LEN) return;
  char text[CHAT_LEN];
  memcpy(text, body, sizeof text);
  text[CHAT_LEN - 1] = 0;
  for (char *p = text; *p; p++)
    if ((unsigned char)*p < ' ' || (unsigned char)*p > '~') *p = '?';
  const Info *p = player(h->from);
  chat_add(h->from, p ? p->name : "someone", text);
  sound_chime(CHIME_CHAT);
}

void on_share(const Hdr *h, const uint8_t *body, int len) {
  static uint8_t g[HORSE_GAME_MAX];
  char nm[NAME_LEN], why[120];
  int n = share_unpack(body, len, nm, g, (int)sizeof g, why, sizeof why);
  if (!n) return; // (the session checked it already)
  const Info *p = player(h->from);
  chat_share_add(h->from, p ? p->name : "someone", nm, g, n);
  sound_chime(CHIME_CHAT);
}

// Their last line, while it is fresh ("" none).
const char *chat_recent(uint32_t id) {
  for (int i = 0; i < CHAT_LINES; i++)
    if (g_chat[i].id == id && g_chat[i].ms && now_ms() - g_chat[i].ms < 6000) return g_chat[i].text;
  return "";
}

// Each frame: a line typed in the Say bar goes out.
static void chat_update(void) {
  if (g_chat_field.entered) {
    g_chat_field.entered = false;
    chat_send(g_chat_field.s);
    g_chat_field.s[0] = 0;
  }
}

static float copy_w(void);
static bool copy_button(float x, float y, const char *what, bool enabled);
static bool add_horse_raw(const char *name, const uint8_t *g, int len, const char *from);

// A shared horse's line: who, the horse (its genes by the mouse), what stands out, then
// Copy and Add. Returns its width.
static float share_line(ChatLine *c, float x, float y, float maxw) {
  float cw = copy_w(), aw = ui_text_w(8, "Added") + 10, bw = cw + 3 + (g_horse_codes ? aw + 3 : 0);
  float tw = maxw - bw - 6;
  if (tw < 60) tw = 60;
  float nx = x + ui_text(x, y, 8, c->id == g_me.id ? C_GREEN : C_BLUE, "%s", c->who);
  nx += ui_text(nx, y, 8, C_INK, " shared ");
  float hx = nx, hw = ui_text_w(8, c->hname);
  if (hx + hw > x + tw) hw = x + tw - hx;
  ui_text_fit(hx, y, 8, C_INK, hw, "%s", c->hname);
  ui_rect(hx, y + 9, hw, 1, C_INK);
  float ex = hx + hw;
  if (c->top[0] && ex + 20 < x + tw) {
    char t[64];
    snprintf(t, sizeof t, "(%s)", c->top);
    float w = ui_text_w(8, t) + 4;
    if (ex + w > x + tw) w = x + tw - ex;
    ui_text_fit(ex + 4, y, 8, C_DIM, w - 4, "%s", t);
    ex += w;
  }
  if (ui_hover(hx, y - 2, hw, 12))
    ui_tooltip("%s, shared by %s. Genes: %s.", c->hname, c->who, c->notes[0] ? c->notes : "not known (no genes.xml)");
  float bx = ex + 6, by = y - 2;
  static char s_what[40]; // copy_button compares it later
  char what[40];
  snprintf(what, sizeof what, "chat:%lld", (long long)c->ms);
  if (copy_button(bx, by, what, true)) {
    char code[HORSE_CODE_MAX + 1];
    if (horse_encode(c->hname, c->game, c->glen, code, sizeof code) && SDL_SetClipboardText(code)) {
      snprintf(s_what, sizeof s_what, "%s", what);
      g_copied_ms = now_ms();
      g_copied_what = s_what;
      toast(1, "%s's code is copied: paste it anywhere", c->hname);
    } else {
      toast(2, "Could not copy %s's code", c->hname);
    }
  }
  if (ui_hover(bx, by, cw, 13)) ui_tooltip("Copies %s's code, to paste anywhere (a chat, or Paste a code).", c->hname);
  float k = ui_scale();
  if (g_nchat_btn < CHAT_LINES) {
    float *r = g_chat_btn[g_nchat_btn++];
    r[0] = bx * k, r[1] = by * k, r[2] = (bx + bw) * k, r[3] = (by + 13) * k;
  }
  if (g_horse_codes) {
    if (ui_button(bx + cw + 3, by, aw, 13, c->added ? "Added" : "Add", false, !c->added) &&
        add_horse_raw(c->hname, c->game, c->glen, c->who))
      c->added = true;
    if (ui_hover(bx + cw + 3, by, aw, 13))
      ui_tooltip("A horse born from %s's genes joins your trailer (%s keeps theirs).", c->hname, c->who);
  }
  return bx + bw - x;
}

// The chat lines at the bottom of the screen, and the Say bar while typing (T).
static void draw_chat(SDL_Renderer *r, bool click) {
  g_chat_x0 = g_chat_y0 = g_chat_x1 = g_chat_y1 = 0;
  g_nchat_btn = 0;
  bool typing = g_focus == &g_chat_field;
  int64_t now = now_ms();
  int show = 0;
  for (int i = 0; i < CHAT_LINES; i++)
    if (g_chat[i].ms && (typing || now - g_chat[i].ms < (g_chat[i].glen ? SHARE_SHOW_MS : CHAT_SHOW_MS))) show = i + 1;
  if (!show && !typing) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, click, g_click_x, g_click_y);
  float W = ui_width(), bw = 18; // wide enough for every quick shout
  for (size_t i = 0; i < sizeof k_shouts / sizeof k_shouts[0]; i++) bw += ui_text_w(8, k_shouts[i]) + 11;
  if (bw < 330) bw = 330;
  float x = 100, y = ui_height() - 24;
  if (g_panel_x1 > 0) x = g_panel_x1 / ui_scale() + 10; // beside the open panel, not over it
  if (x + bw > W - 6) x = W - 6 - bw > 6 ? W - 6 - bw : 6;
  if (typing) { // the bar: quick shouts, then the line and Send
    float bx0 = x - 6, by0 = y - 22, bh = 42;
    ui_box(bx0, by0, bw, bh, C_BAND, 0);
    float sx = x;
    for (size_t i = 0; i < sizeof k_shouts / sizeof k_shouts[0]; i++) {
      float sw = ui_text_w(8, k_shouts[i]) + 8;
      if (sx + sw > bx0 + bw - 4) break;
      if (ui_button(sx, by0 + 4, sw, 13, k_shouts[i], false, true)) {
        chat_send(k_shouts[i]);
        g_focus = NULL;
      }
      sx += sw + 3;
    }
    ui_text(x, y + 3, 8, C_DIM, "Say");
    field_draw(x + 24, y, bw - 84, &g_chat_field, "");
    if (ui_button_style(x + bw - 56, y, 44, 14, "Send", BTN_PRIMARY, false, g_chat_field.s[0] != 0)) {
      g_chat_field.entered = true;
      g_focus = NULL;
    }
    if (ui_hover(x + 24, y, bw - 84, 14) && g_horse_codes)
      ui_tooltip("Paste a horse code here (it starts %s) to share that horse with everyone.", HORSE_CODE_TAG);
    ui_area(bx0, by0, bw, bh); // a click in the bar stays in it
    g_chat_x0 = bx0 * ui_scale();
    g_chat_y0 = by0 * ui_scale();
    g_chat_x1 = (bx0 + bw) * ui_scale();
    g_chat_y1 = (by0 + bh) * ui_scale();
    y = by0 - 2;
  }
  for (int i = 0; i < show; i++) {
    ChatLine *c = &g_chat[i];
    float maxw = W - x - 10;
    if (c->glen) { // a shared horse: a little taller, for its buttons
      y -= 15;
      float w = ui_text_w(8, c->who) + ui_text_w(8, " shared ") + ui_text_w(8, c->hname) + 10 + copy_w() +
                (g_horse_codes ? ui_text_w(8, "Added") + 13 : 0) + (c->top[0] ? ui_text_w(8, c->top) + 14 : 0);
      if (w > maxw) w = maxw;
      ui_rect(x - 4, y - 3, w + 8, 15, (Rgba){252, 250, 240, 225});
      share_line(c, x, y, maxw);
      continue;
    }
    y -= 13;
    char line[160];
    snprintf(line, sizeof line, "%s: %s", c->who, c->text);
    float w = ui_text_w(8, line);
    if (w > maxw) w = maxw;
    ui_rect(x - 4, y - 2, w + 8, 12, (Rgba){252, 250, 240, 210});
    float nw = ui_text(x, y, 8, c->id == g_me.id ? C_GREEN : C_BLUE, "%s:", c->who);
    ui_text_fit(x + nw + 4, y, 8, C_INK, w - nw - 4, "%s", c->text);
  }
  ui_end();
}

// Not in a session: my name, and hosting or joining a game (the Play tab); Records and
// Options work offline too.
static Field g_name_field = {.max = NAME_LEN - 1}, g_join_field = {.max = 40}, g_relay_field = {.max = 63};
bool g_off_panel; // the panel is closed until the player opens it (Tab)

// A field that shows a setting: the setting while nobody edits it, and true once an edit
// is done (Return, or the keyboard went elsewhere, say to a click on Host).
static bool setting_field(Field *f, bool *editing, const char *value) {
  if (ui_dry()) return false;
  bool focus = g_focus == f, done = f->entered || (*editing && !focus);
  f->entered = false;
  *editing = focus;
  if (!focus && !done) snprintf(f->s, sizeof f->s, "%s", value);
  return done;
}

static void name_commit(void) {
  if (g_name_field.s[0] && strcmp(g_name_field.s, g_me.name)) {
    set_name(g_name_field.s);
    cfg_save();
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
  if (host_lost()) {
    snprintf(t, tn, "Lost touch with the host");
    snprintf(hint, hn, "Press Rejoin (it may have restarted), or wait.");
    *col = C_RED;
    return;
  }
  if (!in_session()) {
    if (now_ms() - g_joined_ms < 4000) { // the first answer takes a moment
      snprintf(t, tn, "Connecting to %s...", g_host_str);
      *col = C_BLUE;
    } else {
      snprintf(t, tn, "Still joining %s...", g_host_str);
      snprintf(hint, hn, "Is the host's game running, and the code right?");
      *col = C_RED;
    }
    return;
  }
  if (s->phase == PH_LOBBY && s->auto_in) {
    snprintf(t, tn, "Everyone is ready: the race starts in %d s", s->auto_in);
    snprintf(hint, hn, "Bets close when it starts.");
    *col = C_GREEN;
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

float separator(float x, float y, float w) {
  ui_rect(x, y + 3, w, 1, rgb(214, 208, 192));
  return y + 8;
}

static void copy_text(const char *what, const char *text) {
  if (SDL_SetClipboardText(text)) {
    toast(1, "Copied %s %s", what, text);
    g_copied_ms = now_ms();
    g_copied_what = what;
  } else {
    toast(2, "Could not copy the %s", what);
  }
}

// A Copy button, which says "Copied!" (green) for a moment after. copy_w() wide.
static float copy_w(void) { return ui_text_w(8, "Copied!") + 8; }
static bool copy_button(float x, float y, const char *what, bool enabled) {
  bool just = g_copied_what && !strcmp(g_copied_what, what) && now_ms() - g_copied_ms < 1500;
  float w = copy_w();
  bool hit = ui_button(x, y, w, 13, just ? "" : "Copy", false, enabled);
  if (just) ui_text(x + (w - ui_text_w(8, "Copied!")) / 2, y + 3, 8, C_GREEN, "Copied!");
  return hit;
}

// Header bar action buttons, right-aligned (online and offline); Map and ? only when
// they fit right of left (the end of the title).
static void header_buttons(float x, float y, float w, bool online, float left) {
  float rx = x + w;
  float hw = ui_text_w(8, "Hide") + 10;
  rx -= hw;
  if (ui_button(rx, y + 3, hw, 12, "Hide", false, true)) {
    if (online) g_panel = false;
    else g_off_panel = false;
  }
  if (ui_hover(rx, y + 3, hw, 12)) ui_tooltip("Hide the panel (Tab).");
  if (online) {
    float cw = ui_text_w(8, "Chat") + 10;
    rx -= cw + 4;
    if (ui_button(rx, y + 3, cw, 12, "Chat", false, in_session())) chat_open();
    if (ui_hover(rx, y + 3, cw, 12)) ui_tooltip("Open chat (T).");
  }
  const char *snd = sound_muted() ? "Muted" : "Sound";
  float sw = ui_text_w(8, "Muted") + 10;
  rx -= sw + 4;
  if (ui_button(rx, y + 3, sw, 12, snd, sound_muted(), true)) sound_set_muted(!sound_muted());
  if (ui_hover(rx, y + 3, sw, 12))
    ui_tooltip(sound_muted() ? "The game is muted. Click for sound." : "Click to mute the game (and the chimes).");
  float mw = ui_text_w(8, "Map") + 10;
  if (rx - mw - 4 < left) return;
  rx -= mw + 4;
  if (ui_button(rx, y + 3, mw, 12, "Map", wm_open(), wm_available())) wm_toggle();
  if (ui_hover(rx, y + 3, mw, 12))
    ui_tooltip(wm_available() ? "World map (M): places, wild animals and friends. Click a place to travel, right-click for a waypoint."
                              : "The world map is not known in this game build.");
  float qw = 14;
  if (rx - qw - 4 < left) return;
  rx -= qw + 4;
  ui_button(rx, y + 3, qw, 12, "?", false, true);
  if (ui_hover(rx, y + 3, qw, 12))
    ui_tooltip("Shortcuts: Tab panel, M world map, T chat, B over a horse for foal preview, Wheel zooms map, Esc close. Drag this bar to move the panel.");
}

// The top of the panel, the same on every tab: title, me and my money, how others
// join, what to do now, the tabs. Returns where the tab's content starts.
static float panel_top(float x0, float y0, float pw) {
  float x = x0 + 8, w = pw - 16, y = y0;
  float tw0 = ui_text_shadow(x, y + 5, 10, rgb(255, 255, 255), "HORSEY MP");
  header_buttons(x, y, w, true, x + tw0 + 4);
  y += 23;
  char money[24] = "";
  if (g_me.money >= 0) snprintf(money, sizeof money, "$%d", g_me.money);
  float mw = ui_text_w(9, money);
  // me, and how I am connected
  const char *conn = g_mode == MODE_HOST ? "hosting" : g_mode == MODE_OFF ? "offline" : in_session() ? "joined" : "joining";
  Rgba cc = g_mode == MODE_OFF || (g_mode == MODE_CLIENT && !in_session()) ? C_RED : C_GREEN;
  float cw1 = ui_text_w(8, conn) + 10;
  float nw = ui_text_fit(x, y, 9, C_INK, w - mw - cw1 - 14, "%s", g_me.name);
  ui_rect(x + nw + 6, y + 2, 5, 5, cc);
  ui_text(x + nw + 14, y + 1, 8, C_DIM, "%s", conn);
  if (money[0]) ui_text(x + w - mw, y, 9, C_GREEN, "%s", money);
  y += 14;
  // how others join; leaving
  int rs = net_relay_state();
  float right = x + w - 44; // the Leave button
  if (g_mode == MODE_HOST && rs == NET_RELAY_READY) {
    float tw = ui_text(x, y + 3, 8, C_DIM, "Room code");
    float cw = ui_text(x + tw + 6, y + 1, 11, C_BLUE, "%s", net_relay_code());
    if (copy_button(x + tw + cw + 12, y, "room code", true)) copy_text("room code", net_relay_code());
  } else if (g_mode == MODE_HOST && rs == NET_RELAY_WAITING) {
    ui_text_fit(x, y + 3, 8, C_DIM, right - x - 4, "Getting a room code from the relay...");
  } else if (g_mode == MODE_HOST) {
    char ip[64], addr[96];
    net_lan_ip(ip, sizeof ip);
    snprintf(addr, sizeof addr, "%s:%d", ip[0] ? ip : "?", net_port());
    // the whole address must show: shorten the label, or drop it, to make room
    float room = right - copy_w() - 10 - x, aw = ui_text_w(8, addr);
    const char *label = ui_text_w(8, "Nearby join") + 4 + aw <= room ? "Nearby join"
                        : ui_text_w(8, "Join at") + 4 + aw <= room ? "Join at" : "";
    float tw = label[0] ? ui_text(x, y + 3, 8, C_DIM, "%s", label) + 4 : 0;
    ui_text_fit(x + tw, y + 3, 8, C_INK, room - tw, "%s", addr);
    if (copy_button(right - copy_w() - 4, y, "address", ip[0] != 0)) copy_text("address", addr);
  } else {
    if (ui_text_w(8, "In ") + ui_text_w(8, g_host_str) <= right - x - 4)
      ui_text(x, y + 3, 8, C_DIM, "In %s", g_host_str);
    else
      ui_text_fit(x, y + 3, 8, C_DIM, right - x - 4, "%s", g_host_str);
  }
  if (ui_button_style(right, y, 44, 13, "Leave", BTN_DANGER, false, true)) leave_session("left the session");
  if (host_lost()) { // the host has gone quiet: one click to join again
    float rw = ui_text_w(8, "Rejoin") + 12;
    if (ui_button_style(right - rw - 4, y, rw, 13, "Rejoin", BTN_PRIMARY, false, true)) rejoin();
  }
  y += 18;
  // what now: a coloured note
  char t[80], hint[96];
  Rgba sc;
  status_line(t, sizeof t, hint, sizeof hint, &sc);
  float bh = hint[0] ? 29 : 18;
  ui_rect(x - 2, y, w + 4, bh, tint(sc));
  ui_rect(x - 2, y, 3, bh, sc);
  ui_text_fit(x + 5, y + 4, 10, sc, w - 8, "%s", t);
  if (hint[0]) ui_text_fit(x + 5, y + 17, 8, C_DIM, w - 8, "%s", hint);
  y += bh + 5;
  // the tabs
  static const char *tabs[] = {"Race", "Records", "Options"};
  float tw = (w - 8) / 3;
  for (int i = 0; i < 3; i++)
    if (ui_button_style(x + (tw + 4) * (float)i, y, tw, 15, tabs[i], BTN_TAB, g_tab == i, true) && g_tab != i) {
      g_tab = i;
      g_scroll = 0;
    }
  y += 17;
  ui_rect(x0 + 1, y, pw - 2, 1, rgb(214, 208, 192));
  return y + 5;
}

// Race: racing or watching, getting there, the horses, my bet, the host's buttons.
// My trailer's horses with 2 days or fewer left, in one line ("" none). Read once a second.
static const char *old_horses(void) {
  static char line[160];
  static uint64_t at;
  if (at && g_frame_n - at < 60) return line;
  at = g_frame_n;
  line[0] = 0;
  CargoAnimal c[CARGO_MAX];
  int n = cargo_list(c, CARGO_MAX), len = 0, shown = 0;
  for (int i = 0; i < n && len < (int)sizeof line - 40; i++) {
    if (strcmp(c[i].kind, "Horse") || c[i].age == 255 || c[i].max_age == 255) continue;
    int left = c[i].max_age - c[i].age;
    if (left > 2) continue;
    len += snprintf(line + len, sizeof line - (size_t)len, "%s%s (%s)", shown++ ? ", " : "", c[i].name,
                    left <= 0 ? "last day" : left == 1 ? "1 day left" : "2 days left");
  }
  return line;
}

// A warning when a horse in the trailer is near the end of its days.
static float old_warning(float x, float y, float w) {
  const char *old = old_horses();
  if (!old[0]) return y;
  ui_text_fit(x, y, 8, C_RED, w, "Getting old: %s", old);
  if (ui_hover(x, y - 2, w, 11))
    ui_tooltip("These horses in your trailer have 2 days or fewer left: %s. Options: Keep horses young stops ageing.", old);
  return y + 12;
}

// Go to: the two tracks, and (More places) every place this save knows, straight in
// through the game's own way into a place, truck, trailer and horses with you. From
// the map only.
static bool g_places_open;
static int place_cmp(const void *a, const void *b) { return strcmp((const char *)a + 4, (const char *)b + 4); }
static float goto_rows(float x, float y, float w) {
  ui_text(x, y + 3, 8, C_DIM, "Go to");
  float bx = x + 78;
  for (int i = (int)(sizeof k_places / sizeof k_places[0]) - 1; i >= 0; i--) {
    float bw = ui_text_w(8, k_places[i].label) + 14;
    if (ui_button_style(bx, y, bw, 14, k_places[i].label, BTN_PRIMARY, false, true)) travel_start(i);
    bx += bw + 4;
  }
  const char *more = g_places_open ? "Fewer" : "More...";
  float mw = ui_text_w(8, "More...") + 12;
  if (bx + mw <= x + w && ui_button(bx, y, mw, 14, more, g_places_open, true)) g_places_open = !g_places_open;
  y += 18;
  if (!g_places_open) return y;
  // the places, by name (read again now and then: a new one can open up)
  typedef struct {
    int32_t id;
    char name[28];
  } Spot;
  static Spot spot[40];
  static int n;
  static uint64_t read_at;
  if (!read_at || g_frame_n - read_at > 120) {
    read_at = g_frame_n;
    n = 0;
    for (int id = 0; id < 40; id++) {
      char nm[28];
      if (!game_scene_name(id, nm, sizeof nm) || !nm[0]) continue;
      if (!strcmp(nm, "Race Track") || !strcmp(nm, "Old Abandoned Track")) continue; // (above)
      spot[n].id = id;
      snprintf(spot[n].name, sizeof spot[n].name, "%s", nm);
      n++;
    }
    qsort(spot, (size_t)n, sizeof spot[0], place_cmp);
  }
  if (!n) {
    ui_text_fit(x, y, 8, C_DIM, w, "The places are not known in this game build.");
    return y + 12;
  }
  float cw = (w - 8) / 3;
  for (int i = 0; i < n; i++) {
    float px = x + (cw + 4) * (float)(i % 3), py = y + 16.0f * (float)(i / 3);
    if (ui_button(px, py, cw, 14, spot[i].name, false, true)) {
      if (game_scene() == -1 && game_enter_scene(spot[i].id)) {
        hmp_log("mp: went into %s", spot[i].name);
        g_places_open = false;
      } else {
        toast(2, "Could not go to %s from here", spot[i].name);
      }
    }
  }
  return y + 16.0f * (float)((n + 2) / 3) + 2;
}

static float panel_race(float x, float y, float w) {
  State *s = &g_st;
  const LocalRace *L = race_local();
  bool lobby = s->phase == PH_LOBBY;
  bool locked = s->phase == PH_RACING || s->phase == PH_RESULTS;
  float lh = 13;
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
  if (g_auto_enter && g_me.racer && L->course == COURSE_OLD && L->on_track) { // how many the mod puts out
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
  y = old_warning(x, y, w);
  if (L->on_map && lobby) { // travel: truck, trailer and horses
    y = goto_rows(x, y, w);
  }
  Entry e[RACE_LANES];
  int ne = entries(e);
  if (lobby && in_session()) {
    char l[48] = "See the line-up";
    if (g_lineup) snprintf(l, sizeof l, "Back to my game");
    else if (ne) snprintf(l, sizeof l, "See the line-up (%d horse%s)", ne, ne == 1 ? "" : "s");
    if (ui_button_style(x, y, w, 15, l, BTN_PRIMARY, g_lineup, ne > 0 || g_lineup)) {
      g_lineup = !g_lineup;
      g_cam = 39;
    }
    y += 20;
  } else if (in_session()) { // a race is on: watch it, or go back to the game
    bool hidden = g_hide_race == s->race_id;
    const char *l = hidden ? (s->phase == PH_RESULTS ? "See the results" : "Watch the race") : "Back to my game";
    if (ui_button_style(x, y, w, 15, l, BTN_PRIMARY, !hidden, true)) {
      g_hide_race = hidden ? 0 : s->race_id;
      g_cam = 39;
    }
    y += 20;
  }

  // the horses: in the line-up, or in the race
  if (lobby) ui_text(x, y, 9, C_INK, "LINE-UP");
  else ui_text(x, y, 9, C_INK, "RACE %u", s->race_id);
  int pool = locked ? s->pool : pool_now(false);
  if (s->phase == PH_RACING) pool = pool_now(true);
  char pl[24];
  snprintf(pl, sizeof pl, "pool $%d", pool);
  ui_text(x + w - ui_text_w(8, pl), y + 1, 8, C_DIM, "%s", pl);
  y += 13;
  if (ne) { // column names
    Rgba hc = rgb(150, 145, 135);
    ui_text(x + 12, y, 8, hc, "Horse");
    ui_text(x + 78, y, 8, hc, "Owner");
    ui_text(x + 120, y, 8, hc, "Status");
    ui_text(x + 166, y, 8, hc, "Stake");
    if (s->phase != PH_RESULTS) ui_text(x + 207, y, 8, hc, "Pays");
    y += 10;
  }
  for (int i = 0; i < ne; i++) {
    const Info *p = player(e[i].id);
    Rgba col = entry_col(&e[i]);
    bool sel = g_sel && g_sel_id == e[i].id && g_sel_h == e[i].h;
    bool hov = ui_hover(x - 2, y - 2, w - 48, 13);
    if (sel) ui_rect(x - 2, y - 2, w + 4, 13, (Rgba){255, 220, 120, 190});
    else if (hov) ui_rect(x - 2, y - 2, w + 4, 13, (Rgba){255, 240, 190, 170});
    else if (i % 2) ui_rect(x - 2, y - 2, w + 4, 13, (Rgba){0, 0, 0, 11});
    ui_rect(x, y, 8, 8, col);
    char nm[24];
    entry_name(nm, sizeof nm, &e[i]);
    ui_text_fit(x + 12, y, 8, e[i].id == g_me.id ? C_BLUE : C_INK, 62, "%s", nm);
    ui_text_fit(x + 78, y, 8, C_DIM, 38, "%s", p ? p->name : "?");
    // status, as a coloured label
    if (lobby) {
      bool ready = p && p->ready, coming = p && p->placing;
      ui_pill(x + 120, y, ready ? C_GREEN : coming ? C_BLUE : rgb(160, 155, 145), rgb(255, 255, 255), "%s",
              ready ? "ready" : coming ? "coming" : "busy");
    } else if (s->phase == PH_RESULTS) {
      int pl2 = s->lane_place[i];
      bool fin = s->lane_frames[i] >= 0;
      Rgba pc = !fin ? rgb(160, 155, 145) : pl2 == 1 ? C_BLUE : pl2 == 2 ? C_RED : pl2 == 3 ? C_GREEN : C_DIM;
      ui_pill(x + 120, y, pc, rgb(255, 255, 255), "%s", fin ? place_name(pl2) : "DNF");
    } else {
      ui_text(x + 120, y, 8, C_DIM, "lane %d", i + 1);
    }
    int stake = s->phase == PH_RESULTS && g_lane_stake_race == s->race_id && i < RACE_LANES
                    ? g_lane_stake[i] : stake_on(e[i].id, e[i].h, locked);
    ui_text(x + 166, y, 8, stake ? C_INK : C_DIM, "$%d", stake);
    if (s->phase != PH_RESULTS) {
      char od[12];
      odds_text(od, sizeof od, stake, pool);
      ui_text(x + 207, y, 8, stake ? C_GREEN : C_DIM, "%s", od);
      if (stake && ui_hover(x + 205, y - 2, 34, 12))
        ui_tooltip("If it wins, every $1 bet on it pays back about $%.2f (the whole pool shared by its backers).",
                   (double)pool / stake);
    }
    bool mine = g_me.bet_on == e[i].id && g_me.bet_horse == e[i].h;
    if (ui_button_style(x + w - 46, y - 2, 46, 12, mine ? "Backed" : "Back", BTN_PRIMARY, mine, lobby || s->phase == PH_COUNTDOWN))
      toggle_back(e[i].id, e[i].h);
    else if (ui_area(x, y - 2, w - 50, 12)) { // the row itself: inspect the horse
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
      if (p->where == WHERE_ELSEWHERE && p->place[0]) {
        ui_text_fit(x + 12, y, 8, C_DIM, w - 12, "%.10s: at %s", p->name, place_text(p->place));
        y += lh;
        continue;
      }
      ui_text_fit(x + 12, y, 8, C_DIM, w - 12, "%.10s: %s", p->name, where);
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
    ui_text_fit(x, y, 8, C_DIM, w, "Watching: %s", watchers);
    y += lh;
  }
  if (s->n > 1) { // trade with anyone here (also a click on their truck on the map)
    float tx = x + ui_text(x, y + 3, 8, C_DIM, "Trade with") + 6;
    bool busy = trading(g_me.id) || g_me.trade_with;
    for (int i = 0; i < s->n; i++) {
      const Info *p = &s->p[i];
      if (p->id == g_me.id) continue;
      float bw = ui_text_w(8, p->name) + 10;
      if (tx + bw > x + w) {
        tx = x + 58;
        y += 15;
      }
      if (ui_button(tx, y, bw, 13, p->name, g_me.trade_with == p->id, !busy)) trade_start(p->id);
      tx += bw + 3;
    }
    y += 17;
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
  if (ui_button(x + 252, y, 24, 14, "0", false, can_bet && g_me.bet > 0)) g_me.bet = 0;
  if (!ui_dry() && g_me.money >= 0 && g_me.bet > g_me.money && g_me.bet_race == 0) g_me.bet = g_me.money;
  y += 18;
  if (g_me.bet > 0 && g_me.bet_on) {
    char nm[48];
    horse_name(nm, sizeof nm, g_me.bet_on, g_me.bet_horse, true);
    ui_text_fit(x, y, 8, C_INK, w, "on %s%s", nm, g_me.bet_race ? "" : ", taken at the start");
    if (s->phase != PH_RESULTS) {
      // what it would pay now: my stake's share of the pool, if this horse wins
      bool counted = false; // is my stake in the host's state yet?
      for (int i = 0; i < s->n; i++)
        if (s->p[i].id == g_me.id) counted = s->p[i].bet_on == g_me.bet_on && s->p[i].bet_horse == g_me.bet_horse && s->p[i].bet == g_me.bet;
      int on = stake_on(g_me.bet_on, g_me.bet_horse, locked) + (counted ? 0 : g_me.bet);
      int all = (locked ? pool_now(true) : pool_now(false)) + (counted ? 0 : g_me.bet);
      y += lh;
      if (on > 0) ui_text_fit(x, y, 8, C_GREEN, w, "If it wins now: about $%lld back", (long long)all * g_me.bet / on);
    }
  } else if (g_me.bet > 0) {
    ui_text_fit(x, y, 8, C_RED, w, "Press Back on a horse to bet on it.");
  } else {
    // the same bet as last time, in one click, while that horse is racing
    const Info *rp = g_repeat_stake > 0 ? player(g_repeat_on) : NULL;
    if (can_bet && rp && rp->racer && rp->nh > g_repeat_horse && g_me.money != 0) {
      char nm[48], lab[80];
      horse_name(nm, sizeof nm, g_repeat_on, g_repeat_horse, rp->nh > 1);
      int amt = g_me.money > 0 && g_repeat_stake > g_me.money ? g_me.money : g_repeat_stake;
      snprintf(lab, sizeof lab, "Repeat: $%d on %s", amt, nm);
      float bw = ui_text_w(8, lab) + 12;
      if (bw > w) bw = w;
      if (ui_button(x, y - 3, bw, 13, lab, false, true)) {
        g_me.bet_on = g_repeat_on;
        g_me.bet_horse = (uint8_t)g_repeat_horse;
        g_me.bet = amt;
      }
      if (ui_hover(x, y - 3, bw, 13)) ui_tooltip("Bet the same as last race again.");
    } else {
      ui_text(x, y, 8, C_DIM, "No bet yet.");
    }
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
      if (ui_button_style(x, y, 110, 18, "Start race", BTN_PRIMARY, false, ready > 0)) g_start_request = true;
      ui_text_fit(x + 118, y + 5, 8, C_DIM, w - 118, "%d racer%s ready, %d horse%s", ready, ready == 1 ? "" : "s",
                  horses > RACE_LANES ? RACE_LANES : horses, horses == 1 ? "" : "s");
      y += 22;
    } else if (s->phase == PH_RACING) {
      if (ui_button_style(x, y, 110, 18, "End race", BTN_DANGER, false, true)) g_end_request = true;
      y += 22;
    } else if (s->phase == PH_RESULTS) {
      bool can = host_now() >= s->phase_end - RESULTS_MS + RESULTS_MIN_MS;
      if (ui_button_style(x, y, 110, 18, "Next race", BTN_PRIMARY, false, can)) g_next_request = true;
      ui_text_fit(x + 118, y + 5, 8, C_DIM, w - 118, "or by itself in %d s",
                  (int)((s->phase_end - host_now() + 999) / 1000));
      y += 22;
    }
  }
  return y;
}

// Records: the best horses in my record book, who has done best at betting, loans,
// my last trades.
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

static float row_bg(float x, float y, float w, int i, bool me) {
  if (me) ui_rect(x - 2, y - 2, w + 4, 12, (Rgba){205, 232, 255, 200});
  else if (i % 2) ui_rect(x - 2, y - 2, w + 4, 12, (Rgba){0, 0, 0, 11});
  return y;
}

// ---------------------------------------------------------------- horse codes

bool g_horse_codes = true; // Share, Paste and Files under Records: Mine (Options)
static bool g_sharing;     // the Mine list shows a Copy button on each horse
static bool g_files_open;  // ... and the .horse files to add
static char g_files[24][64];
static int g_nfiles;

static void horses_dir(char *out, size_t n) {
  snprintf(out, n, "%s/horses", hmp_home());
  plat_mkdir(out);
}

// A file for the code: horses/NAME.horse, or NAME-2.horse ... when another horse has it.
static bool code_file(const char *name, const char *code, char *path, size_t n) {
  char dir[1100], base[32];
  horses_dir(dir, sizeof dir);
  horse_file_name(name, base, sizeof base);
  for (int k = 1; k < 100; k++) {
    if (k == 1) snprintf(path, n, "%s/%s.horse", dir, base);
    else snprintf(path, n, "%s/%s-%d.horse", dir, base, k);
    FILE *f = fopen(path, "rb");
    if (f) { // there: the same horse is kept as it is, another one gets the next name
      char old[HORSE_CODE_MAX + 64] = "";
      size_t got = fread(old, 1, sizeof old - 1, f);
      fclose(f);
      old[got] = 0;
      if (strstr(old, code)) return true;
      continue;
    }
    f = fopen(path, "wb");
    if (!f) return false;
    bool ok = fprintf(f, "%s, a horse for Horsey MP. To add it: put this file in your horses folder (Records > "
                         "Mine > Files), or copy the line below and press Paste a code.\n%s\n", name, code) > 0;
    return fclose(f) == 0 && ok;
  }
  return false;
}

static void share_horse(uint32_t key, const char *what) {
  uint8_t g[HORSE_GAME_MAX];
  char name[16], code[HORSE_CODE_MAX + 1], path[1200];
  int len = cargo_save_of(key, name, g, (int)sizeof g);
  if (len <= 0 || !horse_encode(name, g, len, code, sizeof code)) {
    toast(2, "Could not make a code for that horse");
    return;
  }
  bool file = code_file(name, code, path, sizeof path);
  if (!SDL_SetClipboardText(code)) {
    toast(2, "Could not copy %s's code", name);
    return;
  }
  static char s_what[40]; // copy_button compares it later
  snprintf(s_what, sizeof s_what, "%s", what);
  g_copied_ms = now_ms();
  g_copied_what = s_what;
  const char *slash = plat_last_sep(path);
  toast(1, file ? "%s's code is copied (and in horses/%s): paste it anywhere" : "%s's code is copied: paste it anywhere",
        name, slash ? slash + 1 : path);
  hmp_log("panel: shared %s (%d bytes)", name, len);
}

// A checked save of a horse into my trailer (a new horse born from it).
static bool add_horse_raw(const char *name, const uint8_t *g, int len, const char *from) {
  char got[16], why[120];
  CargoAnimal c[CARGO_MAX];
  if (cargo_list(c, CARGO_MAX) >= CARGO_MAX) {
    toast(2, "Your trailer is full (%d): make room first", CARGO_MAX);
    return false;
  }
  if (!cargo_import(name, g, len, got, why, sizeof why)) {
    toast(2, "%s could not join your trailer: %s", name, why);
    return false;
  }
  toast(1, "%s is in your trailer", got);
  hmp_log("panel: added %s from %s", got, from);
  return true;
}

// A code (or a file's text) into my trailer.
static void add_horse(const char *text, const char *from) {
  uint8_t g[HORSE_GAME_MAX];
  char name[16], why[120];
  int len = horse_decode(text, name, g, (int)sizeof g, why, sizeof why);
  if (!len) toast(2, "%s: %s", from, why);
  else add_horse_raw(name, g, len, from);
}

// A horse of mine into the chat (Records: Mine, Chat).
static void share_chat(uint32_t key) {
  uint8_t g[HORSE_GAME_MAX];
  char name[16];
  int len = cargo_save_of(key, name, g, (int)sizeof g);
  if (len <= 0) toast(2, "Could not share that horse");
  else share_send(name, g, len);
}

static void files_read(void) {
  static uint64_t at;
  if (at && g_frame_n - at < 60) return;
  at = g_frame_n;
  char dir[1100];
  horses_dir(dir, sizeof dir);
  g_nfiles = plat_list_dir(dir, ".horse", g_files, 24);
}

static void add_file(const char *file) {
  char dir[1100], path[1200];
  horses_dir(dir, sizeof dir);
  snprintf(path, sizeof path, "%s/%s", dir, file);
  FILE *f = fopen(path, "rb");
  char text[HORSE_CODE_MAX * 2] = "";
  size_t got = f ? fread(text, 1, sizeof text - 1, f) : 0;
  if (f) fclose(f);
  text[got] = 0;
  add_horse(text, file);
}

// Cached tooltip preview for a .horse file (reads once per hovered filename).
static const char *file_preview(const char *file) {
  static char s_file[64], s_tip[240];
  if (!strcmp(s_file, file)) return s_tip;
  snprintf(s_file, sizeof s_file, "%s", file);
  char dir[1100], path[1200], text[HORSE_CODE_MAX * 2] = "";
  horses_dir(dir, sizeof dir);
  snprintf(path, sizeof path, "%s/%s", dir, file);
  FILE *f = fopen(path, "rb");
  size_t got = f ? fread(text, 1, sizeof text - 1, f) : 0;
  if (f) fclose(f);
  text[got] = 0;
  uint8_t g[HORSE_GAME_MAX];
  char name[16], why[96];
  int len = horse_decode(text, name, g, (int)sizeof g, why, sizeof why);
  if (!len) {
    snprintf(s_tip, sizeof s_tip, "%s: %s", file, why);
    return s_tip;
  }
  uint8_t a[GENES_N], b[GENES_N], card[CARD_GENES];
  char gl[140] = "";
  horse_genes(g, a, b);
  genes_card(a, b, card);
  genes_line(card, gl, sizeof gl);
  snprintf(s_tip, sizeof s_tip, gl[0] ? "%s (%s). Genes: %s. Click Add to put it in your trailer."
                                      : "%s (%s). Click Add to put it in your trailer.",
           name, file, gl);
  return s_tip;
}

// Share, Paste and the files, under the Mine list.
static float code_rows(float x, float y, float w) {
  float bw = (w - 8) / 3;
  if (ui_button(x, y, bw, 13, g_sharing ? "Done" : "Share a horse", g_sharing, true)) g_sharing = !g_sharing;
  if (ui_hover(x, y, bw, 13))
    ui_tooltip("Each horse gets a Copy button: it copies the horse's code (text to paste in a chat) and saves it "
               "as a .horse file in your horses folder. The horse stays yours.");
  if (ui_button(x + bw + 4, y, bw, 13, "Paste a code", false, true)) {
    char *t = SDL_GetClipboardText();
    add_horse(t ? t : "", "The clipboard");
    if (t) SDL_free(t);
  }
  if (ui_hover(x + bw + 4, y, bw, 13))
    ui_tooltip("Copy a horse code (it starts %s) from a chat or a file, then click: a horse born from it joins "
               "your trailer. The mod checks the code first.", HORSE_CODE_TAG);
  if (g_files_open) files_read();
  char fl[24];
  snprintf(fl, sizeof fl, g_files_open ? "Files (%d)" : "Files", g_nfiles);
  if (ui_button(x + 2 * (bw + 4), y, bw, 13, fl, g_files_open, true)) g_files_open = !g_files_open;
  if (ui_hover(x + 2 * (bw + 4), y, bw, 13)) {
    char dir[1100];
    horses_dir(dir, sizeof dir);
    ui_tooltip("The .horse files in %s: yours, and any you put there.", dir);
  }
  y += 17;
  if (!g_files_open) return y;
  float ow = ui_text_w(8, "Open folder") + 10;
  ui_text_fit(x, y + 2, 8, C_DIM, w - ow - 4, g_nfiles ? "Saved .horse files:" : "No .horse files yet.");
  if (ui_button(x + w - ow, y, ow, 12, "Open folder", false, true)) {
    char dir[1100];
    horses_dir(dir, sizeof dir);
    if (!plat_open_dir(dir)) toast(2, "Could not open %s", dir);
  }
  if (ui_hover(x + w - ow, y, ow, 12)) ui_tooltip("Open your horses folder to drop in or share .horse files.");
  y += 15;
  for (int i = 0; i < g_nfiles; i++) {
    row_bg(x, y, w, i, false);
    int base_len = (int)strlen(g_files[i]) - 6;
    if (base_len < 0) base_len = 0;
    ui_text_fit(x, y, 8, C_INK, w - 48, "%.*s", base_len, g_files[i]);
    if (ui_hover(x, y - 2, w - 44, 12)) ui_tooltip("%s", file_preview(g_files[i]));
    if (ui_button(x + w - 40, y - 2, 40, 12, "Add", false, true)) add_file(g_files[i]);
    y += 12;
  }
  return y + 2;
}

// My horses: every horse in the trailer and in the places, read once a second.
typedef struct {
  RosterAnimal r;
  char place[24];
  char genes[120];
  float speed; // 0 if unknown
  int best;    // frames, -1 none
} RosterRow;
static RosterRow g_roster[64];
static int g_nroster, g_roster_more, g_roster_theirs;
static int g_roster_sort;  // 0 Where (default), 1 Horse, 2 Age left, 3 Speed, 4 Best
static bool g_roster_desc;

static int roster_tie(const RosterRow *x, const RosterRow *y) {
  if ((x->r.place < 0) != (y->r.place < 0)) return x->r.place < 0 ? -1 : 1; // the trailer first
  int c = strcmp(x->place, y->place);
  return c ? c : strcasecmp(x->r.a.name, y->r.a.name);
}

static int roster_cmp(const void *a, const void *b) {
  const RosterRow *x = a, *y = b;
  int d = 0;
  if (g_roster_sort == 0) {
    if ((x->r.place < 0) != (y->r.place < 0)) d = x->r.place < 0 ? -1 : 1;
    else d = strcmp(x->place, y->place);
  } else if (g_roster_sort == 1) {
    d = strcasecmp(x->r.a.name, y->r.a.name);
  } else if (g_roster_sort == 2) { // days left (unknown always last)
    bool xk = x->r.a.age != 255 && x->r.a.max_age != 255;
    bool yk = y->r.a.age != 255 && y->r.a.max_age != 255;
    if (xk != yk) return xk ? -1 : 1;
    if (xk) d = (x->r.a.max_age - x->r.a.age) - (y->r.a.max_age - y->r.a.age);
  } else if (g_roster_sort == 3) { // speed (unknown always last)
    bool xk = x->speed > 0, yk = y->speed > 0;
    if (xk != yk) return xk ? -1 : 1;
    if (xk && x->speed != y->speed) d = x->speed < y->speed ? -1 : 1;
  } else if (g_roster_sort == 4) { // best time (unknown always last)
    bool xk = x->best >= 0, yk = y->best >= 0;
    if (xk != yk) return xk ? -1 : 1;
    if (xk) d = x->best - y->best;
  }
  if (d) return g_roster_desc ? -d : d;
  return roster_tie(x, y);
}

static void roster_read(void) {
  static uint64_t at;
  if (at && g_frame_n - at < 60) return;
  at = g_frame_n;
  static RosterAnimal all[256];
  int n = cargo_roster(all, 256);
  g_nroster = g_roster_more = g_roster_theirs = 0;
  for (int i = 0; i < n; i++) {
    if (strcmp(all[i].a.kind, "Horse")) continue;
    if (!all[i].mine) {
      g_roster_theirs++;
      continue;
    }
    if (g_nroster == (int)(sizeof g_roster / sizeof g_roster[0])) {
      g_roster_more++;
      continue;
    }
    RosterRow *w = &g_roster[g_nroster++];
    w->r = all[i];
    if (all[i].place < 0) snprintf(w->place, sizeof w->place, "Trailer");
    else if (!game_scene_name(all[i].place, w->place, sizeof w->place))
      snprintf(w->place, sizeof w->place, "Place %d", all[i].place);
    genes_line(all[i].a.genes, w->genes, sizeof w->genes);
    w->speed = !strncmp(w->genes, "Speed x", 7) ? (float)atof(w->genes + 7) : 0;
    w->best = -1;
    for (int k = 0; k < g_nrec; k++)
      if (!strcmp(g_rec[k].name, all[i].a.name) && !strcmp(g_rec[k].owner, g_me.name) && g_rec[k].best >= 0 &&
          (w->best < 0 || g_rec[k].best < w->best))
        w->best = g_rec[k].best;
  }
  qsort(g_roster, (size_t)g_nroster, sizeof g_roster[0], roster_cmp);
}

static void roster_hdr(float x, float y, float cw, const char *label, int col, bool def_desc, Rgba hc) {
  bool on = g_roster_sort == col, hov = ui_hover(x, y - 1, cw, 10);
  if (ui_area(x, y - 1, cw, 10)) {
    if (g_roster_sort == col) g_roster_desc = !g_roster_desc;
    else g_roster_sort = col, g_roster_desc = def_desc;
    qsort(g_roster, (size_t)g_nroster, sizeof g_roster[0], roster_cmp);
  }
  if (hov) ui_tooltip("Click to sort by %s.", label);
  ui_text_fit(x, y, 8, on || hov ? C_BLUE : hc, cw, on ? "%s %c" : "%s", label, g_roster_desc ? 'v' : '^');
}

static float roster_rows(float x, float y, float w, Rgba hc) {
  roster_read();
  // sharing: Chat and Copy on the right, the speed where the age was (the age by the mouse)
  bool share = g_sharing && g_horse_codes;
  float sx = share ? x + 158 : x + 196;
  roster_hdr(x, y, 82, "Horse", 1, false, hc);
  roster_hdr(x + 84, y, 72, "Where", 0, false, hc);
  if (!share) roster_hdr(x + 158, y, 36, "Age", 2, false, hc);
  roster_hdr(sx, y, 44, "Speed", 3, true, hc);
  if (!share) roster_hdr(x + 242, y, w - 242, "Best", 4, false, hc);
  y += 11;
  if (!g_nroster) {
    ui_text_fit(x, y, 8, C_DIM, w, "No horses in your trailer or left in a place.");
    y += 12;
  }
  for (int i = 0; i < g_nroster; i++) {
    const RosterRow *r = &g_roster[i];
    const CargoAnimal *a = &r->r.a;
    int left = a->age != 255 && a->max_age != 255 ? a->max_age - a->age : 99;
    row_bg(x, y, w, i, false);
    ui_text_fit(x, y, 8, C_INK, 80, "%s", a->name);
    ui_text_fit(x + 84, y, 8, r->r.place < 0 ? C_BLUE : C_DIM, 72, "%s", r->place);
    if (share) {
    } else if (a->age == 255) ui_text(x + 158, y, 8, C_DIM, "-");
    else if (a->max_age == 255) ui_text(x + 158, y, 8, C_INK, "%d", a->age);
    else ui_text(x + 158, y, 8, left <= 2 ? C_RED : C_INK, "%d/%d", a->age, a->max_age);
    // "Speed x1.33, Long legs": the speed in its column, the rest by the mouse
    if (!strncmp(r->genes, "Speed x", 7)) ui_text_fit(sx, y, 8, C_INK, 44, "x%.4s", r->genes + 7);
    else ui_text(sx, y, 8, C_DIM, "-");
    float chat_w = ui_text_w(8, "Chat") + 10, share_w = copy_w() + 3 + chat_w;
    if (share) {
      char what[40];
      snprintf(what, sizeof what, "code:%08x", a->key);
      if (ui_button(x + w - share_w, y - 2, chat_w, 13, "Chat", false, in_session())) share_chat(a->key);
      if (ui_hover(x + w - share_w, y - 2, chat_w, 13))
        ui_tooltip(in_session() ? "Share %s in the chat: everyone in the game sees it, with Copy and Add."
                                : "Share %s in the chat, once you are in a game.",
                   a->name);
      if (copy_button(x + w - copy_w(), y - 2, what, true)) share_horse(a->key, what);
    } else if (r->best >= 0) {
      ui_text_fit(x + 242, y, 8, C_INK, w - 242, "%.2fs", r->best / 60.0);
    } else {
      ui_text(x + 242, y, 8, C_DIM, "-");
    }
    if (ui_hover(x, y - 2, share ? w - share_w - 2 : w, 12)) {
      char age[48] = "age not known";
      if (a->age != 255 && a->max_age != 255)
        snprintf(age, sizeof age, "%d days old, %d left", a->age, left > 0 ? left : 0);
      else if (a->age != 255) snprintf(age, sizeof age, "%d days old", a->age);
      ui_tooltip("%s, in %s, %s. Genes: %s. Best: its best time in the races in Records.", a->name, r->place, age,
                 r->genes[0] ? r->genes : "not known");
    }
    y += 12;
  }
  if (g_roster_more) {
    ui_text_fit(x, y, 8, C_DIM, w, "and %d more", g_roster_more);
    y += 12;
  }
  if (g_roster_theirs) {
    ui_text_fit(x, y + 2, 8, C_DIM, w, "Not listed: %d horses of other people.", g_roster_theirs);
    if (ui_hover(x, y, w, 12))
      ui_tooltip("Horses in places where someone lives (the neighbours' farms and stables), and the Race Track's runners.");
    y += 14;
  }
  if (g_horse_codes) y = code_rows(x, y + 2, w);
  return y;
}

static float panel_records(float x, float y, float w) {
  static const char *sub[] = {"Horses", "Bettors", "Loans", "Trades", "Mine"};
  float sw = (w - 12) / 5;
  for (int i = 0; i < 5; i++)
    if (ui_button_style(x + (sw + 3) * (float)i, y, sw, 13, sub[i], BTN_TAB, g_rec_tab == i, true) && g_rec_tab != i) {
      g_rec_tab = i;
      g_scroll = 0;
    }
  y += 19;
  Rgba hc = rgb(150, 145, 135);
  if (g_rec_tab == 0) {
    Rec top[REC_MAX];
    int n = g_nrec;
    memcpy(top, g_rec, sizeof top[0] * (size_t)n);
    qsort(top, (size_t)n, sizeof top[0], rec_rank);
    ui_text(x, y, 8, hc, "Horse");
    ui_text(x + 104, y, 8, hc, "Owner");
    ui_text(x + 170, y, 8, hc, "Won");
    ui_text(x + 206, y, 8, hc, "Top 3");
    ui_text(x + 244, y, 8, hc, "Best");
    y += 11;
    if (!n) {
      ui_text_fit(x, y, 8, C_DIM, w, "No races yet. Every race you see goes in here.");
      y += 12;
    }
    for (int i = 0; i < n && i < 20; i++) {
      const Rec *rc = &top[i];
      bool me = !strcmp(rc->owner, g_me.name);
      row_bg(x, y, w, i, me);
      Rgba c = me ? C_BLUE : C_INK;
      ui_text_fit(x, y, 8, c, 100, "%d. %s", i + 1, rc->name);
      ui_text_fit(x + 104, y, 8, C_DIM, 62, "%s", rc->owner);
      ui_text(x + 170, y, 8, c, "%d/%d", rc->wins, rc->races);
      ui_text(x + 214, y, 8, c, "%d", rc->podium);
      if (rc->best >= 0) ui_text(x + 244, y, 8, c, "%.2fs", rc->best / 60.0);
      else ui_text(x + 244, y, 8, C_DIM, "-");
      y += 12;
    }
  } else if (g_rec_tab == 1) {
    Bettor bt[BETTOR_MAX];
    int nb = g_nbettor;
    memcpy(bt, g_bettor, sizeof bt[0] * (size_t)nb);
    qsort(bt, (size_t)nb, sizeof bt[0], bettor_rank);
    ui_text(x, y, 8, hc, "Bettor");
    ui_text(x + 120, y, 8, hc, "Bets won");
    ui_text(x + 200, y, 8, hc, "Up / down");
    y += 11;
    if (!nb) {
      ui_text(x, y, 8, C_DIM, "No bets yet.");
      y += 12;
    }
    for (int i = 0; i < nb && i < 20; i++) {
      const Bettor *b = &bt[i];
      bool me = !strcmp(b->name, g_me.name);
      row_bg(x, y, w, i, me);
      ui_text_fit(x, y, 8, me ? C_BLUE : C_INK, 114, "%d. %s", i + 1, b->name);
      ui_text(x + 120, y, 8, C_INK, "%d of %d", b->won, b->bets);
      ui_text(x + 200, y, 8, b->net > 0 ? C_GREEN : b->net < 0 ? C_RED : C_DIM, "%s$%d", b->net < 0 ? "-" : "+",
              b->net < 0 ? -b->net : b->net);
      y += 12;
    }
  } else if (g_rec_tab == 2) {
    int nl = 0;
    for (int i = 0; i < LOAN_MAX; i++) {
      Loan *l = &g_loan[i];
      if (!l->used) continue;
      bool here = player_named(l->other) != NULL;
      row_bg(x, y, w, nl++, false);
      float pw = ui_pill(x, y + 1, l->mine ? C_AMBER : C_TEAL, rgb(255, 255, 255), "%s", l->mine ? "LENT OUT" : "BORROWED");
      if (l->mine) {
        ui_text_fit(x + pw + 4, y + 1, 8, C_INK, w - pw - 80, "%s to %s", l->name, l->other);
        if (ui_button(x + w - 70, y - 1, 70, 12, here ? "Ask back" : "Take back", false, true)) loan_call_back(l);
      } else {
        ui_text_fit(x + pw + 4, y + 1, 8, C_INK, w - pw - 80, "%s from %s", l->name, l->other);
        if (ui_button(x + w - 70, y - 1, 70, 12, l->sending ? "Sending" : "Give back", l->sending, here && !l->sending))
          loan_give_back(l);
      }
      if (ui_hover(x, y - 1, w - 74, 12)) {
        int days = l->since ? (int)((time(NULL) - l->since) / 86400) : 0;
        ui_tooltip(l->mine ? "%s is with %s (%d day%s). Ask back: they send it home. Take back: when they are away, "
                             "the copy you kept comes back."
                           : "%s is %s's (%d day%s). Give back sends it home.",
                   l->name, l->other, days, days == 1 ? "" : "s");
      }
      y += 14;
    }
    if (!nl) {
      ui_text_fit(x, y, 8, C_DIM, w, "None. In a trade an animal can be lent:");
      ui_text_fit(x, y + 12, 8, C_DIM, w, "it comes back when you ask.");
      y += 24;
    }
  } else if (g_rec_tab == 4) {
    y = roster_rows(x, y, w, hc);
  } else {
    if (!g_nhist) {
      ui_text_fit(x, y, 8, C_DIM, w, "None yet. Click a player's truck to trade.");
      y += 12;
    }
    for (int i = g_nhist - 1, k = 0; i >= 0; i--, k++) {
      // "2026-12-05 19:40  Bob: gave ..., got ...": the day left out, the rest cut to the
      // box; the whole line by the mouse (and in trades.txt)
      const char *l = strlen(g_hist[i]) > 11 ? g_hist[i] + 11 : g_hist[i];
      row_bg(x, y, w, k, false);
      ui_text_fit(x, y, 8, C_INK, w, "%s", l);
      if (ui_hover(x, y - 2, w, 12)) ui_tooltip("%s", g_hist[i]);
      y += 12;
    }
  }
  y += 4;
  static const char *const k_foot[5] = {
      "Saved in records.txt.",
      "Saved in records.txt.",
      "Saved in loans.dat.",
      "Saved in trades.txt.",
      "Live from your game. Click a header to sort.",
  };
  ui_text_fit(x, y, 8, hc, w, "%s", k_foot[g_rec_tab >= 0 && g_rec_tab < 5 ? g_rec_tab : 0]);
  return y + 10;
}

// ---------------------------------------------------------------- ranches

static Field g_ranch_field = {.max = PROFILE_NAME - 1};

static void ranch_new(bool copy_this) {
  char why[96];
  const char *nm = g_ranch_field.s;
  if (!profile_new(nm, copy_this, why, sizeof why)) {
    toast(2, "No new ranch: %s", why);
    return;
  }
  toast(1, copy_this ? "%s: a copy of %s as last saved. Play next to go there." : "%s: a new ranch. Play next to go there.",
        nm, profile_now());
  hmp_log("panel: new ranch %s (%s)", nm, copy_this ? "copy" : "new");
  g_ranch_field.s[0] = 0;
}

static bool ranch_pending(void) {
  return profile_ready() && (strcmp(profile_next(), profile_now()) != 0 || profile_restore_waiting()[0] != 0);
}

// Ranches (save profiles) and backups of this one (profile.h): shown under Options > Ranch.
static float ranch_rows(float x, float y, float w) {
  bool ready = profile_ready();
  if (!ready) {
    ui_text_fit(x, y, 8, C_DIM, w, "Ranches need the Horsey MP launcher.");
    return y + 14;
  }
  const char *waiting = profile_restore_waiting();
  bool switching = strcmp(profile_next(), profile_now()) != 0;
  if (switching || waiting[0]) {
    ui_rect(x - 2, y - 2, w + 4, 17, (Rgba){255, 240, 200, 255});
    ui_frame(x - 2, y - 2, w + 4, 17, 1, C_AMBER);
    char msg[96];
    if (switching && waiting[0]) snprintf(msg, sizeof msg, "Next start: %s + restore", profile_next());
    else if (switching) snprintf(msg, sizeof msg, "Next start: switch to %s", profile_next());
    else snprintf(msg, sizeof msg, "Next start: restore backup");
    ui_text_fit(x + 2, y + 2, 8, C_INK, w - 74, "%s", msg);
    if (ui_button_style(x + w - 68, y, 68, 13, "Quit game", BTN_PRIMARY, false, true)) hmp_quit_game();
    if (ui_hover(x + w - 68, y, 68, 13))
      ui_tooltip("Closes the game cleanly (it saves). Start it again to apply.");
    y += 20;
  }
  char names[PROFILE_MAX][PROFILE_NAME];
  int n = profile_list(names, PROFILE_MAX);
  for (int i = 0; i < n; i++) {
    bool now = !strcmp(names[i], profile_now()), next = !strcmp(names[i], profile_next());
    row_bg(x, y, w, i, now);
    ui_text_fit(x, y, 8, now ? C_BLUE : C_INK, w - 90, "%s%s", names[i], now ? "  (playing)" : "");
    if (next && !now) ui_text(x + w - ui_text_w(8, "next start") - 2, y, 8, C_TEAL, "next start");
    else if (!next && ui_button(x + w - 70, y - 2, 70, 12, "Play next", false, true)) {
      if (profile_set_next(names[i])) toast(1, "%s is played from the next start", names[i]);
      else toast(2, "Could not pick %s", names[i]);
    }
    y += 12;
  }
  y += 3;
  field_draw(x, y, w - 100, &g_ranch_field, "a new ranch's name");
  if (ui_button(x + w - 96, y, 46, 13, "Copy", false, g_ranch_field.s[0])) ranch_new(true);
  if (ui_hover(x + w - 96, y, 46, 13))
    ui_tooltip("A new ranch that starts as a copy of %s (as the game last saved it).", profile_now());
  if (ui_button(x + w - 46, y, 46, 13, "New", false, g_ranch_field.s[0])) ranch_new(false);
  if (ui_hover(x + w - 46, y, 46, 13)) ui_tooltip("A new ranch from scratch: the game starts a new save there.");
  y += 18;
  char files[BACKUPS_KEEP + 3][64];
  int nb = profile_backups(files, BACKUPS_KEEP + 3);
  float ow = ui_text_w(8, "Open folder") + 10;
  ui_text_fit(x, y + 2, 8, rgb(150, 145, 135), w - ow - 4, nb ? "Backups of %s:" : "No backups of %s yet.",
              profile_now());
  if (ui_button(x + w - ow, y, ow, 12, "Open folder", false, true)) {
    char dir[1100];
    if (!profile_backups_dir(dir, sizeof dir) || !plat_open_dir(dir)) toast(2, "Could not open backups folder");
  }
  if (ui_hover(x + w - ow, y, ow, 12)) ui_tooltip("Open this ranch's backups folder.");
  y += 15;
  for (int i = 0; i < nb; i++) {
    char when[32];
    profile_backup_label(files[i], when, sizeof when);
    bool chosen = !strcmp(files[i], waiting);
    row_bg(x, y, w, i, chosen);
    ui_text(x, y, 8, C_INK, "%s", when);
    if (chosen) {
      if (ui_button(x + w - 70, y - 2, 70, 12, "Undo", false, true)) profile_restore_next(NULL);
    } else if (ui_button(x + w - 70, y - 2, 70, 12, "Go back", false, true)) {
      if (profile_restore_next(files[i])) toast(1, "%s goes back to %s at the next start", profile_now(), when);
      else toast(2, "Could not note that");
    }
    if (ui_hover(x, y - 2, w - 74, 12))
      ui_tooltip("%s as it was at %s. Go back: at the next start this backup replaces the save (which is "
                 "backed up first, so you can come back).", profile_now(), when);
    y += 12;
  }
  return y + 4;
}

// Options, split into View, Racing, and Ranch sub-tabs so each stays compact.
static float panel_options(float x, float y, float w) {
  bool pend = ranch_pending();
  const char *sub[3] = {"View", "Racing", pend ? "Ranch *" : "Ranch"};
  float sw = (w - 8) / 3;
  for (int i = 0; i < 3; i++)
    if (ui_button_style(x + (sw + 4) * (float)i, y, sw, 13, sub[i], BTN_TAB, g_opt_tab == i, true) && g_opt_tab != i) {
      g_opt_tab = i;
      g_scroll = 0;
    }
  y += 19;
  float bw = w - 92;
  if (g_opt_tab == 0) {
    ui_text(x, y + 2, 8, C_DIM, "Panel size");
    static const char *const k_size[4] = {"Auto", "1x", "2x", "3x"};
    for (int i = 0; i < 4; i++) {
      if (ui_button(x + 92 + 38.0f * (float)i, y, 34, 13, k_size[i], ui_size() == i, true)) ui_set_size(i);
      if (ui_hover(x + 92 + 38.0f * (float)i, y, 34, 13))
        ui_tooltip(i ? "The mod's panel, cards and boxes at %dx (smaller if the window is too low for it)."
                     : "By the window's height: 1x below 700 pixels, 2x, 3x from 1400.",
                   i);
    }
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Map view");
    static const char *const k_wide[3] = {"normal", "1.5x", "2x wider"};
    for (int i = 0; i < 3; i++) {
      float bx = x + 92 + 51.0f * (float)i;
      if (ui_button(bx, y, 47, 13, k_wide[i], wm_wider() == i, true)) wm_set_wider(i);
      if (ui_hover(bx, y, 47, 13))
        ui_tooltip("How much of the world the map shows (the wheel over the map changes it too). "
                   "M opens the world map.");
    }
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Wild radar");
    if (ui_button(x + 92, y, 150, 13, g_wild_radar ? "rare ones" : "off", g_wild_radar, true))
      g_wild_radar = !g_wild_radar;
    if (ui_hover(x + 92, y, 150, 13))
      ui_tooltip("Rare ones: wild animals that are not horses, and wild horses with an unusual gene, get a ring "
                 "on the map (an arrow when near), and a gold dot on the world map (M). The mouse over any wild "
                 "animal shows its card.");
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Horse cards");
    if (ui_button(x + 92, y, 150, 13, g_horse_cards ? "on hover" : "off", g_horse_cards, true))
      g_horse_cards = !g_horse_cards;
    if (ui_hover(x + 92, y, 150, 13))
      ui_tooltip("On hover: the mouse over a horse (ranch, Paddock, trailer, track) shows its age, hunger and genes. "
                 "Press B over one to pick it as a parent: the others then show what a foal of the two might get.");
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Chimes");
    if (ui_button(x + 92, y, 150, 13, g_chimes ? "on" : "off", g_chimes, true)) {
      g_chimes = !g_chimes;
      if (g_chimes) sound_chime(CHIME_READY);
    }
    if (ui_hover(x + 92, y, 150, 13))
      ui_tooltip("A soft chime when a race counts down and starts, when someone asks to trade, and for chat. "
                 "Sound (top of the panel) mutes everything.");
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Panel spot");
    bool moved = g_panel_ox >= 0 || g_panel_oy >= 0;
    if (ui_button(x + 92, y, 150, 13, moved ? "Reset position" : "default (drag bar)", false, moved)) {
      g_panel_ox = g_panel_oy = -1;
      cfg_save();
    }
    if (ui_hover(x + 92, y, 150, 13))
      ui_tooltip("Drag the blue top bar to move this panel anywhere. Click Reset position to put it back.");
    y += 18;
  } else if (g_opt_tab == 1) {
    const LocalRace *L = race_local();
    bool lobby = g_st.phase == PH_LOBBY;
    int care = race_care();
    ui_text(x, y + 2, 8, C_DIM, "Keep horses");
    static const char *lab[3] = {"fed", "rested", "young"};
    static const char *tip[3] = {"Feed your racers before a race (from your feed).",
                                 "Rest tired racers before a race.",
                                 "Keep racers young (the game's age limit)."};
    static const float cbw[3] = {40, 56, 52};
    float bx = x + 92;
    for (int i = 0; i < 3; i++) {
      if (ui_button(bx, y, cbw[i], 13, lab[i], care & (1 << i), true)) race_set_care(care ^ (1 << i));
      if (ui_hover(bx, y, cbw[i], 13)) ui_tooltip("%s", tip[i]);
      bx += cbw[i] + 4;
    }
    y += 16;
    // once, now: the game's own ageing and sleep go on as usual otherwise
    float fw = ui_text_w(8, "Feed & rest now") + 12;
    if (ui_button(x + 92, y, fw, 13, "Feed & rest now", false, true)) {
      int k = race_care_now(CARE_FOOD | CARE_REST);
      toast(1, k ? "Fed and rested %d horse%s" : "No hungry or tired horse here or in the trailer", k, k == 1 ? "" : "s");
    }
    if (ui_hover(x + 92, y, fw, 13))
      ui_tooltip("Feeds and rests the horses in your trailer and in this place, once. Unlike the switches above, "
                 "horses can still get tired (and sleep) later.");
    y += 18;
    ui_text(x, y + 2, 8, C_DIM, "Bookie's tips");
    if (ui_button(x + 92, y, 150, 13, g_skip_tips ? "skip them" : "let him talk", g_skip_tips, true))
      g_skip_tips = !g_skip_tips;
    if (ui_hover(x + 92, y, 150, 13))
      ui_tooltip("Skip them: once you pick a bet at the race track, the mod clicks through what the bookie "
                 "says, so Race! shows at once.");
    y += 18;
    if (g_mode != MODE_OFF) {
      ui_text(x, y + 2, 8, C_DIM, "Enter horses");
      if (ui_button(x + 92, y, 150, 13, g_auto_enter ? "the mod does it" : "I do it myself", g_auto_enter, true))
        g_auto_enter = !g_auto_enter;
      if (ui_hover(x + 92, y, 150, 13))
        ui_tooltip(g_auto_enter ? "The mod takes your horse to the Paddock at the race track (paying the $25 entry) and "
                                  "puts your horses on the Old track's start line. Click: you do it yourself."
                                : "You put your horses in the race yourself. Click: the mod does it for you, at both tracks.");
      y += 18;
      if (g_mode == MODE_HOST) {
        ui_text(x, y + 2, 8, C_DIM, "Start races");
        if (ui_button(x + 92, y, 150, 13, g_auto_start ? "when all are ready" : "when I press Start", g_auto_start, true))
          g_auto_start = !g_auto_start;
        if (ui_hover(x + 92, y, 150, 13))
          ui_tooltip("When all are ready: once every racer is ready the race starts by itself %d seconds later "
                     "(time to bet). Anyone not ready any more stops it.", AUTO_START_MS / 1000);
        y += 18;
      }
      if (g_me.racer) { // no horse of my own: race the game's horse in a lane (tests)
        ui_text(x, y + 2, 8, C_DIM, "Test: lane");
        int lanes = L->on_track && L->lanes > 0 ? L->lanes : 4;
        for (int i = 0; i < lanes && i < 6; i++) {
          char l[4];
          snprintf(l, sizeof l, "%d", i + 1);
          bool on = g_lane_manual && g_manual_lane == i;
          if (ui_button(x + 92 + 20.0f * (float)i, y, 16, 13, l, on, lobby)) {
            g_lane_manual = !on;
            g_manual_lane = i;
          }
        }
        y += 18;
      }
    }
  } else {
    y = ranch_rows(x, y, w);
    y = separator(x, y, w);
    ui_text(x, y + 2, 8, C_DIM, "Horse codes");
    float ow = ui_text_w(8, "Folder") + 10;
    float cw = bw - ow - 4;
    if (cw > 110) cw = 110;
    if (ui_button(x + 92, y, cw, 13, g_horse_codes ? "share and add" : "off", g_horse_codes, true))
      g_horse_codes = !g_horse_codes;
    if (ui_hover(x + 92, y, cw, 13))
      ui_tooltip("Share and add: Records > Mine can copy a horse as a code (and a .horse file) and add horses "
                 "from codes others share. Off: no codes, no files.");
    if (ui_button(x + 92 + cw + 4, y, ow, 13, "Folder", false, true)) {
      char dir[1100];
      horses_dir(dir, sizeof dir);
      if (!plat_open_dir(dir)) toast(2, "Could not open %s", dir);
    }
    if (ui_hover(x + 92 + cw + 4, y, ow, 13)) ui_tooltip("Open your horses folder (.horse files).");
    y += 18;
    static bool relay_editing;
    ui_text(x, y + 3, 8, C_DIM, "Relay");
    if (setting_field(&g_relay_field, &relay_editing, g_relay_str) && strcmp(g_relay_field.s, g_relay_str)) {
      snprintf(g_relay_str, sizeof g_relay_str, "%s", g_relay_field.s);
      cfg_save();
      toast(1, g_relay_str[0] ? "Relay set: %s" : "No relay%s", g_relay_str);
    }
    field_draw(x + 92, y, bw, &g_relay_field, "none (host:47900)");
    if (ui_hover(x + 92, y, bw, 14))
      ui_tooltip("A relay server lets friends join over the internet with a room code. It is used from the next game you host or join.");
    y += 18;
  }
  ui_text_fit(x, y, 8, rgb(150, 145, 135), w, "Keys: Tab panel, M map, T chat, B parent, Esc close.");
  return y + 10;
}

static float panel_play(float x, float y, float w);
static float offline_top(float x0, float y0, float pw);
static void draw_badge(SDL_Renderer *r);

static float panel_tab(float x, float y, float w) {
  if (g_tab == TAB_RECORDS) return panel_records(x, y, w);
  if (g_tab == TAB_OPTIONS) return panel_options(x, y, w);
  return g_mode == MODE_OFF ? panel_play(x, y, w) : panel_race(x, y, w);
}

static float any_top(float x0, float y0, float pw) {
  return g_mode == MODE_OFF ? offline_top(x0, y0, pw) : panel_top(x0, y0, pw);
}

float panel_dodge(float x, float y, float w, float h, float gap) {
  const float *b = g_panel_box;
  if (g_panel_frame + 2 < g_frame_n || y >= b[3] || y + h <= b[1]) return x;
  return map_dodge(x, w, b[0], b[2], gap, ui_width());
}

static void draw_panel(SDL_Renderer *r) {
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, g_click, g_click_x, g_click_y);
  float W = ui_width(), H = ui_height(), pw = 304, pad = 8;
  float mx = g_mouse_x / ui_scale(), my = g_mouse_y / ui_scale();
  if (g_panel_drag && !g_mouse_down) {
    g_panel_drag = false;
    if (g_panel_moved) cfg_save(); // a click on the bar alone leaves the panel where it was
  }
  if (g_panel_drag && !g_panel_moved && fabsf(mx - g_panel_dx) + fabsf(my - g_panel_dy) > 3) g_panel_moved = true;
  if (g_panel_drag && g_panel_moved) {
    g_panel_ox = mx - g_panel_gx;
    g_panel_oy = my - g_panel_gy;
  }
  float x0 = g_panel_ox >= 0 ? g_panel_ox : 6;
  float y0 = g_panel_oy >= 0 ? g_panel_oy : H * 0.155f; // below the game's money box
  if (x0 < 2) x0 = 2;
  if (x0 + pw > W - 2) x0 = W - 2 - pw;
  if (y0 < 2) y0 = 2;
  if (y0 > H - 60) y0 = H - 60;
  float x = x0 + pad, w = pw - 2 * pad;
  // measure first, so the box is the right height on every frame
  ui_set_dry(true);
  float ytab = any_top(x0, y0, pw);
  float content = panel_tab(x, ytab, w) - ytab;
  float avail = H - 6 - ytab;
  float cw = content > avail ? w - 8 : w; // leave room for the scrollbar when needed
  if (cw != w) content = panel_tab(x, ytab, cw) - ytab;
  ui_set_dry(false);
  float view_h = content < avail ? content : avail < 40 ? 40 : avail;
  g_scroll_max = content - view_h;
  if (g_scroll > g_scroll_max) g_scroll = g_scroll_max;
  if (g_scroll < 0) g_scroll = 0;
  float h = ytab - y0 + view_h + 2;
  if (g_panel_oy >= 0 && y0 + h > H - 2 && y0 > 2) {
    float ny = H - 2 - h;
    if (ny < 2) ny = 2;
    ytab -= y0 - ny;
    y0 = ny;
  }
  // other boxes keep clear of it
  g_panel_box[0] = x0, g_panel_box[1] = y0, g_panel_box[2] = x0 + pw, g_panel_box[3] = y0 + h;
  g_panel_frame = g_frame_n;
  float k = ui_scale();
  map_panel_at(x0 * k, y0 * k, (x0 + pw) * k, (y0 + h) * k);
  ui_box(x0, y0, pw, h, C_BAND, 18);
  any_top(x0, y0, pw);
  // drag the panel by any empty part of its blue header strip (header buttons clicked first)
  if (ui_area(x0, y0, pw, 18)) {
    g_panel_drag = true;
    g_panel_moved = false;
    g_panel_gx = mx - x0;
    g_panel_gy = my - y0;
    g_panel_dx = mx;
    g_panel_dy = my;
  }
  if (g_scroll_max > 0) ui_clip(x0 + 1, ytab, pw - 2, view_h);
  panel_tab(x, ytab - g_scroll, cw);
  if (g_scroll_max > 0) {
    ui_unclip();
    float th = view_h * view_h / content, ty = ytab + (view_h - th) * g_scroll / g_scroll_max;
    // the bar can be dragged (a click on its track jumps there)
    if (ui_area(x0 + pw - 9, ytab, 9, view_h)) {
      g_scroll_drag = true;
      g_scroll_grab = my >= ty && my < ty + th ? my - ty : th / 2;
    }
    if (g_scroll_drag && !g_mouse_down) g_scroll_drag = false;
    if (g_scroll_drag && view_h > th) {
      g_scroll = (my - g_scroll_grab - ytab) / (view_h - th) * g_scroll_max;
      if (g_scroll < 0) g_scroll = 0;
      if (g_scroll > g_scroll_max) g_scroll = g_scroll_max;
      ty = ytab + (view_h - th) * g_scroll / g_scroll_max;
    }
    bool hov = g_scroll_drag || ui_hover(x0 + pw - 9, ytab, 9, view_h);
    ui_rect(x0 + pw - 5, ytab, 3, view_h, rgb(232, 228, 216));
    ui_rect(x0 + pw - (hov ? 6 : 5), ty, hov ? 5 : 3, th, hov ? rgb(120, 115, 105) : rgb(160, 155, 145));
  }
  ui_area(x0, y0, pw, h); // a click in the box stays in the box
  g_panel_x0 = x0 * ui_scale();
  g_panel_y0 = y0 * ui_scale();
  g_panel_x1 = (x0 + pw) * ui_scale();
  g_panel_y1 = (y0 + h) * ui_scale();
  ui_end();
  g_click = false;
}

// The top when offline: title, my name, the tabs.
static float offline_top(float x0, float y0, float pw) {
  float x = x0 + 8, y = y0, w = pw - 16;
  float tw0 = ui_text_shadow(x, y + 5, 10, rgb(255, 255, 255), "HORSEY MP");
  ui_rect(x + tw0 + 6, y + 7, 5, 5, rgb(255, 120, 120));
  ui_text(x + tw0 + 14, y + 6, 8, rgb(225, 243, 255), "offline");
  header_buttons(x, y, w, false, x + tw0 + 14 + ui_text_w(8, "offline") + 4);
  y += 24;
  static bool editing;
  ui_text(x, y + 3, 8, C_DIM, "Your name");
  if (setting_field(&g_name_field, &editing, g_me.name)) name_commit();
  field_draw(x + 70, y, 140, &g_name_field, "your name");
  if (g_me.money >= 0) {
    char m[24];
    snprintf(m, sizeof m, "$%d", g_me.money);
    ui_text(x + w - ui_text_w(9, m), y + 3, 9, C_GREEN, "%s", m);
  }
  y += 20;
  static const char *tabs[] = {"Play", "Records", "Options"};
  float tw = (w - 8) / 3;
  for (int i = 0; i < 3; i++)
    if (ui_button_style(x + (tw + 4) * (float)i, y, tw, 15, tabs[i], BTN_TAB, g_tab == i, true) && g_tab != i) {
      g_tab = i;
      g_scroll = 0;
    }
  y += 17;
  ui_rect(x0 + 1, y, pw - 2, 1, rgb(214, 208, 192));
  return y + 5;
}

// Games nearby: hosts on this network (or this computer), each with Join.
static float nearby_rows(float x, float y, float w) {
  y = separator(x, y, w);
  ui_text(x, y, 8, C_DIM, "Games nearby");
  y += 12;
  if (!g_nnearby) {
    ui_text_fit(x, y, 8, C_DIM, w, "None on this network. A game hosted nearby shows here.");
    return y + 12;
  }
  static const char *const k_phase[] = {"lobby", "starting", "racing", "results"};
  for (int i = 0; i < g_nnearby; i++) {
    const Beacon *b = &g_nearby[i].b;
    bool same = b->version == PROTO_VERSION;
    row_bg(x, y + 1, w, i, false);
    ui_text_fit(x, y + 2, 8, C_INK, w - 150, "%s's game", b->name);
    char st[48];
    if (same) snprintf(st, sizeof st, "%d player%s, %s", b->players, b->players == 1 ? "" : "s", k_phase[b->phase & 3]);
    else snprintf(st, sizeof st, "needs %s mod", b->version > PROTO_VERSION ? "a newer" : "an older");
    ui_text_fit(x + w - 146, y + 2, 8, C_DIM, 92, "%s", st);
    if (ui_button_style(x + w - 50, y, 50, 13, "Join", BTN_PRIMARY, false, same)) {
      name_commit();
      join_nearby(i);
    }
    if (ui_hover(x, y, w - 54, 13)) {
      char a[64];
      net_addr_str(&g_nearby[i].from, a, sizeof a);
      if (b->flags & BEACON_RELAY) ui_tooltip("%s hosts through the relay %s, room %.4s.", b->name, b->relay, b->room);
      else ui_tooltip("%s hosts at %s.", b->name, a);
    }
    y += 15;
  }
  return y;
}

static float panel_play(float x, float y, float w) {
  ui_text(x, y, 11, C_INK, "Play with friends");
  y += 16;
  bool relay = g_relay_str[0] != 0;
  if (ui_button_style(x, y, 100, 17, "Host a game", BTN_PRIMARY, false, true)) {
    name_commit();
    start_host(relay ? 0 : DEFAULT_PORT);
  }
  ui_text_fit(x + 108, y + 5, 8, C_DIM, w - 108, relay ? "Gives you a code for friends." : "For players nearby.");
  y += 23;
  if (!ui_dry() && !g_join_field.s[0] && g_focus != &g_join_field) { // the last one joined
    static bool filled;
    if (!filled && g_last_join[0]) snprintf(g_join_field.s, sizeof g_join_field.s, "%s", g_last_join);
    filled = true;
  }
  ui_text(x, y + 3, 8, C_DIM, "Join");
  field_draw(x + 34, y, 176, &g_join_field, relay ? "code or address (Cmd+V)" : "address, like 192.168.1.5");
  bool join = ui_button_style(x + 216, y, w - 216, 14, "Join", BTN_PRIMARY, false, g_join_field.s[0] != 0);
  if (!ui_dry() && g_join_field.entered) {
    g_join_field.entered = false;
    join = g_join_field.s[0] != 0;
  }
  if (join) {
    name_commit();
    start_join(g_join_field.s);
  }
  y += 19;
  ui_text_fit(x, y, 8, C_DIM, w, relay ? "Through the relay %s (Options)." : "Internet play: set a relay in Options.%s",
              relay ? g_relay_str : "");
  y += 12;
  y = nearby_rows(x, y, w);
  y = old_warning(x, y, w);
  if (race_local()->on_map) { // fast travel works on your own too
    y = separator(x, y, w);
    y = goto_rows(x, y, w);
  }
  return y;
}

// The system's text input: on while one of the mod's fields has the keyboard (unless
// the game had it on already).
static void text_input(SDL_Renderer *r) {
  SDL_Window *win = SDL_GetRenderWindow(r);
  if (!win) return;
  if (g_focus && !g_text_started && !SDL_TextInputActive(win)) g_text_started = SDL_StartTextInput(win);
  if (!g_focus && g_text_started) {
    SDL_StopTextInput(win);
    g_text_started = false;
  }
}

static void draw_panel(SDL_Renderer *r);

// Each frame when not in a session: the panel (or its badge), notices, typing.
// ---------------------------------------------------------------- horse cards
//
// The mouse over a horse the game draws (the ranch, the Paddock, the trailer, a
// track): a card beside it with its name, age, hunger and genes. B over a horse makes
// it the first parent; other horses' cards then say what a foal of the two might get.

bool g_horse_cards = true; // Options
static uint64_t g_hover_key; // the horse under the mouse (0 none), for B
static struct {
  uint64_t key;
  char name[16];
  uint8_t card[CARD_GENES];
} g_parent;

// B: the horse under the mouse is the first parent (again: not any more). False when
// there is no horse under the mouse (the key is the game's).
bool parent_key(void) {
  if (!g_hover_key) return false;
  if (g_parent.key == g_hover_key) {
    memset(&g_parent, 0, sizeof g_parent);
    return true;
  }
  CargoAnimal c;
  bool hungry, tired;
  if (!cargo_animal(g_hover_key, &c, &hungry, &tired)) return false;
  g_parent.key = g_hover_key;
  snprintf(g_parent.name, sizeof g_parent.name, "%s", c.name);
  memcpy(g_parent.card, c.genes, sizeof g_parent.card);
  return true;
}

static void draw_horse_card(SDL_Renderer *r) {
  g_hover_key = 0;
  if (!g_horse_cards || g_view_on || g_mouse_down || g_mouse_x < 0 || covered()) return;
  float box[4];
  uint64_t key = race_horse_at(g_mouse_x, g_mouse_y, box);
  if (!key) key = wm_wild_at(g_mouse_x, g_mouse_y, box); // a wild animal on the map
  if (!key) return;
  static uint64_t s_key, s_at;
  static CargoAnimal c;
  static bool ok, hungry, tired;
  if (key != s_key || g_frame_n - s_at >= 15) { // read 4 times a second
    s_key = key;
    s_at = g_frame_n;
    ok = cargo_animal(key, &c, &hungry, &tired);
  }
  if (!ok) return;
  g_hover_key = key;
  char t[CARD_GENES][24], f[8][28];
  int nt = genes_traits(c.genes, t, 8), nf = 0;
  bool foal = g_parent.key && g_parent.key != key;
  if (foal) nf = genes_foal(g_parent.card, c.genes, f, 6);
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, false, 0, 0);
  float k = ui_scale(), w = 156;
  float h = 34 + (nt ? 11.0f * (float)nt : 11) + (foal ? 14 + 11.0f * (float)(nf ? nf : 1) : 0) + 12;
  float x = box[2] / k + 8, y = box[1] / k;
  if (x + w > ui_width() - 4) x = box[0] / k - w - 8; // beside it, on whichever side fits
  if (x < 4) x = 4;
  if (y + h > ui_height() - 4) y = ui_height() - 4 - h;
  if (y < 4) y = 4;
  bool parent = g_parent.key == key;
  ui_box(x, y, w, h, parent ? C_GOLD : C_BAND, 0);
  float tx = x + 7, ty = y + 5, tw = w - 14;
  ui_text_fit(tx, ty, 10, C_INK, tw, "%s%s", c.name, parent ? " (parent)" : "");
  ty += 14;
  int left = c.age != 255 && c.max_age != 255 ? c.max_age - c.age : 99;
  char st[64];
  int n = c.age == 255 ? snprintf(st, sizeof st, "%s", strcmp(c.kind, "Horse") ? c.kind : "")
          : c.max_age == 255 ? snprintf(st, sizeof st, "%d days old", c.age)
                             : snprintf(st, sizeof st, "%d days old, %d left", c.age, left > 0 ? left : 0);
  if (n > 0 && (hungry || tired))
    snprintf(st + n, sizeof st - (size_t)n, "%s%s%s", st[0] ? ". " : "", hungry ? "Hungry" : "",
             tired ? (hungry ? ", tired" : "Tired") : "");
  ui_text_fit(tx, ty, 8, left <= 2 || hungry || tired ? C_RED : C_DIM, tw, "%s", st);
  ty += 13;
  if (!nt) {
    ui_text_fit(tx, ty, 8, C_DIM, tw, "Genes not known");
    ty += 11;
  }
  for (int i = 0; i < nt; i++, ty += 11) ui_text_fit(tx, ty, 8, C_INK, tw, "%s", t[i]);
  if (foal) {
    ty += 3;
    ui_rect(tx, ty - 2, tw, 1, rgb(214, 208, 192));
    ui_text_fit(tx, ty, 8, C_GOLD, tw, "A foal with %s:", g_parent.name);
    ty += 11;
    if (!nf) {
      ui_text_fit(tx, ty, 8, C_DIM, tw, "genes not known");
      ty += 11;
    }
    for (int i = 0; i < nf; i++, ty += 11) ui_text_fit(tx, ty, 8, C_INK, tw, "%s", f[i]);
  }
  ui_text_fit(tx, ty + 1, 7, C_DIM, tw, parent ? "B: unpick" : foal ? "B: pick this one instead" : "B: pick as a parent");
  ui_end();
}

void draw_offline(SDL_Renderer *r) {
  toast_watch();
  wm_draw(r);
  if (g_off_panel) draw_panel(r);
  else draw_badge(r);
  draw_toasts(r, false);
  draw_horse_card(r);
  ui_tooltip_draw(r, g_out_w, g_out_h);
  text_input(r);
  race_draw_cursor(r);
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
  ui_box(6, y, 76 + tw, 16, C_BAND, 0);
  if (ui_button(8, y + 2, 60, 12, "MP (Tab)", false, true)) {
    if (g_mode == MODE_OFF) g_off_panel = true;
    else g_panel = true;
  }
  ui_text(74, y + 4, 8, sc, "%s", t);
  g_panel_x0 = 6 * ui_scale();
  g_panel_y0 = y * ui_scale();
  g_panel_x1 = (82 + tw) * ui_scale();
  g_panel_y1 = (y + 16) * ui_scale();
  ui_end();
  g_click = false;
}

// Each frame: the mod's boxes over the game (view: the race view covers the game).
void panel_frame(SDL_Renderer *r, bool view) {
  State *s = &g_st;
  toast_watch();
  // One click, one box: the topmost under it (by last frame's boxes) gets it. Top
  // down: the Say bar, the trade box, the panel, the race view.
  bool click = g_click;
  float qx = g_click_x, qy = g_click_y;
#define CLICK_IN(n) (qx >= n##_x0 && qx < n##_x1 && qy >= n##_y0 && qy < n##_y1)
  bool click_chat = click && chat_hit(qx, qy);
  bool click_trade = click && !click_chat && CLICK_IN(g_trade);
  bool click_below = click && !click_chat && !click_trade;
  bool click_panel = click_below && CLICK_IN(g_panel);
#undef CLICK_IN
  g_click = click_below && !click_panel;
  if (view) draw_race_view(r);
  wm_draw(r);
  g_click = click_below;
  if (g_panel && (!view || s->phase == PH_RESULTS || s->phase == PH_COUNTDOWN || s->phase == PH_LOBBY))
    draw_panel(r);
  else if (!view) draw_badge(r);
  else g_panel_x0 = g_panel_y0 = g_panel_x1 = g_panel_y1 = 0;
  draw_trade(r, click_trade);
  chat_update();
  draw_chat(r, click_chat);
  draw_toasts(r, view);
  draw_horse_card(r);
  ui_tooltip_draw(r, g_out_w, g_out_h);
  text_input(r);
  race_draw_cursor(r); // the game's cursor, again, over all of the mod's boxes
  g_click = false; // a click is for this frame's buttons only
}

bool mp_event(const SDL_Event *e) {
  if (g_focus && e->type == SDL_EVENT_TEXT_INPUT) {
    field_text(e->text.text);
    return true;
  }
  if (g_focus && (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP)) {
    field_key(&e->key); // typing: the game does not see these keys
    return true;
  }
  if (e->type == SDL_EVENT_KEY_DOWN || e->type == SDL_EVENT_KEY_UP) {
    if (wm_key(e)) return true; // M: the world map (Escape closes it)
    if (e->key.scancode == 43) { // Tab
      if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) {
        if (g_mode == MODE_OFF) g_off_panel = !g_off_panel;
        else g_panel = !g_panel;
      }
      return true;
    }
    if (e->key.scancode == 41) { // Escape: the topmost of the mod's boxes closes
      static bool taken;         // its key up goes where its key down went
      if (e->type == SDL_EVENT_KEY_UP) {
        bool t = taken;
        taken = false;
        return t || g_view_on;
      }
      if (e->key.repeat) return taken || g_view_on;
      taken = true;
      if (trade_escape()) return true;
      if (g_sel) {
        g_sel = false;
        return true;
      }
      if (g_view_on) {
        if (g_st.phase == PH_LOBBY) g_lineup = false;
        else g_hide_race = g_st.race_id;
        return true;
      }
      taken = false;
      return false;
    }
    if (g_sel && g_view_on && (e->key.scancode == 79 || e->key.scancode == 80)) { // Right, Left
      if (e->type == SDL_EVENT_KEY_DOWN) g_sel_step = e->key.scancode == 79 ? 1 : -1;
      return true;
    }
    if (e->key.key == 'b' && !g_focus && g_hover_key) { // B over a horse: the first parent
      if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && !parent_key()) return false;
      return true;
    }
    if (e->key.key == 't' && in_session()) { // T: say something
      if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) chat_open();
      return true;
    }
    return g_view_on; // the shared race is on screen: keep keys from the game
  }
  if (e->type == SDL_EVENT_MOUSE_MOTION) {
    g_mouse_x = e->motion.x * (float)g_out_w / (float)(g_win_w ? g_win_w : 1);
    g_mouse_y = e->motion.y * (float)g_out_h / (float)(g_win_h ? g_win_h : 1);
    if (!g_view_on) wm_mouse(e, g_mouse_x, g_mouse_y); // drag-pan the zoomed world map
    return false; // the game draws the cursor, so it follows the mouse
  }
  if ((e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP) &&
      e->button.button == SDL_BUTTON_LEFT)
    g_mouse_down = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
  if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN || e->type == SDL_EVENT_MOUSE_BUTTON_UP) {
    float px = e->button.x * (float)g_out_w / (float)(g_win_w ? g_win_w : 1);
    float py = e->button.y * (float)g_out_h / (float)(g_win_h ? g_win_h : 1);
    g_mouse_x = px;
    g_mouse_y = py;
    bool in_chat = chat_hit(px, py); // the Say bar, or a shared horse's buttons
    // a click anywhere else ends typing (a click on a field takes it again)
    if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN && !in_chat) g_focus = NULL;
    bool inside = in_chat || (px >= g_panel_x0 && px < g_panel_x1 && py >= g_panel_y0 && py < g_panel_y1) ||
                  (px >= g_trade_x0 && px < g_trade_x1 && py >= g_trade_y0 && py < g_trade_y1);
    if (!inside && !g_view_on && wm_mouse(e, px, py)) return true; // the world map is open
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
  if (e->type == SDL_EVENT_MOUSE_WHEEL) {
    bool over = g_mouse_x >= g_panel_x0 && g_mouse_x < g_panel_x1 && g_mouse_y >= g_panel_y0 && g_mouse_y < g_panel_y1;
    bool panel_open = g_mode == MODE_OFF ? g_off_panel : g_panel;
    if (over && panel_open && g_scroll_max > 0) {
      g_scroll -= e->wheel.y * 16;
      return true;
    }
    if (!over && !g_view_on && wm_wheel(e->wheel.y)) return true; // the world map, or the map view's width
    return g_view_on || over;
  }
  return false;
}
