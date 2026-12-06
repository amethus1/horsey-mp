// The multiplayer files: the session on the wire (state_pack / state_unpack and the
// clean-up of what comes off the network, src/proto.c), trades (offer_checked,
// trade_hash, src/trade.c), the betting pool's payout (host_results in src/mp.c,
// pool_split in src/records.c), and the packet receiver as a whole (src/session.c).
// host_results and offer_checked are static, so this file compiles mp.c and trade.c
// itself to reach them; nothing in them changes for it. The Makefile links the rest.
#include "../src/mp.c"
#include "../src/trade.c"

#include "test.h"

static uint8_t g_wire[8192];

// ---------------------------------------------------------------- state on the wire

// The room the packer asks for, and what a packet with every Info whole (no bases) takes.
static int wire_size(int n) {
  return (int)offsetof(State, p) + n * (int)(6 + sizeof(Info) + 1 + 96 + 4) + 1 + TRADES * (int)(1 + sizeof(Trade));
}
#define WHOLE_PLAYER ((int)(7 + sizeof(Info) + 4)) // id, how, base no, Info, no changes; payout
static int whole_size(int n, int trades) {
  return (int)offsetof(State, p) + n * WHOLE_PLAYER + 1 + trades * (int)(1 + sizeof(Trade));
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
    int len = state_pack(&s, NULL, 0, g_wire, (int)sizeof g_wire);
    int trades = 0;
    for (int i = 0; i < TRADES; i++) trades += s.trade[i].status != TR_FREE;
    bad += len != whole_size(n, trades);
    t_fill(&out, sizeof out);
    bad += !state_unpack(g_wire, len, &out, NULL);
    expected_state(&s, &e);
    bad += memcmp(&out, &e, sizeof out) != 0;
  }
  CHECK_EQ_INT(bad, 0);
  // two players fit in one ordinary network packet
  random_state(&s, 2);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_FREE;
  s.trade[0].status = TR_OPEN;
  CHECK(state_pack(&s, NULL, 0, g_wire, (int)sizeof g_wire) <= 1200);
}

// A player's Info as the host sees it at step t: mostly still, racing now and then.
static void player_at(Info *p, int i, int t) {
  memset(p, 0, sizeof *p);
  p->id = 100 + (uint32_t)i;
  snprintf(p->name, sizeof p->name, "Player %d", i);
  p->racer = 1;
  p->nh = 1;
  p->money = 1000 + i * 10 + t / 50;
  snprintf(p->hname[0], sizeof p->hname[0], "Horse %d", i);
  p->progress[0] = (float)t * 0.004f * (float)(i + 1);
  p->fin_frames[0] = -1;
  if (t % 97 == i) p->offer.cash = t; // a bigger change now and then
}

