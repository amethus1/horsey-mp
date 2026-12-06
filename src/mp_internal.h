// Shared between the multiplayer files (src/mp.c, proto.c, session.c, trade.c,
// records.c, panel.c). Not for the rest of the mod: that uses mp.h.
#pragma once
#include "mp.h"
#include "proto.h"

#include "hmp.h"
#include "cargo.h"
#include "genes.h"
#include "sound.h"
#include "game.h"
#include "map.h"
#include "net.h"
#include "plat.h"
#include "race.h"
#include "view.h"

#include <math.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ctype.h>

#define COUNTDOWN_MS 5000
#define RESULTS_MS 15000
#define RESULTS_MIN_MS 3000 // the host's Next race waits this long: every game sees the results
#define AUTO_START_MS 10000 // auto-start: time to bet once everyone is ready
#define FINISH_GRACE_MS 30000 // others get this long after the first horse finishes
#define STALL_MS 15000        // a horse that gains less than STALL_GAIN of the track in
#define STALL_GAIN 0.1f       // this long is out: fallen, or on its back and kicking
                              // itself along (a running horse gains about half the
                              // track in that time; a horse that falls can get up again)
#define RACE_MAX_MS 180000
#define DROP_MS 8000 // a player not heard from for this long has left
#define MONEY_PATH PATH_MONEY // game.h

void hmp_click_world(float wx, float wy); // hook.c: click at game world coordinates
void hmp_drag_world(float x1, float y1, float x2, float y2); // hook.c: hover, then drag
void hmp_drag_world_hold(float x1, float y1, float x2, float y2, int hold, int steps); // ... long press

enum { MODE_OFF = 0, MODE_HOST, MODE_CLIENT };

// Host: a player in the session (local: the host itself).
typedef struct {
  bool used, local;
  Info info;
  NetAddr addr;
  int64_t last_ms;
} Slot;

// Another player's horse, as last heard (PK_POSE).
typedef struct {
  uint32_t id, race;
  int horse;
  uint32_t seq; // the sender's packet number of the pose we have
  int64_t ms;
  HorsePose pose;
} Remote;
#define REMOTE_MAX (MP_MAX * MY_MAX_HORSES)

// A place the panel can take the truck to (src/mp.c, travel).
typedef struct {
  const char *label;
  float x, y;   // truck position on the map (Crispr+1202e8,2f8,28)
  float ex, ey; // its entrance on screen, world units
} Place;

// A horse on screen: a player and which of their horses (src/mp.c, entries()).
typedef struct {
  uint32_t id;
  int h;
} Entry;

// The record book (src/records.c): a horse, and a bettor.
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

// An animal on its way to another game (src/session.c, parcels). Kept in
// HMP_HOME/parcels.bin until the other game has it: if this game closes first, it goes
// back into the trailer the next time the truck is on the map.
typedef struct {
  bool used;
  bool saved;   // in parcels.bin
  bool orphan;  // from parcels.bin: the game closed while it was on its way
  uint32_t to, trade;
  uint8_t idx;
  char to_name[NAME_LEN]; // who it was for
  char name[16];
  uint32_t dna; // cargo_dna as it left (0 not known)
  int twins;    // animals of its name and dna left in the trailer then (clones)
  int len;
  uint8_t data[PARCEL_CAP];
  int64_t first_ms, last_ms;
} Parcel;
typedef struct {
  uint32_t trade, from;
} Expect; // a trade whose animals I may receive
#define OUT_MAX 16 // two trades of four animals each, and loans going back, at once

// Loans (src/trade.c); a returned animal travels as a parcel with idx | RETURN_BIT.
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

#define HIST_N 6 // trades kept in memory, for the Records box (src/trade.c)

