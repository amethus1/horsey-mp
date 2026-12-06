// The wire protocol (src/proto.c): the packet types and the structs that travel, all
// packed. Players need the same PROTO_VERSION to see each other: change it with any
// change to these structs or to what a packet means.
#pragma once
#include "cargo.h"     // ITEMS
#include "horsecode.h" // HORSE_GAME_MAX
#include "net.h"   // NetAddr
#include "race.h"  // MY_MAX_HORSES, RACE_LANES, Rgba

#include <stdbool.h>
#include <stdint.h>
#define MP_MAX 8
#define NAME_LEN 16
#define MAGIC 0x31524d48u // "HMR1"
#define DEFAULT_PORT 47800

enum { PH_LOBBY = 0, PH_COUNTDOWN, PH_RACING, PH_RESULTS };
enum { PK_INFO = 1, PK_STATE, PK_PING, PK_PONG, PK_POSE, PK_BYE, PK_TRUCK, PK_CARGO, PK_ANIMAL, PK_GOT, PK_CHAT, PK_LOAN, PK_ACK, PK_SHARE };
#define PROTO_VERSION 15 // players need the same mod version to see each other
#define CHAT_LEN 96 // PK_CHAT: one line of text, ended by a 0

// PK_SHARE: a horse shared in the chat, to everyone (a sure message, passed on by the
// host like a line of chat): its name (NAME_LEN bytes, ended by a 0), the length of the
// game's save of it (u16) and that save (up to HORSE_GAME_MAX bytes). Whoever it
// reaches, the host too, checks the save (horse_check) before keeping it or passing it on.
#define SHARE_HDR (NAME_LEN + 2)
#define SHARE_MAX (SHARE_HDR + HORSE_GAME_MAX)
// The body for a horse: its length (0: the save does not pass horse_check, or no room).
int share_pack(const char *name, const uint8_t *game, int len, uint8_t *out, int cap);
// A body as it came: the save's length (0: not a good one; why says what is wrong), the
// name (printable, never empty) and the save, checked.
int share_unpack(const uint8_t *in, int len, char name[NAME_LEN], uint8_t *game, int cap, char *why, size_t why_n);

// Messages that must arrive (PK_CHAT, PK_LOAN, PK_SHARE) start with this: who it is for (0 =
// everyone) and the sender's number for it. Each player it reaches answers PK_ACK with
// the same header (to = the sender), and the sender sends it again until they have.
typedef struct __attribute__((packed)) {
  uint32_t to;
  uint32_t msg;
} SureHdr;
#define SURE_BODY SHARE_MAX // the most a sure message carries after its header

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
  char place[20];       // the game's name for where they are ("Lasso-Mart"), "" the map
  uint8_t hgenes[MY_MAX_HORSES][8]; // their horses' racing genes (genes.h, 4 bits each)
  uint8_t hgenes_ok;    // bit k: hgenes[k] is known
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
  uint8_t auto_in;       // lobby: everyone is ready, the race starts by itself in this many s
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

// PK_ANIMAL (a piece of the packed animal follows) and PK_GOT, see src/session.c. A
// packed animal (up to PARCEL_CAP bytes) goes in pieces of PIECE bytes, the last one
// shorter, each in its own packet; the receiver puts them together (animal_piece) and
// answers PK_GOT once it has them all. The giver sends every piece again until then.
#define PARCEL_CAP 4096
#ifndef PIECE // (a test build may make it smaller, to see more pieces)
#define PIECE 1000
#endif
typedef struct __attribute__((packed)) {
  uint32_t to, trade;
  uint8_t idx; // which of the trade's animals
  uint8_t ok;  // PK_GOT: 1 it is in their trailer, 0 their game could not make it
  uint16_t len;   // PK_ANIMAL: this piece's bytes, which follow
  uint16_t off;   // ... where they go in the packed animal (a multiple of PIECE)
  uint16_t total; // ... and the packed animal's length
} AnimalHdr;

// Pieces coming in. animal_piece puts one in its place; once a parcel has every piece
// it returns the packed animal (*len its length; good until the next call), else
// NULL. A piece that is not what a piece can be is dropped; one whose total differs
// from the pieces before starts that parcel over; with every slot taken the oldest
// goes.
#define ASSEMBLIES 4
typedef struct {
  bool used;
  uint32_t from, trade;
  uint8_t idx;
  uint16_t total;
  uint32_t have; // bit k: piece k is in
  int64_t ms;   // the last piece
  uint8_t data[PARCEL_CAP];
} Assembly;
int animal_pieces(int total); // how many pieces a packed animal takes
const uint8_t *animal_piece(Assembly *as, int n, uint32_t from, const AnimalHdr *a, const uint8_t *piece, int plen,
                            int64_t now, int *len);

// The session on the wire: only the players there are and the trades under way. Each
// player's Info travels as the bytes that changed since a "base", a copy of it both
// sides keep: the host makes a new base when the changes grow, every few seconds and
// when someone joins, and sends it whole twice. With bases NULL every Info goes whole.
typedef struct {
  uint32_t id;    // 0 = free
  uint8_t no;     // which base of theirs this is
  bool have;      // (receiver) this base arrived
  uint8_t fulls;  // (sender) times left to send it whole
  int64_t renew;  // (sender) when to make a new one
  Info info;
} InfoBase;
typedef struct {
  InfoBase b[MP_MAX];
  uint32_t ids[MP_MAX]; // (sender) who was in the last packet, to see newcomers
  uint8_t turn;         // (sender) who goes first in the next packet
} Bases;
// The most one packet carries, its Hdr included. About 1200 bytes travel whole on any
// path (the relay adds 12); a bigger packet is cut into pieces on the way and lost
// whole when any piece is.
#define WIRE_MAX 1180
// A state packet with bases is never longer than this (without them, every Info goes
// whole: for tests and small sessions).
#define STATE_MAX (WIRE_MAX - (int)sizeof(Hdr))
int state_pack(const State *s, Bases *bases, int64_t now, uint8_t *out, int cap);
// s holds the last state on the way in (players whose Info cannot be made from this
// packet keep theirs) and the new one on the way out; a bad packet changes nothing.
bool state_unpack(const uint8_t *in, int len, State *s, Bases *bases);
// What came off the network, made safe for the rest of the mod.
void info_clean(Info *p);
void state_clean(State *s);
// Who may send this (uses the session's roster, src/session.c).
bool sender_ok(const Hdr *h, const NetAddr *from);

// Games nearby: what a host tells the local network once a second (net_beacon). Its
// own magic and a layout that never changes, so any version of the mod can read it
// (and say a game needs another version).
#define BEACON_MAGIC 0x42504d48u // "HMPB"
typedef struct __attribute__((packed)) {
  uint32_t magic;
  uint8_t version; // the host's PROTO_VERSION
  uint8_t players; // in the game now, the host too
  uint8_t phase;   // PH_*
  uint8_t flags;   // BEACON_RELAY: join with room through relay (else at the address it came from)
  uint32_t id;     // the host's player id
  char room[4];
  char name[16];   // the host's name
  char relay[48];
} Beacon;
#define BEACON_RELAY 1
// buf as a Beacon, strings ended and checked; false if it is not one.
bool beacon_read(const void *buf, int len, Beacon *out);

// A place name from Info.place as it reads after "at" ("the Saloon", "Lasso-Mart").
const char *place_text(const char *name);