// The host packs with bases, the client unpacks with its own: it sees what the host
// has, packets stay small, and lost packets and newcomers catch up.
static void test_state_bases(void) {
  static State host, cl, late;
  static Bases tx, rx, rx_late;
  memset(&tx, 0, sizeof tx);
  memset(&rx, 0, sizeof rx);
  memset(&rx_late, 0, sizeof rx_late);
  memset(&cl, 0, sizeof cl);
  memset(&late, 0, sizeof late);
  memset(&host, 0, sizeof host);
  int bad = 0, big = 0, lost = 0, behind = 0, late_ok_at = -1;
  int64_t now = 1000000;
  for (int t = 0; t < 600; t++, now += 100) {
    host.n = MP_MAX;
    host.race_id = 7;
    host.phase = PH_RACING;
    for (int i = 0; i < MP_MAX; i++) player_at(&host.p[i], i, t);
    int len = state_pack(&host, &tx, now, g_wire, (int)sizeof g_wire);
    if (len <= 0) {
      bad++;
      continue;
    }
    if (t > 30 && len > 1200) big++;
    // lose a fifth of the packets for a while
    bool drop = t >= 200 && t < 300 && t_below(5) == 0;
    lost += drop;
    if (!drop) bad += !state_unpack(g_wire, len, &cl, &rx);
    if (t >= 400) { // a newcomer: the host sees them in its roster from now on
      if (t == 400) memset(tx.ids, 0, sizeof tx.ids);
      bad += !state_unpack(g_wire, len, &late, &rx_late);
      if (late_ok_at < 0 && late.n == MP_MAX && !memcmp(late.p, host.p, sizeof host.p)) late_ok_at = t;
    }
    // after the lossy stretch, the client is never behind for long
    if (t > 50 && !drop) {
      bool same = cl.n == host.n && !memcmp(cl.p, host.p, sizeof(Info) * MP_MAX);
      if (!same && (t < 200 || t >= 340)) behind++;
    }
  }
  CHECK_EQ_INT(bad, 0);
  CHECK_EQ_INT(big, 0);
  CHECK(lost > 5);
  CHECK_EQ_INT(behind, 0);
  CHECK(late_ok_at >= 400 && late_ok_at <= 404);
  // eight racing players, once everyone has the bases: well under one packet
  for (int i = 0; i < MP_MAX; i++) player_at(&host.p[i], i, 700);
  int len = state_pack(&host, &tx, now, g_wire, (int)sizeof g_wire);
  CHECK(len > 0 && len < 500);
  // a damaged delta is refused and changes nothing
  static State keep;
  static Bases keep_rx;
  keep = cl;
  keep_rx = rx;
  int head = (int)offsetof(State, p);
  CHECK_EQ_INT(g_wire[head + 4], 1); // INFO_DELTA
  g_wire[head + 6] = 255; // runs
  CHECK(!state_unpack(g_wire, len, &cl, &rx));
  CHECK(!memcmp(&keep, &cl, sizeof cl) && !memcmp(&keep_rx, &rx, sizeof rx));
}

// The worst a session can be: eight players whose every byte changes all the time,
// and four trades under way. No packet passes STATE_MAX, every one unpacks, and once
// the churn stops the client has everyone exactly within a few packets.
static void test_state_budget(void) {
  static State host, cl;
  static Bases tx, rx;
  memset(&tx, 0, sizeof tx);
  memset(&rx, 0, sizeof rx);
  memset(&cl, 0, sizeof cl);
  int bad = 0, big = 0, largest = 0, caught_up = -1, fresh[MP_MAX] = {0}, gap = 0;
  int64_t now = 5000000;
  random_state(&host, MP_MAX);
  for (int i = 0; i < TRADES; i++) host.trade[i].status = TR_OPEN;
  for (int t = 0; t < 400; t++, now += 100) {
    if (t < 300) { // churn: half the players change wholly, the rest a little
      for (int i = 0; i < MP_MAX; i++) {
        uint32_t id = 500 + (uint32_t)i;
        if (i % 2 || t % 7 == 0) t_fill(&host.p[i], sizeof(Info));
        else host.p[i].progress[0] += 0.01f;
        host.p[i].id = id;
      }
    }
    int len = state_pack(&host, &tx, now, g_wire, (int)sizeof g_wire);
    if (len <= 0) {
      bad++;
      continue;
    }
    big += len > STATE_MAX;
    if (len > largest) largest = len;
    bad += !state_unpack(g_wire, len, &cl, &rx);
    for (int i = 0; i < MP_MAX; i++) // nobody waits long for their turn
      for (int k = 0; k < cl.n; k++)
        if (cl.p[k].id == host.p[i].id && !memcmp(&cl.p[k], &host.p[i], sizeof(Info))) fresh[i] = t;
    for (int i = 0; i < MP_MAX && t > 10; i++) gap = t - fresh[i] > gap ? t - fresh[i] : gap;
    if (t >= 300 && caught_up < 0 && cl.n == MP_MAX && !memcmp(cl.p, host.p, sizeof host.p)) caught_up = t;
  }
  CHECK_EQ_INT(bad, 0);
  CHECK_EQ_INT(big, 0);
  CHECK(largest > STATE_MAX - 400); // it did fill packets
  CHECK(caught_up >= 300 && caught_up <= 306);
  CHECK(gap <= 8); // two whole Infos fit beside four trades: 0.6 s at worst here
  // and every byte of the header and trades made it across each time
  CHECK(!memcmp(cl.trade, host.trade, sizeof host.trade));
  CHECK_EQ_INT(cl.race_id, host.race_id);
  // a packer given less room than the header and trades need says so
  CHECK_EQ_INT(state_pack(&host, &tx, now, g_wire, 200), -1);
}

