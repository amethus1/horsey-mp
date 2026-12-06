// The multiplayer files: the session on the wire (state_pack / state_unpack and the
// clean-up of what comes off the network, src/proto.c), trades (offer_checked,
// trade_hash, src/trade.c), the betting pool's payout (host_results in src/mp.c,
// pool_split in src/records.c), and the packet receiver as a whole (src/session.c).
// host_results and offer_checked are static, so this file compiles mp.c and trade.c
// itself to reach them; nothing in them changes for it. The Makefile links the rest.
#include "../src/mp.c"
#include "../src/trade.c"

#include "test.h"

static uint8_t g_wire[sizeof(State) + 256];

// ---------------------------------------------------------------- state on the wire

static int wire_size(int n) {
  return (int)offsetof(State, p) + n * (int)(sizeof(Info) + 4) + 1 + TRADES * (int)(1 + sizeof(Trade));
}

// A state of random bytes with n players and some trades under way.
static void random_state(State *s, int n) {
  t_fill(s, sizeof *s);
  s->n = (uint8_t)n;
  for (int i = 0; i < TRADES; i++) s->trade[i].status = (uint8_t)t_below(TR_OFF + 1);
}

// What the other side should see: only the players there are and the trades under way.
static void expected_state(const State *s, State *e) {
  memset(e, 0, sizeof *e);
  memcpy(e, s, offsetof(State, p));
  memcpy(e->p, s->p, sizeof(Info) * s->n);
  memcpy(e->payout, s->payout, 4u * s->n);
  for (int i = 0; i < TRADES; i++)
    if (s->trade[i].status != TR_FREE) e->trade[i] = s->trade[i];
}

static void test_state_round_trip(void) {
  static State s, e, out;
  int bad = 0;
  for (int it = 0; it < 400; it++) {
    int n = it < 4 ? (int[]){0, 1, 2, MP_MAX}[it] : (int)t_below(MP_MAX + 1);
    random_state(&s, n);
    if (it == 0)
      for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_FREE;
    int len = state_pack(&s, g_wire, (int)sizeof g_wire);
    int trades = 0;
    for (int i = 0; i < TRADES; i++) trades += s.trade[i].status != TR_FREE;
    bad += len != (int)offsetof(State, p) + n * (int)(sizeof(Info) + 4) + 1 + trades * (int)(1 + sizeof(Trade));
    t_fill(&out, sizeof out);
    bad += !state_unpack(g_wire, len, &out);
    expected_state(&s, &e);
    bad += memcmp(&out, &e, sizeof out) != 0;
  }
  CHECK_EQ_INT(bad, 0);
  // two players fit in one ordinary network packet
  random_state(&s, 2);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_FREE;
  s.trade[0].status = TR_OPEN;
  CHECK(state_pack(&s, g_wire, (int)sizeof g_wire) <= 1200);
}

static void test_state_short_buffers(void) {
  static State s, out, keep;
  random_state(&s, 3);
  // the packer wants room for every trade, under way or not
  CHECK_EQ_INT(state_pack(&s, g_wire, wire_size(3) - 1), -1);
  CHECK_EQ_INT(state_pack(&s, g_wire, 0), -1);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_ASKED;
  int len = state_pack(&s, g_wire, wire_size(3));
  CHECK_EQ_INT(len, wire_size(3));
  // every cut is refused, and so is one byte too many; a refusal leaves s alone
  t_fill(&keep, sizeof keep);
  int bad = 0;
  for (int n = 0; n <= len + 1; n++) {
    if (n == len) continue;
    uint8_t *cut = malloc((size_t)n + 1);
    memcpy(cut, g_wire, (size_t)(n <= len ? n : len));
    cut[n < len ? n : len] = 0;
    out = keep;
    bad += state_unpack(cut, n, &out);
    bad += memcmp(&out, &keep, sizeof out) != 0;
    free(cut);
  }
  CHECK_EQ_INT(bad, 0);
  CHECK(state_unpack(g_wire, len, &out));
}

