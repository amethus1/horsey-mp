// What the mod draws over the game: the panel, the race and line-up view, the
// inspect card, chat, the Records box, and which box a click or key goes to.
#include "mp_internal.h"

// UI
bool g_panel = true;
bool g_view_on;
static float g_panel_x0, g_panel_y0, g_panel_x1, g_panel_y1; // output px, last frame
static bool g_click;
float g_click_x, g_click_y; // output px
int g_out_w = 1440, g_out_h = 810, g_win_w = 1440, g_win_h = 810;
float g_cam = 39;
static bool g_board; // the Records box is open
static float g_board_x0, g_board_y0, g_board_x1, g_board_y1; // the Records box, output px

// UI state
bool g_lineup;          // the line-up view is open (before a race)
uint32_t g_hide_race;   // the player left this race's view for their own game
bool g_sel;             // a horse is picked for its inspect card
uint32_t g_sel_id;
int g_sel_h;
bool g_options;         // the panel's Options are open
float g_mouse_x = -1, g_mouse_y = -1; // output px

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

void chat_send(const char *text) {
  static int64_t last;
  while (*text == ' ') text++;
  if (!*text || !in_session() || now_ms() - last < 400) return;
  last = now_ms();
  char body[CHAT_LEN] = {0};
  snprintf(body, sizeof body, "%s", text);
  send_all(PK_CHAT, body, sizeof body);
  chat_add(g_me.id, g_me.name, body);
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
}

// Their last line, while it is fresh ("" none).
const char *chat_recent(uint32_t id) {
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

float separator(float x, float y, float w) {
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
bool g_off_panel; // the panel is closed until the player opens it (Tab)

static void draw_badge(SDL_Renderer *r);
void draw_offline(SDL_Renderer *r) {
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

// Each frame: the mod's boxes over the game (view: the race view covers the game).
void panel_frame(SDL_Renderer *r, bool view) {
  State *s = &g_st;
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