// ---------------------------------------------------------------- animals in pieces

// The pieces of a packed animal, as parcel_send makes them.
static int make_pieces(const uint8_t *data, int total, uint32_t trade, uint8_t idx, AnimalHdr *h, const uint8_t **at) {
  int n = 0;
  for (int off = 0; off < total; off += PIECE, n++) {
    int len = total - off < PIECE ? total - off : PIECE;
    h[n] = (AnimalHdr){1, trade, idx, 0, (uint16_t)len, (uint16_t)off, (uint16_t)total};
    at[n] = data + off;
  }
  return n;
}

static void test_animal_pieces(void) {
  static Assembly as[ASSEMBLIES];
  static uint8_t data[PARCEL_CAP];
  AnimalHdr h[8];
  const uint8_t *at[8];
  CHECK_EQ_INT(animal_pieces(0), 0);
  CHECK_EQ_INT(animal_pieces(1), 1);
  CHECK_EQ_INT(animal_pieces(PIECE), 1);
  CHECK_EQ_INT(animal_pieces(PIECE + 1), 2);
  CHECK_EQ_INT(animal_pieces(PARCEL_CAP), 5);
  CHECK((int)sizeof(Hdr) + (int)sizeof(AnimalHdr) + PIECE <= WIRE_MAX);
  // any order, pieces again and pieces lost (and sent again later): the same bytes
  int bad = 0, whole_count = 0;
  for (int it = 0; it < 500; it++) {
    memset(as, 0, sizeof as);
    int total = it < 4 ? (int[]){1, PIECE, PIECE + 1, PARCEL_CAP}[it] : 1 + (int)t_below(PARCEL_CAP);
    t_fill(data, (size_t)total);
    int n = make_pieces(data, total, 77, 2, h, at), got = -1, done = 0;
    for (int round = 0; round < 20 && !done; round++) {
      for (int k = 0; k < n * 2 && !done; k++) {
        int j = (int)t_below((uint32_t)n);
        if (t_below(3) == 0) continue; // lost
        int len = 0;
        const uint8_t *w = animal_piece(as, ASSEMBLIES, 9, &h[j], at[j], h[j].len, round * 100 + k, &len);
        if (w) {
          done = 1;
          got = len;
          bad += len != total || memcmp(w, data, (size_t)total) != 0;
        }
      }
    }
    bad += !done;
    whole_count += done && got == total;
  }
  CHECK_EQ_INT(bad, 0);
  CHECK_EQ_INT(whole_count, 500);
  // pieces that cannot be: wrong length, off the end, not on a piece, too big, a lie
  memset(as, 0, sizeof as);
  t_fill(data, 2500);
  int n = make_pieces(data, 2500, 5, 1, h, at), len = 0;
  AnimalHdr b = h[0];
  b.len = PIECE - 1;
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &b, at[0], b.len, 1, &len));
  b = h[2];
  b.len = PIECE; // the last piece is shorter
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &b, at[2], PIECE, 1, &len));
  b = h[1];
  b.off = 999;
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &b, at[1], b.len, 1, &len));
  b = h[0];
  b.total = PARCEL_CAP + 1;
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &b, at[0], b.len, 1, &len));
  b = h[0];
  b.off = 3000; // past the total
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &b, at[0], b.len, 1, &len));
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[0], at[0], h[0].len - 1, 1, &len)); // fewer bytes than it says
  bool none = true;
  for (int i = 0; i < ASSEMBLIES; i++) none &= !as[i].used;
  CHECK(none); // none of that took a slot
  // one sender's pieces are not another's; the same parcel packed again starts over
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[0], at[0], h[0].len, 1, &len));
  CHECK(!animal_piece(as, ASSEMBLIES, 10, &h[1], at[1], h[1].len, 2, &len));
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[1], at[1], h[1].len, 3, &len));
  const uint8_t *w = animal_piece(as, ASSEMBLIES, 9, &h[2], at[2], h[2].len, 4, &len);
  CHECK(w && len == 2500 && !memcmp(w, data, 2500));
  static uint8_t other[PARCEL_CAP];
  t_fill(other, 1500);
  AnimalHdr h2[8];
  const uint8_t *at2[8];
  make_pieces(other, 1500, 5, 1, h2, at2);
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[0], at[0], h[0].len, 5, &len)); // 2500 bytes...
  CHECK(!animal_piece(as, ASSEMBLIES, 9, &h2[1], at2[1], h2[1].len, 6, &len)); // ... now 1500: over
  w = animal_piece(as, ASSEMBLIES, 9, &h2[0], at2[0], h2[0].len, 7, &len);
  CHECK(w && len == 1500 && !memcmp(w, other, 1500));
  // more parcels at once than slots: the oldest goes, the newest finish
  memset(as, 0, sizeof as);
  for (uint32_t t = 0; t < ASSEMBLIES + 2; t++) {
    h[0].trade = t;
    CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[0], at[0], h[0].len, 10 + t, &len));
  }
  int finished = 0;
  for (uint32_t t = 2; t < ASSEMBLIES + 2; t++) { // the newest kept their first piece
    h[1].trade = h[2].trade = t;
    animal_piece(as, ASSEMBLIES, 9, &h[1], at[1], h[1].len, 20 + t, &len);
    finished += animal_piece(as, ASSEMBLIES, 9, &h[2], at[2], h[2].len, 30 + t, &len) != NULL;
  }
  CHECK_EQ_INT(finished, ASSEMBLIES);
  for (uint32_t t = 0; t < 2; t++) { // the oldest lost theirs: not whole without it
    h[1].trade = h[2].trade = t;
    animal_piece(as, ASSEMBLIES, 9, &h[1], at[1], h[1].len, 40 + t, &len);
    CHECK(!animal_piece(as, ASSEMBLIES, 9, &h[2], at[2], h[2].len, 50 + t, &len));
  }
  (void)n;
}