static void test_state_bad_counts(void) {
  static State s, out;
  random_state(&s, 2);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_FREE;
  s.trade[1].status = TR_OPEN;
  int len = state_pack(&s, g_wire, (int)sizeof g_wire);
  CHECK(state_unpack(g_wire, len, &out));
  int n_at = (int)offsetof(State, n);
  int count_at = (int)offsetof(State, p) + 2 * (int)(sizeof(Info) + 4);
  // more players than there is room for
  for (int n = 0; n < 256; n++) {
    g_wire[n_at] = (uint8_t)n;
    bool ok = state_unpack(g_wire, len, &out);
    CHECK(!ok || n == 2);
  }
  g_wire[n_at] = 2;
  // more players than there is room for, with every byte for them there
  const int many[] = {MP_MAX + 1, MP_MAX + 2, 40, 255};
  for (size_t m = 0; m < sizeof many / sizeof many[0]; m++) {
    int bytes = wire_size(many[m]) - TRADES * (int)(1 + sizeof(Trade));
    uint8_t *big = calloc(1, (size_t)bytes);
    memcpy(big, g_wire, offsetof(State, p));
    big[n_at] = (uint8_t)many[m];
    CHECK(!state_unpack(big, bytes, &out)); // no trades: the count byte is the last, 0
    free(big);
  }
  // trade counts and slots
  CHECK_EQ_INT(g_wire[count_at], 1);
  CHECK_EQ_INT(g_wire[count_at + 1], 1);
  for (int slot = 0; slot < 256; slot++) {
    g_wire[count_at + 1] = (uint8_t)slot;
    CHECK(state_unpack(g_wire, len, &out) == (slot < TRADES));
  }
  g_wire[count_at + 1] = 1;
  for (int c = 0; c < 256; c++) {
    g_wire[count_at] = (uint8_t)c;
    CHECK(state_unpack(g_wire, len, &out) == (c == 1));
  }
  // a big count with the bytes for it is still refused past TRADES
  static uint8_t big[sizeof(State) + 4096];
  memcpy(big, g_wire, (size_t)count_at);
  big[count_at] = TRADES + 1;
  for (int k = 0; k <= TRADES; k++) {
    big[count_at + 1 + k * (1 + (int)sizeof(Trade))] = (uint8_t)(k % TRADES);
    memset(big + count_at + 2 + k * (1 + (int)sizeof(Trade)), 0, sizeof(Trade));
  }
  CHECK(!state_unpack(big, count_at + 1 + (TRADES + 1) * (1 + (int)sizeof(Trade)), &out));
}

// What info_clean and state_clean promise the rest of the mod.
static bool info_ok(const Info *p) {
  if (p->name[NAME_LEN - 1] || p->nh > MY_MAX_HORSES || p->bet_horse >= MY_MAX_HORSES || p->bet < 0)
    return false;
  for (int k = 0; k < MY_MAX_HORSES; k++) {
    float pr;
    memcpy(&pr, &p->progress[k], 4);
    if (p->hname[k][15] || !isfinite(pr) || p->lane[k] >= 16) return false;
  }
  return true;
}

static bool state_ok(const State *s) {
  if (s->n > MP_MAX || s->phase > PH_RESULTS) return false;
  for (int i = 0; i < MP_MAX; i++)
    if (!info_ok(&s->p[i])) return false;
  for (int i = 0; i < RACE_LANES; i++)
    if (s->lane_horse[i] >= MY_MAX_HORSES || s->lane_place[i] < 0 || s->lane_place[i] > 8) return false;
  return true;
}

static void test_clean(void) {
  static State s;
  int bad = 0;
  for (int it = 0; it < 2000; it++) {
    t_fill(&s, sizeof s);
    if (it % 3 == 0) { // NaNs and infinities where the progress is
      float v[] = {NAN, INFINITY, -INFINITY, 1e38f};
      for (int i = 0; i < MP_MAX; i++)
        for (int k = 0; k < MY_MAX_HORSES; k++) memcpy(&s.p[i].progress[k], &v[t_below(4)], 4);
    }
    Info one = s.p[0];
    info_clean(&one);
    bad += !info_ok(&one);
    state_clean(&s);
    bad += !state_ok(&s);
  }
  CHECK_EQ_INT(bad, 0);
  // good values are left as they are
  Info p;
  memset(&p, 0, sizeof p);
  strcpy(p.name, "Alice");
  p.nh = 3;
  p.bet_horse = 2;
  p.bet = 25;
  p.lane[1] = 15;
  float pr = 0.5f;
  memcpy(&p.progress[1], &pr, 4);
  Info q = p;
  info_clean(&q);
  CHECK(memcmp(&p, &q, sizeof p) == 0);
}