static inline Rgba rgb(int r, int g, int b) { return (Rgba){(uint8_t)r, (uint8_t)g, (uint8_t)b, 255}; }
#define C_INK rgb(30, 30, 30)
#define C_DIM rgb(115, 115, 115)
#define C_RED rgb(200, 40, 60)
#define C_GREEN rgb(20, 130, 40)
#define C_BLUE rgb(69, 97, 232)
#define C_PAPER ((Rgba){252, 250, 240, 240})

// ---------------------------------------------------------------- session.c
// the session, the roster, receiving, parcels, setup
extern int g_mode;
extern State g_st;
extern NetAddr g_host_addr;
extern char g_host_str[64];
extern int64_t g_offset;
extern int64_t g_last_info_ms, g_last_ping_ms, g_last_state_ms, g_joined_ms;
extern Slot g_slot[MP_MAX];
extern char g_relay_str[96];
void send_pk(const NetAddr *to, int type, const void *body, size_t len);
Slot *slot_by_id(uint32_t id);
const Info *player(uint32_t id);
bool in_session(void);
void host_update(int64_t now);
void receive(int64_t now);
void send_all(int type, const void *body, size_t len);
void send_to(uint32_t id, int type, const void *body, size_t len);
extern Parcel g_out[OUT_MAX];
extern Expect g_expect[8];
extern int g_expect_n;
extern bool g_deaf;
void parcel_send(Parcel *p);
void parcels_tick(void);
void parcels_load(void);
void on_animal(const Hdr *h, const uint8_t *body, int len);
void on_got(const Hdr *h, const uint8_t *body, int len);
void set_name(const char *name);
void cfg_load(char *name, size_t nn);
void cfg_save(void);
void cfg_tick(void);
bool host_lost(void);
void rejoin(void);
// Games nearby (session.c): hosts heard on the local network while not in a session.
#define NEARBY_MAX 8
typedef struct {
  Beacon b;
  NetAddr from; // where it came from: the host's address (unless it plays through a relay)
  int64_t seen;
} Nearby;
extern Nearby g_nearby[NEARBY_MAX];
extern int g_nnearby;
void nearby_tick(bool look); // once a frame; look: the list is on screen
bool join_nearby(int i);
// The options other than the session's own (mp.c): one key=value line each.
void opt_load(const char *key, const char *value);
void opt_save(char *out, size_t n);
bool start_host(int port);
bool start_join(const char *addr);
void leave_session(const char *why);
void session_tick(void); // once a frame in a session
extern char g_last_join[64]; // the code or address last joined (mp.cfg)
// A message that must arrive (proto.h, SureHdr): to one player, or to = 0 everyone.
void send_sure(uint32_t to, int type, const void *body, size_t len);
void sure_tick(void); // once a frame: send again what has not been answered

// ---------------------------------------------------------------- mp.c
// this player, the host's race, travel, the line-up and race entries
extern Info g_me;
extern bool g_lane_manual;
extern int g_manual_lane;
extern int g_old_want;
extern bool g_old_want_set;
extern bool g_role_chosen;
extern bool g_start_request;
extern bool g_end_request;
extern bool g_next_request; // host: the results are over (Next race)
extern bool g_skip_tips;
extern bool g_horse_cards; // a card on hovering a horse (panel.c)
extern bool g_horse_codes; // share and add horses by code (panel.c)
bool parent_key(void);      // B over a horse: it is the first parent (again: not)
extern bool g_auto_start;   // host: start races by themselves once everyone is ready
extern int g_repeat_stake;  // my last stake, and on what, for Repeat
extern uint32_t g_repeat_on;
extern int g_repeat_horse;
void host_auto_start(int64_t now);
extern int g_last_payout;
extern int g_last_stake;
extern uint32_t g_last_bet_on;
extern int g_last_bet_horse;
extern uint64_t g_frame_n;
extern char g_note[128];
extern int64_t g_note_ms;
int64_t now_ms(void);
int64_t host_now(void);
void note(const char *msg);
int money_get(void);
bool money_set(int v);
int lane_of(uint32_t id, int h);
int lane_any(uint32_t id);
void horse_name(char *out, size_t cap, uint32_t id, int h, bool several);
void host_start(int64_t now);
void host_racing(int64_t now);
void on_pose(const Hdr *h, const uint8_t *body, int len, const uint8_t *raw, int rawlen);
extern const Place k_places[2];
void travel_start(int i);
extern bool g_auto_enter;
int entries(Entry *e);
const HorsePose *entry_pose(const Entry *e);
Rgba entry_col(const Entry *e);