static void fuzz_animal_pieces(void) {
  static Assembly as[ASSEMBLIES];
  static uint8_t buf[sizeof(AnimalHdr) + PARCEL_CAP + 16];
  memset(as, 0, sizeof as);
  int iters = t_fuzz_iters(), wholes = 0, bad = 0;
  for (int it = 0; it < iters; it++) {
    int blen = (int)t_below(sizeof buf);
    t_fill(buf, (size_t)blen);
    AnimalHdr a;
    memset(&a, 0, sizeof a);
    memcpy(&a, buf, blen < (int)sizeof a ? (size_t)blen : sizeof a);
    if (it % 3 == 0) { // often a plausible header
      a.total = (uint16_t)(1 + t_below(PARCEL_CAP + 2));
      a.off = (uint16_t)(PIECE * t_below(6));
      a.len = (uint16_t)(a.total > a.off ? (a.total - a.off < PIECE ? a.total - a.off : PIECE) : t_below(2000));
      blen = (int)sizeof a + a.len;
      if (blen > (int)sizeof buf) blen = (int)sizeof buf;
    }
    int plen = blen - (int)sizeof a, len = -1;
    if (plen < 0) plen = 0;
    const uint8_t *w = animal_piece(as, ASSEMBLIES, (uint32_t)t_below(3), &a, buf + sizeof a, plen, it, &len);
    if (w) {
      wholes++;
      bad += len < 1 || len > PARCEL_CAP;
    }
    for (int i = 0; i < ASSEMBLIES; i++)
      bad += as[i].used && (as[i].total < 1 || as[i].total > PARCEL_CAP || as[i].have >= (1u << animal_pieces(as[i].total)));
  }
  CHECK_EQ_INT(bad, 0);
  CHECK(wholes > 0); // some single-piece parcels made it
}