// ---------------------------------------------------------------- trades

static void test_offer_checked(void) {
  Info p;
  memset(&p, 0, sizeof p);
  p.money = 50;
  p.offer.cash = 80;
  CHECK_EQ_INT(offer_checked(&p).cash, 50);
  p.offer.cash = -5;
  CHECK_EQ_INT(offer_checked(&p).cash, 0);
  p.offer.cash = 50;
  CHECK_EQ_INT(offer_checked(&p).cash, 50);
  p.money = -1; // unknown: not cut
  p.offer.cash = 80;
  CHECK_EQ_INT(offer_checked(&p).cash, 80);

  const int16_t have[ITEMS] = {3, -1, 0, 10, 2}, give[ITEMS] = {5, 1, -2, 10, 1},
                want[ITEMS] = {3, 0, 0, 10, 1};
  memcpy(p.items, have, sizeof have);
  memcpy(p.offer.item, give, sizeof give);
  Offer o = offer_checked(&p);
  for (int i = 0; i < ITEMS; i++) CHECK_EQ_INT(o.item[i], want[i]);

  // the same animal twice counts once; lend bits only for animals given
  const uint32_t an[OFFER_ANIMALS] = {7, 7, 0, 9};
  memcpy(p.offer.animal, an, sizeof an);
  p.offer.lend = 0xff;
  p.offer.pad = 5;
  o = offer_checked(&p);
  CHECK(o.animal[0] == 7 && o.animal[1] == 0 && o.animal[2] == 0 && o.animal[3] == 9);
  CHECK_EQ_INT(o.lend, 0x9);
  CHECK_EQ_INT(o.pad, 0);
  const uint32_t an2[OFFER_ANIMALS] = {4, 5, 4, 5};
  memcpy(p.offer.animal, an2, sizeof an2);
  o = offer_checked(&p);
  CHECK(o.animal[0] == 4 && o.animal[1] == 5 && o.animal[2] == 0 && o.animal[3] == 0);
  CHECK_EQ_INT(o.lend, 0x3);

  // random offers: never more than the giver has, and checking twice changes nothing
  int bad = 0;
  for (int it = 0; it < 5000; it++) {
    t_fill(&p, sizeof p);
    if (it % 2) p.money = (int32_t)t_below(1000);
    o = offer_checked(&p);
    bad += o.cash < 0 || (p.money >= 0 && o.cash > p.money) || o.pad || (o.lend & 0xf0);
    for (int i = 0; i < ITEMS; i++) bad += o.item[i] < 0 || o.item[i] > (p.items[i] > 0 ? p.items[i] : 0);
    for (int k = 0; k < OFFER_ANIMALS; k++) {
      bad += !o.animal[k] && (o.lend >> k & 1);
      for (int j = 0; j < k; j++) bad += o.animal[k] && o.animal[k] == o.animal[j];
    }
    Info again = p;
    again.offer = o;
    Offer o2 = offer_checked(&again);
    bad += memcmp(&o, &o2, sizeof o) != 0;
  }
  CHECK_EQ_INT(bad, 0);
}

static void test_trade_hash(void) {
  Trade t;
  t_fill(&t, sizeof t);
  uint32_t h = trade_hash(&t);
  CHECK(h != 0);
  CHECK_EQ_INT(trade_hash(&t), h);
  // what is not in the offers does not count
  Trade u = t;
  u.status ^= 1;
  u.a ^= 1;
  u.b ^= 1;
  u.req ^= 1;
  u.req_b ^= 1;
  u.until ^= 1;
  CHECK_EQ_INT(trade_hash(&u), h);
  // every byte of the trade id and of both offers counts
  int same = 0;
  const size_t parts[3][2] = {{offsetof(Trade, id), 4}, {offsetof(Trade, oa), sizeof(Offer)}, {offsetof(Trade, ob), sizeof(Offer)}};
  for (int p = 0; p < 3; p++)
    for (size_t i = 0; i < parts[p][1]; i++) {
      u = t;
      ((uint8_t *)&u)[parts[p][0] + i] ^= 0x01;
      same += trade_hash(&u) == h;
    }
  CHECK_EQ_INT(same, 0);
  // swapping the offers is a different trade
  u = t;
  u.oa = t.ob;
  u.ob = t.oa;
  CHECK(memcmp(&t.oa, &t.ob, sizeof t.oa) == 0 || trade_hash(&u) != h);
  int zero = 0;
  for (int it = 0; it < 20000; it++) {
    t_fill(&t, sizeof t);
    zero += trade_hash(&t) == 0;
  }
  CHECK_EQ_INT(zero, 0);
}