// ---------------------------------------------------------------- trade.c
// trades, what is in the trucks, loans, the trade history, the trade box
uint32_t trade_hash(const Trade *t);
bool trading(uint32_t id);
void host_trades(int64_t now);
extern float g_trade_x0, g_trade_y0, g_trade_x1, g_trade_y1;
const Trade *my_trade(void);
void trade_start(uint32_t with);
void trade_stop(void);
void trade_say(const char *fmt, ...) HMP_PRINTF(1, 2);
extern CargoAnimal g_my_cargo[CARGO_MAX];
extern int g_my_ncargo;
void on_cargo(uint32_t from, const uint8_t *body, int len);
void cargo_tick(void);
extern Loan g_loan[LOAN_MAX];
void loans_save(void);
void loans_load(void);
Loan *loan_find(bool mine, const char *other, uint32_t trade, int idx);
const Info *player_named(const char *name);
void loan_give_back(Loan *l);
void loan_call_back(Loan *l);
void on_loan_call(const Hdr *h, const uint8_t *body, int len);
extern char g_hist[HIST_N][200];
extern int g_nhist;
void hist_load(void);
void trade_update(void);
void draw_trade(SDL_Renderer *r, bool click);
bool trade_escape(void);

// ---------------------------------------------------------------- records.c
// the payout split, stakes and odds, the record book
extern uint32_t g_pay_id[MP_MAX];
extern int32_t g_pay_amt[MP_MAX];
extern int g_npay;
int64_t pool_split(uint32_t winner, int win_horse);
int stake_on(uint32_t racer, int h, bool locked_only);
extern int g_lane_stake[RACE_LANES];
extern uint32_t g_lane_stake_race;
void keep_lane_stakes(void);
int pool_now(bool locked_only);
extern Rec g_rec[REC_MAX];
extern int g_nrec;
extern Bettor g_bettor[BETTOR_MAX];
extern int g_nbettor;
Rec *rec_for(uint32_t id, int h, bool create);
void records_load(void);
void update_records(void);
void odds_text(char *out, size_t n, int stake, int pool);
const char *place_name(int p);

// ---------------------------------------------------------------- panel.c
// the panel and the mod's other boxes
extern bool g_panel;
extern float g_panel_box[4]; // the panel as drawn on frame g_panel_frame: x0, y0, x1, y1 (UI units)
// x for a box (UI units) that keeps clear of the panel when it is open and beside it.
float panel_dodge(float x, float y, float w, float h, float gap);
extern uint64_t g_panel_frame;
extern bool g_view_on;
extern float g_click_x, g_click_y;
extern int g_out_w, g_out_h, g_win_w, g_win_h;
extern float g_cam;
extern bool g_lineup;
extern uint32_t g_hide_race;
extern bool g_sel;
extern uint32_t g_sel_id;
extern int g_sel_h;
enum { TAB_RACE, TAB_RECORDS, TAB_OPTIONS };
extern int g_tab, g_rec_tab, g_opt_tab;
extern float g_panel_ox, g_panel_oy;
extern float g_mouse_x, g_mouse_y;
void chat_send(const char *text);
void chat_open(void);
void on_chat(const Hdr *h, const uint8_t *body, int len);
void on_share(const Hdr *h, const uint8_t *body, int len); // PK_SHARE, checked (proto.h)
const char *chat_recent(uint32_t id);
float separator(float x, float y, float w);
extern bool g_off_panel;
void draw_offline(SDL_Renderer *r);
void panel_frame(SDL_Renderer *r, bool view);