static void test_state_short_buffers(void) {
  static State s, out, keep;
  random_state(&s, 3);
  // the packer wants room for every trade, under way or not
  CHECK_EQ_INT(state_pack(&s, NULL, 0, g_wire, wire_size(3) - 1), -1);
  CHECK_EQ_INT(state_pack(&s, NULL, 0, g_wire, 0), -1);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_ASKED;
  int len = state_pack(&s, NULL, 0, g_wire, wire_size(3));
  CHECK_EQ_INT(len, whole_size(3, TRADES));
  // every cut is refused, and so is one byte too many; a refusal leaves s alone
  t_fill(&keep, sizeof keep);
  int bad = 0;
  for (int n = 0; n <= len + 1; n++) {
    if (n == len) continue;
    uint8_t *cut = malloc((size_t)n + 1);
    memcpy(cut, g_wire, (size_t)(n <= len ? n : len));
    cut[n < len ? n : len] = 0;
    out = keep;
    bad += state_unpack(cut, n, &out, NULL);
    bad += memcmp(&out, &keep, sizeof out) != 0;
    free(cut);
  }
  CHECK_EQ_INT(bad, 0);
  CHECK(state_unpack(g_wire, len, &out, NULL));
}

static void test_state_bad_counts(void) {
  static State s, out;
  random_state(&s, 2);
  for (int i = 0; i < TRADES; i++) s.trade[i].status = TR_FREE;
  s.trade[1].status = TR_OPEN;
  int len = state_pack(&s, NULL, 0, g_wire, (int)sizeof g_wire);
  CHECK(state_unpack(g_wire, len, &out, NULL));
  int n_at = (int)offsetof(State, n);
  int count_at = (int)offsetof(State, p) + 2 * WHOLE_PLAYER;
  // more players than there is room for
  for (int n = 0; n < 256; n++) {
    g_wire[n_at] = (uint8_t)n;
    bool ok = state_unpack(g_wire, len, &out, NULL);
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
    CHECK(!state_unpack(big, bytes, &out, NULL)); // no trades: the count byte is the last, 0
    free(big);
  }
  // trade counts and slots
  CHECK_EQ_INT(g_wire[count_at], 1);
  CHECK_EQ_INT(g_wire[count_at + 1], 1);
  for (int slot = 0; slot < 256; slot++) {
    g_wire[count_at + 1] = (uint8_t)slot;
    CHECK(state_unpack(g_wire, len, &out, NULL) == (slot < TRADES));
  }
  g_wire[count_at + 1] = 1;
  for (int c = 0; c < 256; c++) {
    g_wire[count_at] = (uint8_t)c;
    CHECK(state_unpack(g_wire, len, &out, NULL) == (c == 1));
  }
  // a big count with the bytes for it is still refused past TRADES
  static uint8_t big[sizeof(State) + 4096];
  memcpy(big, g_wire, (size_t)count_at);
  big[count_at] = TRADES + 1;
  for (int k = 0; k <= TRADES; k++) {
    big[count_at + 1 + k * (1 + (int)sizeof(Trade))] = (uint8_t)(k % TRADES);
    memset(big + count_at + 2 + k * (1 + (int)sizeof(Trade)), 0, sizeof(Trade));
  }
  CHECK(!state_unpack(big, count_at + 1 + (TRADES + 1) * (1 + (int)sizeof(Trade)), &out, NULL));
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
  static Bases tx, rx, rx0;
  random_state(&s, 3);
  static uint8_t good[sizeof g_wire], delta[sizeof g_wire];
  int glen = state_pack(&s, NULL, 0, good, (int)sizeof good);
  // a packet of changes since bases the receiver has (rx0)
  memset(&tx, 0, sizeof tx);
  memset(&rx0, 0, sizeof rx0);
  int dlen = 0;
  for (int t = 0; t < 8; t++) { // every base sent twice (a few go per packet)
    dlen = state_pack(&s, &tx, 1000 + t * 100, delta, (int)sizeof delta);
    state_unpack(delta, dlen, &out, &rx0);
  }
  for (int i = 0; i < 3; i++) s.p[i].progress[0] += 1;
  dlen = state_pack(&s, &tx, 1800, delta, (int)sizeof delta);
  CHECK_EQ_INT(delta[offsetof(State, p) + 4], 1); // INFO_DELTA
  int n = t_fuzz_iters(), accepted = 0, insane = 0;
  for (int it = 0; it < n; it++) {
    int len;
    rx = rx0;
    if (it % 4 == 3) {
      len = dlen;
      memcpy(g_wire, delta, (size_t)len);
      int flips = 1 + (int)t_below(8);
      for (int k = 0; k < flips; k++) g_wire[t_below((uint32_t)len)] = (uint8_t)t_rand();
      if (t_below(8) == 0) len = (int)t_below((uint32_t)len + 1);
    } else if (it % 2) {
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
    if (state_unpack(copy, len, &out, it % 4 == 3 ? &rx : NULL)) {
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
  int state_len = state_pack(&s, NULL, 0, state_body, (int)sizeof state_body);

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
    int type = 1 + (int)t_below(PK_SHARE + 1);
    Hdr h = {MAGIC, (uint8_t)type, PROTO_VERSION, 0, from, (uint32_t)it};
    memcpy(pk, &h, sizeof h);
    uint8_t *body = pk + sizeof h;
    int len;
    switch (t_below(4)) {
    case 0: // the right size for its type, noise inside
      len = type == PK_INFO ? (int)sizeof(Info) : type == PK_PING || type == PK_PONG ? (int)sizeof(Ping)
            : type == PK_CHAT ? (int)sizeof(SureHdr) + CHAT_LEN : type == PK_ACK ? (int)sizeof(SureHdr)
            : (int)t_below(64);
      t_fill(body, (size_t)len);
      if (type == PK_INFO) memcpy(body + offsetof(Info, id), &from, 4);
      if (type == PK_SHARE) { // a good horse, sometimes damaged
        static uint8_t g[HORSE_GAME_MAX];
        int gl = t_horse_save(g);
        len = (int)sizeof(SureHdr) + share_pack("Fuzzy", g, gl, body + sizeof(SureHdr), SHARE_MAX);
        if (t_below(2)) body[sizeof(SureHdr) + t_below((uint32_t)(len - (int)sizeof(SureHdr)))] = (uint8_t)t_rand();
      }
      if ((type == PK_ANIMAL || type == PK_GOT || type == PK_LOAN || type == PK_ACK || type == PK_CHAT ||
           type == PK_SHARE) &&
          len >= 4) {
        uint32_t to = (type == PK_CHAT || type == PK_SHARE) && t_below(2) ? 0 : me;
        memcpy(body, &to, 4);
      }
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

// A horse shared in the chat, at the host: a good one is answered, passed on to the
// others and shown; a damaged one goes no further.
static void test_share_at_host(void) {
  const uint32_t me = 1;
  memset(g_slot, 0, sizeof g_slot);
  memset(&g_st, 0, sizeof g_st);
  g_me.id = me;
  g_mode = MODE_HOST;
  g_host_addr.ip = t_net_from_ip;
  g_host_addr.port = t_net_from_port;
  for (uint32_t id = 2; id <= 3; id++) {
    Slot *sl = &g_slot[id - 2];
    sl->used = true;
    sl->info.id = id;
    snprintf(sl->info.name, sizeof sl->info.name, "P%u", id);
    sl->addr = g_host_addr;
    g_st.p[g_st.n++] = sl->info;
  }
  static uint8_t pk[2048], g[HORSE_GAME_MAX];
  int gl = t_horse_save(g);
  for (int pass = 0; pass < 2; pass++) {
    bool damaged = pass == 1;
    Hdr h = {MAGIC, PK_SHARE, PROTO_VERSION, 0, 2, 100u + (uint32_t)pass};
    SureHdr sh = {0, 500u + (uint32_t)pass};
    memcpy(pk, &h, sizeof h);
    memcpy(pk + sizeof h, &sh, sizeof sh);
    uint8_t *b = pk + sizeof h + sizeof sh;
    int bl = share_pack(damaged ? "Broken" : "Dobbin", g, gl, b, SHARE_MAX);
    CHECK(bl > 0);
    if (damaged) b[SHARE_HDR + 2] = 0; // a gene byte no allele makes
    int sent = t_net_sent;
    t_net_push(pk, (int)(sizeof h + sizeof sh) + bl);
    t_ticks_ns += 16000000;
    receive(now_ms());
    if (!damaged) {
      CHECK_EQ_INT(t_net_sent - sent, 2); // the answer to P2, and P3's copy
      CHECK(!strcmp(chat_recent(2), "shared Dobbin"));
    } else {
      CHECK_EQ_INT(t_net_sent - sent, 0);
      CHECK(!strcmp(chat_recent(2), "shared Dobbin")); // still the good one
    }
  }
  g_mode = MODE_OFF;
  memset(g_slot, 0, sizeof g_slot);
  memset(&g_st, 0, sizeof g_st);
}

// The Options saved in mp.cfg come back as they were.
static void test_options_round_trip(void) {
  bool keep[5] = {g_auto_start, g_chimes, g_skip_tips, sound_muted(), g_horse_cards};
  float kpx = g_panel_ox, kpy = g_panel_oy;
  for (int pass = 0; pass < 2; pass++) {
    g_auto_start = pass == 0, g_chimes = pass != 0, g_skip_tips = pass == 0, g_horse_cards = pass != 0;
    g_panel_ox = pass == 0 ? 120.0f : -1.0f;
    g_panel_oy = pass == 0 ? 48.0f : -1.0f;
    sound_set_muted(pass != 0);
    char buf[256];
    opt_save(buf, sizeof buf);
    g_auto_start = g_chimes = g_skip_tips = pass != 0;
    g_horse_cards = pass == 0;
    g_panel_ox = g_panel_oy = 999.0f;
    sound_set_muted(pass == 0);
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
      char *eq = strchr(line, '=');
      CHECK(eq != NULL);
      if (!eq) continue;
      *eq = 0;
      opt_load(line, eq + 1);
    }
    CHECK(g_auto_start == (pass == 0) && g_chimes == (pass != 0) && g_skip_tips == (pass == 0));
    CHECK(g_horse_cards == (pass != 0));
    CHECK(sound_muted() == (pass != 0));
    CHECK(g_panel_ox == (pass == 0 ? 120.0f : -1.0f) && g_panel_oy == (pass == 0 ? 48.0f : -1.0f));
  }
  opt_load("nonsense", "1"); // unknown keys are left alone
  g_auto_start = keep[0], g_chimes = keep[1], g_skip_tips = keep[2], g_horse_cards = keep[4];
  g_panel_ox = kpx, g_panel_oy = kpy;
  sound_set_muted(keep[3]);
}

// Games nearby: the host's note, the list of them, joining one.
static void test_nearby(void) {
  uint32_t keep_id = g_me.id;
  char keep_name[NAME_LEN];
  memcpy(keep_name, g_me.name, sizeof keep_name);
  g_me.id = 77;
  snprintf(g_me.name, sizeof g_me.name, "Alma");
  // the host says so, once a second (not through a relay here: no room, no relay)
  memset(g_slot, 0, sizeof g_slot);
  g_slot[0].used = true;
  g_slot[0].info.id = 5;
  g_mode = MODE_HOST;
  t_beacon_len = 0;
  t_ticks_ns += 2000000000ull;
  session_tick();
  Beacon b;
  CHECK(beacon_read(t_beacon, t_beacon_len, &b));
  CHECK_EQ_INT(b.players, 2);
  CHECK_EQ_INT(b.id, 77);
  CHECK(!strcmp(b.name, "Alma") && !(b.flags & BEACON_RELAY) && b.version == PROTO_VERSION);
  t_beacon_len = 0;
  t_ticks_ns += 500000000ull;
  session_tick();
  CHECK_EQ_INT(t_beacon_len, 0); // not twice in a second
  memset(g_slot, 0, sizeof g_slot);

  // others hear it, and list it once
  g_mode = MODE_OFF;
  g_me.id = 9;
  nearby_tick(true);
  CHECK(t_find_open);
  t_find_push(&b, (int)sizeof b, 0x0501a8c0, 0x3fbb); // 192.168.1.5:47935
  t_find_push(&b, (int)sizeof b, 0x0501a8c0, 0x3fbb);
  Beacon bad = b;
  bad.magic ^= 1;
  t_find_push(&bad, (int)sizeof bad, 1, 1);
  bad = b;
  bad.id = 9; // my own
  t_find_push(&bad, (int)sizeof bad, 1, 1);
  t_find_push(&b, (int)sizeof b - 1, 1, 1);
  nearby_tick(true);
  CHECK_EQ_INT(g_nnearby, 1);
  CHECK(g_nearby[0].from.ip == 0x0501a8c0 && !strcmp(g_nearby[0].b.name, "Alma"));

  // what a note cannot be
  bad = b;
  memset(bad.name, 'x', sizeof bad.name); // no end
  CHECK(beacon_read(&bad, (int)sizeof bad, &b) && !strcmp(b.name, "xxxxxxxxxxxxxxx")); // ended for it
  bad.name[3] = 7;
  CHECK(!beacon_read(&bad, (int)sizeof bad, &b));
  bad = g_nearby[0].b;
  bad.flags = BEACON_RELAY; // a relay game needs its room and relay
  memcpy(bad.room, "AB1D", 4);
  snprintf(bad.relay, sizeof bad.relay, "relay.example:47900");
  CHECK(!beacon_read(&bad, (int)sizeof bad, &b));
  memcpy(bad.room, "ABCD", 4);
  CHECK(beacon_read(&bad, (int)sizeof bad, &b));
  bad.relay[0] = 0;
  CHECK(!beacon_read(&bad, (int)sizeof bad, &b));
  bad = g_nearby[0].b;
  bad.phase = 9;
  CHECK(!beacon_read(&bad, (int)sizeof bad, &b));
  for (int it = 0; it < 2000; it++) { // any bytes: read or refused, strings always ended
    uint8_t junk[sizeof(Beacon)];
    t_fill(junk, sizeof junk);
    if (it % 2) memcpy(junk, &(uint32_t){BEACON_MAGIC}, 4);
    if (beacon_read(junk, (int)sizeof junk, &b)) CHECK(strlen(b.name) < sizeof b.name && strlen(b.relay) < sizeof b.relay);
  }

  // another version cannot be joined
  g_nearby[0].b.version = PROTO_VERSION + 1;
  CHECK(!join_nearby(0));
  CHECK(g_mode == MODE_OFF);
  g_nearby[0].b.version = PROTO_VERSION;
  CHECK(!join_nearby(1)); // no such game
  // joined at the address it came from
  CHECK(join_nearby(0));
  CHECK(g_mode == MODE_CLIENT);
  CHECK(!strcmp(g_last_join, "test:83994816")); // (the stand-in net_addr_str: test:IP)
  nearby_tick(true); // in a session: no listening, no list
  CHECK(!t_find_open && !g_nnearby);
  leave_session(NULL);

  // forgotten when not heard for a while
  nearby_tick(true);
  t_find_push(&g_nearby[0].b, 0, 0, 0); // (nothing: the list is empty after leaving)
  b = bad;
  b.phase = PH_LOBBY;
  t_find_push(&b, (int)sizeof b, 2, 2);
  nearby_tick(true);
  CHECK_EQ_INT(g_nnearby, 1);
  t_ticks_ns += 4000000000ull;
  nearby_tick(true);
  CHECK_EQ_INT(g_nnearby, 0);
  t_find_push(&b, (int)sizeof b, 2, 2);
  nearby_tick(false); // the list is not on screen: no listening
  CHECK(!t_find_open && !g_nnearby);
  g_me.id = keep_id;
  memcpy(g_me.name, keep_name, sizeof keep_name);
  g_last_join[0] = 0;
}

void test_mp(void) {
  test_options_round_trip();
  test_nearby();
  test_state_round_trip();
  test_state_short_buffers();
  test_state_bad_counts();
  test_state_bases();
  test_state_budget();
  test_animal_pieces();
  test_clean();
  test_offer_checked();
  test_trade_hash();
  test_payout();
  fuzz_state();
  fuzz_animal_pieces();
  test_share_at_host();
  fuzz_receive();
}