// ---------------------------------------------------------------- the pool

#define RACE 5

static void race_reset(void) {
  memset(g_slot, 0, sizeof g_slot);
  memset(&g_st, 0, sizeof g_st);
  g_npay = 0;
  g_st.race_id = RACE;
  g_st.phase = PH_RACING;
  for (int i = 0; i < RACE_LANES; i++) g_st.lane_frames[i] = -1;
}

static Info *add_player(uint32_t id) {
  for (int i = 0; i < MP_MAX; i++)
    if (!g_slot[i].used) {
      g_slot[i].used = true;
      g_slot[i].info.id = id;
      snprintf(g_slot[i].info.name, NAME_LEN, "p%u", id);
      return &g_slot[i].info;
    }
  return NULL;
}

// a racer in lane `lane` who finished in `frames` (-1 not), having got `progress` far
static void add_racer(uint32_t id, int lane, int frames, float progress) {
  Info *p = add_player(id);
  g_st.lane_id[lane] = id;
  g_st.lane_horse[lane] = 0;
  g_st.lane_frames[lane] = frames;
  p->progress[0] = progress;
}

static void bet(uint32_t id, uint32_t on, int horse, int amount) {
  Info *p = slot_by_id(id) ? &slot_by_id(id)->info : add_player(id);
  p->bet_on = on;
  p->bet_horse = (uint8_t)horse;
  p->bet = amount;
  p->bet_race = RACE;
}

static int paid(uint32_t id) {
  int sum = 0;
  for (int k = 0; k < g_npay; k++)
    if (g_pay_id[k] == id) sum += g_pay_amt[k];
  return sum;
}

static int paid_total(void) {
  int sum = 0;
  for (int k = 0; k < g_npay; k++) sum += g_pay_amt[k];
  return sum;
}

static void two_horse_race(void) {
  race_reset();
  add_racer(101, 0, 100, 1.0f); // wins
  add_racer(102, 1, 200, 1.0f);
}

static void test_payout(void) {
  // two backers of the winner, equal stakes: the odd dollar goes to the earlier one
  two_horse_race();
  bet(1, 101, 0, 10);
  bet(2, 101, 0, 10);
  bet(3, 102, 0, 7);
  host_results(0);
  CHECK_EQ_INT(g_st.phase, PH_RESULTS);
  CHECK_EQ_INT(g_st.lane_place[0], 1);
  CHECK_EQ_INT(g_st.lane_place[1], 2);
  CHECK_EQ_INT(g_st.pool, 27);
  CHECK_EQ_INT(g_st.pool_to_owner, 0);
  CHECK_EQ_INT(paid(1), 14);
  CHECK_EQ_INT(paid(2), 13);
  CHECK_EQ_INT(paid(3), 0);

  // the left-over dollar goes to the largest fraction, not the first backer
  two_horse_race();
  bet(1, 101, 0, 2); // 22/7 = 3 r1
  bet(2, 101, 0, 5); // 55/7 = 7 r6
  bet(3, 102, 0, 4);
  host_results(0);
  CHECK_EQ_INT(g_st.pool, 11);
  CHECK_EQ_INT(paid(1), 3);
  CHECK_EQ_INT(paid(2), 8);

  // three equal fractions, one dollar over
  two_horse_race();
  bet(1, 101, 0, 3);
  bet(2, 101, 0, 3);
  bet(3, 101, 0, 3);
  bet(4, 102, 0, 1);
  host_results(0);
  CHECK(paid(1) == 4 && paid(2) == 3 && paid(3) == 3 && paid_total() == 10);

  // a racer may back their own horse
  two_horse_race();
  bet(101, 101, 0, 6);
  bet(3, 102, 0, 10);
  host_results(0);
  CHECK_EQ_INT(paid(101), 16);

  // nobody on the winner: its owner takes the pool
  two_horse_race();
  bet(1, 102, 0, 5);
  bet(2, 102, 0, 4);
  host_results(0);
  CHECK_EQ_INT(g_st.pool_to_owner, 1);
  CHECK_EQ_INT(paid(101), 9);
  CHECK_EQ_INT(paid_total(), 9);

  // no bets at all
  two_horse_race();
  host_results(0);
  CHECK(g_npay == 0 && g_st.pool == 0 && g_st.pool_to_owner == 0);

  // stakes for another race, or on a horse not racing, are not in the pool
  two_horse_race();
  bet(1, 101, 0, 10);
  bet(2, 101, 0, 50);
  slot_by_id(2)->info.bet_race = RACE - 1;
  bet(3, 101, 1, 50); // 101 races one horse only
  bet(4, 999, 0, 50); // not in the race
  bet(5, 102, 0, 0);  // no stake
  host_results(0);
  CHECK_EQ_INT(g_st.pool, 10);
  CHECK(paid(1) == 10 && paid(2) == 0 && paid(3) == 0 && paid(4) == 0 && paid(5) == 0);

  // nobody finished: the furthest wins
  race_reset();
  add_racer(101, 0, -1, 0.6f);
  add_racer(102, 1, -1, 0.8f);
  bet(1, 101, 0, 10);
  bet(2, 102, 0, 10);
  host_results(0);
  CHECK_EQ_INT(g_st.lane_place[1], 1);
  CHECK(paid(2) == 20 && paid(1) == 0);

  // several horses of one player: the bet is on one horse
  race_reset();
  add_racer(101, 0, 300, 1.0f);
  g_st.lane_id[1] = 101;
  g_st.lane_horse[1] = 1;
  g_st.lane_frames[1] = 150; // 101's second horse wins
  slot_by_id(101)->info.nh = 2;
  bet(1, 101, 0, 10);
  bet(2, 101, 1, 10);
  host_results(0);
  CHECK(paid(1) == 0 && paid(2) == 20);

  // random pools: the whole pool is paid, each backer within a dollar of their share
  int bad = 0;
  for (int it = 0; it < 3000; it++) {
    race_reset();
    int racers = 1 + (int)t_below(4);
    for (int r = 0; r < racers; r++) add_racer(101 + (uint32_t)r, r, (int)t_below(500) - 100, t_unit());
    int bettors = (int)t_below(MP_MAX - racers + 1);
    for (int b = 0; b < bettors; b++)
      bet(1 + (uint32_t)b, 101 + t_below((uint32_t)racers), 0,
          it % 2 ? 1 + (int)t_below(20) : 1 + (int)t_below(1000000));
    host_results(0);
    uint32_t winner = 0;
    for (int l = 0; l < RACE_LANES; l++)
      if (g_st.lane_place[l] == 1) winner = g_st.lane_id[l];
    int64_t pool = 0, on = 0;
    for (int b = 0; b < bettors; b++) {
      const Info *p = &slot_by_id(1 + (uint32_t)b)->info;
      pool += p->bet;
      on += p->bet_on == winner ? p->bet : 0;
    }
    bad += g_st.pool != pool || winner == 0;
    if (on > 0) {
      bad += paid_total() != pool || g_st.pool_to_owner;
      for (int b = 0; b < bettors; b++) {
        const Info *p = &slot_by_id(1 + (uint32_t)b)->info;
        int64_t floor_share = p->bet_on == winner ? pool * p->bet / on : 0;
        int got = paid(1 + (uint32_t)b);
        bad += got < floor_share || got > floor_share + 1;
      }
    } else if (pool > 0) {
      bad += paid(winner) != pool || paid_total() != pool || !g_st.pool_to_owner;
    } else {
      bad += g_npay != 0;
    }
  }
  CHECK_EQ_INT(bad, 0);
  race_reset();
}

// ---------------------------------------------------------------- fuzz

static void fuzz_state(void) {
  static State s, out;
  random_state(&s, 3);
  static uint8_t good[sizeof g_wire];
  int glen = state_pack(&s, good, (int)sizeof good);
  int n = t_fuzz_iters(), accepted = 0, insane = 0;
  for (int it = 0; it < n; it++) {
    int len;
    if (it % 2) {
      len = glen;
      memcpy(g_wire, good, (size_t)len);
      int flips = 1 + (int)t_below(16);
      for (int k = 0; k < flips; k++) g_wire[t_below((uint32_t)len)] = (uint8_t)t_rand();
      if (t_below(8) == 0) len = (int)t_below((uint32_t)len + 1);
    } else {
      len = (int)t_below(sizeof g_wire);
      t_fill(g_wire, (size_t)len);
    }
    uint8_t *copy = malloc((size_t)(len ? len : 1));
    memcpy(copy, g_wire, (size_t)len);
    if (state_unpack(copy, len, &out)) {
      accepted++;
      state_clean(&out);
      insane += !state_ok(&out);
    }
    free(copy);
  }
  CHECK_EQ_INT(insane, 0);
  CHECK(accepted > 0);
}

// The whole receiver, in a client and in a host, fed packets that pass the header
// checks with bodies of noise or damaged good bodies.
static void fuzz_receive(void) {
  static HorsePose pose;
  static uint8_t pose_body[8192], state_body[sizeof g_wire];
  memset(&pose, 0, sizeof pose);
  pose.ncalls = 1;
  pose.nverts = 3;
  pose.call[0].nv = 3;
  PoseHdr ph = {1, 10, 0, {0}};
  memcpy(pose_body, &ph, sizeof ph);
  int pose_len = (int)sizeof ph + pose_encode(&pose, pose_body + sizeof ph, (int)(sizeof pose_body - sizeof ph));
  static State s;
  random_state(&s, 2);
  int state_len = state_pack(&s, state_body, (int)sizeof state_body);

  const uint32_t me = 1;
  g_me.id = me;
  static uint8_t pk[16384];
  int n = t_fuzz_iters(), insane = 0;
  for (int it = 0; it < n; it++) {
    bool host = it >= n / 2;
    if (it == 0 || it == n / 2) {
      memset(g_slot, 0, sizeof g_slot);
      memset(&g_st, 0, sizeof g_st);
      g_mode = host ? MODE_HOST : MODE_CLIENT;
      g_host_addr.ip = t_net_from_ip;
      g_host_addr.port = t_net_from_port;
      if (host) // two players already in, at the address packets come from
        for (uint32_t id = 2; id <= 3; id++) {
          Slot *sl = &g_slot[id - 2];
          sl->used = true;
          sl->info.id = id;
          sl->addr = g_host_addr;
        }
    }
    uint32_t from = 2 + t_below(3);
    int type = 1 + (int)t_below(PK_LOAN + 1);
    Hdr h = {MAGIC, (uint8_t)type, PROTO_VERSION, 0, from, (uint32_t)it};
    memcpy(pk, &h, sizeof h);
    uint8_t *body = pk + sizeof h;
    int len;
    switch (t_below(4)) {
    case 0: // the right size for its type, noise inside
      len = type == PK_INFO ? (int)sizeof(Info) : type == PK_PING || type == PK_PONG ? (int)sizeof(Ping)
            : type == PK_CHAT ? CHAT_LEN : (int)t_below(64);
      t_fill(body, (size_t)len);
      if (type == PK_INFO) memcpy(body + offsetof(Info, id), &from, 4);
      if ((type == PK_ANIMAL || type == PK_GOT || type == PK_LOAN) && len >= 4) memcpy(body, &me, 4);
      break;
    case 1: // a damaged pose
      len = pose_len;
      memcpy(body, pose_body, (size_t)len);
      body[t_below((uint32_t)len)] = (uint8_t)t_rand();
      break;
    case 2: // a damaged state
      len = state_len;
      memcpy(body, state_body, (size_t)len);
      for (int k = 0; k < 4; k++) body[t_below((uint32_t)len)] = (uint8_t)t_rand();
      break;
    default:
      len = (int)t_below(1500);
      t_fill(body, (size_t)len);
      break;
    }
    t_net_push(pk, (int)sizeof h + len);
    t_ticks_ns += 16000000;
    receive(now_ms());
    insane += !state_ok(&g_st);
    for (int i = 0; i < MP_MAX; i++) insane += g_slot[i].used && !info_ok(&g_slot[i].info);
  }
  CHECK_EQ_INT(insane, 0);
  g_mode = MODE_OFF;
  memset(g_slot, 0, sizeof g_slot);
  memset(&g_st, 0, sizeof g_st);
}

void test_mp(void) {
  test_state_round_trip();
  test_state_short_buffers();
  test_state_bad_counts();
  test_clean();
  test_offer_checked();
  test_trade_hash();
  test_payout();
  fuzz_state();
  fuzz_receive();
}
