// The wire protocol: packing the session, and checking what comes off the network.
#include "mp_internal.h"

// The session on the wire: only the players there are and the trades under way, not
// the whole State (which has room for eight players and four trades). Each player is
//   [u32 id] [u8 how] [u8 base no] then, by how:
//     INFO_WHOLE  their base (an Info), then the changes since it
//     INFO_DELTA  the changes since their base: [u8 runs] runs x ([u8 at] [u8 len] bytes)
//     INFO_SAME   nothing: the receiver keeps what it has (no base could be sent yet)
// and the whole packet is
//   [State up to p] [n x player] [n x payout] [u8 count] [count x (u8 slot, Trade)]
// With bases the packet never passes STATE_MAX (proto.h): the players are taken in
// turn, a different one first each time; whoever has no base to build on gets theirs
// whole, then everyone else their changes, and with room left the bases due again
// go whole too. A player who does not fit this time is INFO_SAME and goes first next.
enum { INFO_WHOLE = 0, INFO_DELTA, INFO_SAME };
#define DELTA_MAX 96   // more changed bytes than this: a new base instead
#define WHOLE_PER_PACKET 3 // at most this many whole Infos in one packet
#define BASE_RENEW_MS 3000 // a new base this often (for anyone who missed the last)

// The most one player takes on the wire.
static int player_max(void) { return 6 + (int)sizeof(Info) + 1 + DELTA_MAX; }

// The runs of bytes where a differs from b (gaps of under 3 bytes are bridged: a run
// header costs 2), written to out (NULL: only counted). Returns the bytes needed.
static int delta_write(const Info *a, const Info *b, uint8_t *out) {
  const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
  int n = (int)sizeof(Info), len = 1, runs = 0;
  for (int i = 0; i < n;) {
    if (x[i] == y[i]) {
      i++;
      continue;
    }
    int end = i + 1, same = 0;
    for (int k = end; k < n && k - i < 255; k++) {
      if (x[k] != y[k]) {
        end = k + 1;
        same = 0;
      } else if (++same >= 3) {
        break;
      }
    }
    if (out) {
      out[len] = (uint8_t)i;
      out[len + 1] = (uint8_t)(end - i);
      memcpy(out + len + 2, x + i, (size_t)(end - i));
    }
    len += 2 + end - i;
    runs++;
    i = end;
  }
  if (out) out[0] = (uint8_t)runs;
  return len;
}

static InfoBase *base_for(Bases *bs, uint32_t id, bool make) {
  InfoBase *free_b = NULL;
  for (int i = 0; i < MP_MAX; i++) {
    if (bs->b[i].id == id) return &bs->b[i];
    if (!bs->b[i].id && !free_b) free_b = &bs->b[i];
  }
  if (!make || !free_b) return NULL;
  memset(free_b, 0, sizeof *free_b);
  free_b->id = id;
  return free_b;
}

// Bases of players no longer in the session are let go.
static void bases_keep(Bases *bs, const Info *p, int n) {
  for (int i = 0; i < MP_MAX; i++) {
    bool there = false;
    for (int k = 0; k < n && !there; k++) there = p[k].id == bs->b[i].id;
    if (!there) memset(&bs->b[i], 0, sizeof bs->b[i]);
  }
}

int state_pack(const State *s, Bases *bs, int64_t now, uint8_t *out, int cap) {
  int n = s->n > MP_MAX ? MP_MAX : s->n, len = (int)offsetof(State, p);
  int ntrades = 0;
  for (int i = 0; i < TRADES; i++) ntrades += s->trade[i].status != TR_FREE;
  int fixed = len + n * (6 + 4) + 1 + ntrades * (int)(1 + sizeof(Trade)); // all but the Infos
  if (!bs) {
    int need = len + n * (player_max() + 4) + 1 + TRADES * (int)(1 + sizeof(Trade));
    if (need > cap) return -1;
  } else {
    if (cap > STATE_MAX) cap = STATE_MAX;
    if (fixed > cap) return -1;
  }
  int room = cap - fixed; // for the Infos and their changes
  memcpy(out, s, (size_t)len);
  if (bs) {
    bases_keep(bs, s->p, n);
    bool newcomer = false; // someone new: they need everyone's base
    for (int i = 0; i < n; i++) {
      bool known = false;
      for (int k = 0; k < MP_MAX && !known; k++) known = bs->ids[k] == s->p[i].id;
      newcomer |= !known;
    }
    memset(bs->ids, 0, sizeof bs->ids);
    for (int i = 0; i < n; i++) bs->ids[i] = s->p[i].id;
    for (int i = 0; i < n && newcomer; i++) {
      InfoBase *b = base_for(bs, s->p[i].id, false);
      if (b) b->renew = now; // (a newcomer's own base is made below)
    }
  }
  // what each player gets (see the top of the file)
  const int whole = (int)sizeof(Info);
  int whole_left = WHOLE_PER_PACKET, how[MP_MAX], dsize[MP_MAX], order[MP_MAX];
  InfoBase *base[MP_MAX];
  int first = bs && n ? bs->turn++ % n : 0;
  for (int j = 0; j < n; j++) order[j] = (first + j) % n;
  for (int i = 0; i < n; i++) {
    InfoBase *b = base[i] = bs ? base_for(bs, s->p[i].id, true) : NULL;
    how[i] = bs ? INFO_SAME : INFO_WHOLE; // no bases: everyone whole, with no changes
    dsize[i] = b && b->info.id ? delta_write(&s->p[i], &b->info, NULL) : 1 << 30;
  }
  for (int j = 0; j < n && bs; j++) { // no base to build on: a new one, whole
    int i = order[j];
    InfoBase *b = base[i];
    if (!b || dsize[i] <= 1 + DELTA_MAX || whole_left <= 0 || room < whole + 1) continue;
    b->no++;
    b->info = s->p[i];
    b->fulls = 1; // and once more, in case this one is lost
    b->renew = now + BASE_RENEW_MS + (int64_t)(i * 397 % 1000); // not all at once
    dsize[i] = 1;
    how[i] = INFO_WHOLE;
    whole_left--;
    room -= whole + 1;
  }
  for (int j = 0; j < n && bs; j++) { // the changes since their base
    int i = order[j];
    if (how[i] != INFO_SAME || !base[i] || dsize[i] > 1 + DELTA_MAX || room < dsize[i]) continue;
    how[i] = INFO_DELTA;
    room -= dsize[i];
  }
  for (int j = 0; j < n && bs; j++) { // room left: the bases due (a newcomer needs them)
    int i = order[j];
    InfoBase *b = base[i];
    if (how[i] != INFO_DELTA || whole_left <= 0 || now < b->renew || room + dsize[i] < whole + 1) continue;
    room += dsize[i] - (whole + 1);
    b->no++;
    b->info = s->p[i];
    b->fulls = 1;
    b->renew = now + BASE_RENEW_MS + (int64_t)(i * 397 % 1000);
    dsize[i] = 1;
    how[i] = INFO_WHOLE;
    whole_left--;
  }
  for (int j = 0; j < n && bs; j++) { // ... and the second sending of recent ones
    int i = order[j];
    InfoBase *b = base[i];
    if (how[i] != INFO_DELTA || whole_left <= 0 || b->fulls <= 0 || room < whole) continue;
    room -= whole; // the base again, then the changes
    b->fulls--;
    how[i] = INFO_WHOLE;
    whole_left--;
  }
  for (int i = 0; i < n; i++) {
    const Info *p = &s->p[i];
    const Info *bi = base[i] ? &base[i]->info : p; // no bases: whole, with no changes
    uint8_t *at = out + len;
    memcpy(at, &p->id, 4);
    at[4] = (uint8_t)how[i];
    at[5] = base[i] ? base[i]->no : 0;
    len += 6;
    if (how[i] == INFO_WHOLE) {
      memcpy(at + 6, bi, sizeof(Info));
      len += (int)sizeof(Info) + delta_write(p, bi, at + 6 + sizeof(Info));
    } else if (how[i] == INFO_DELTA) {
      len += delta_write(p, bi, at + 6);
    }
  }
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

bool state_unpack(const uint8_t *in, int len, State *s, Bases *bases) {
  int head = (int)offsetof(State, p);
  if (len < head) return false;
  State t;
  Bases bs; // changed here, kept only if the whole packet is good
  memset(&t, 0, sizeof t);
  memcpy(&t, in, (size_t)head);
  if (bases) bs = *bases;
  else memset(&bs, 0, sizeof bs);
  int n = t.n, at = head, kept = 0;
  if (n > MP_MAX) return false;
  int32_t payout_of[MP_MAX];
  bool keep[MP_MAX];
  for (int i = 0; i < n; i++) {
    if (len < at + 6) return false;
    uint32_t id;
    memcpy(&id, in + at, 4);
    int how = in[at + 4], no = in[at + 5];
    at += 6;
    Info *p = &t.p[kept];
    InfoBase *b = id ? base_for(&bs, id, true) : NULL;
    bool got = false;
    if (how == INFO_WHOLE) {
      if (len < at + (int)sizeof(Info)) return false;
      Info base;
      memcpy(&base, in + at, sizeof base);
      at += (int)sizeof(Info);
      if (base.id != id) return false;
      if (b) {
        b->info = base;
        b->no = (uint8_t)no;
        b->have = true;
      }
      *p = base;
      got = true;
    } else if (how == INFO_DELTA) {
      got = b && b->have && b->no == no;
      if (got) *p = b->info;
    } else if (how != INFO_SAME) {
      return false;
    }
    if (how != INFO_SAME) { // the changes
      if (len < at + 1) return false;
      int runs = in[at++];
      for (int r = 0; r < runs; r++) {
        if (len < at + 2) return false;
        int off = in[at], rl = in[at + 1];
        at += 2;
        if (rl == 0 || off + rl > (int)sizeof(Info) || len < at + rl) return false;
        if (got) memcpy((uint8_t *)p + off, in + at, (size_t)rl);
        at += rl;
      }
      if (got && p->id != id) return false;
    }
    for (int k = 0; k < s->n && k < MP_MAX && !got && id; k++) // what we had for them, if anything
      if (s->p[k].id == id) {
        *p = s->p[k];
        got = true;
      }
    keep[i] = got;
    if (got) kept++;
  }
  if (len < at + 4 * n + 1) return false;
  for (int i = 0; i < n; i++) memcpy(&payout_of[i], in + at + 4 * i, 4);
  at += 4 * n;
  for (int i = 0, k = 0; i < n; i++)
    if (keep[i]) t.payout[k++] = payout_of[i];
  t.n = (uint8_t)kept;
  int nt = in[at++];
  if (nt > TRADES || len != at + nt * (int)(1 + sizeof(Trade))) return false;
  for (int k = 0; k < nt; k++) {
    int i = in[at++];
    if (i >= TRADES) return false;
    memcpy(&t.trade[i], in + at, sizeof(Trade));
    at += (int)sizeof(Trade);
  }
  bases_keep(&bs, t.p, t.n);
  if (bases) *bases = bs;
  *s = t;
  return true;
}

_Static_assert(PARCEL_CAP <= 32 * PIECE, "Assembly.have has a bit for each piece");

int animal_pieces(int total) { return total <= 0 ? 0 : (total + PIECE - 1) / PIECE; }

const uint8_t *animal_piece(Assembly *as, int n, uint32_t from, const AnimalHdr *a, const uint8_t *piece, int plen,
                            int64_t now, int *len) {
  int total = a->total, off = a->off;
  // a piece is where a piece can be, and as long as that piece is
  if (total <= 0 || total > PARCEL_CAP || off % PIECE || off >= total || plen != a->len ||
      plen != (total - off < PIECE ? total - off : PIECE))
    return NULL;
  Assembly *s = NULL, *oldest = NULL;
  for (int i = 0; i < n && !s; i++)
    if (as[i].used && as[i].from == from && as[i].trade == a->trade && as[i].idx == a->idx) s = &as[i];
  for (int i = 0; i < n && !s; i++) {
    if (!as[i].used) s = &as[i];
    else if (!oldest || as[i].ms < oldest->ms) oldest = &as[i];
  }
  if (!s) s = oldest;
  if (!s) return NULL;
  if (!s->used || s->from != from || s->trade != a->trade || s->idx != a->idx || s->total != total) {
    s->used = true; // a new parcel (or the same one, packed again)
    s->from = from;
    s->trade = a->trade;
    s->idx = a->idx;
    s->total = (uint16_t)total;
    s->have = 0;
  }
  memcpy(s->data + off, piece, (size_t)plen);
  s->have |= 1u << (off / PIECE);
  s->ms = now;
  int pieces = animal_pieces(total);
  if (s->have != (pieces >= 32 ? 0xffffffffu : (1u << pieces) - 1)) return NULL;
  s->used = false;
  *len = total;
  return s->data;
}

static bool same_addr(const NetAddr *a, const NetAddr *b) { return a->ip == b->ip && a->port == b->port; }

// Who may send this: a client hears only its host (which passes on the others'
// packets); the host hears each player only from the address they joined from, and a
// newcomer only saying hello. Anyone else who finds the port is ignored.
bool sender_ok(const Hdr *h, const NetAddr *from) {
  if (!h->from) return false;
  if (g_mode == MODE_CLIENT) return same_addr(from, &g_host_addr);
  if (g_mode != MODE_HOST) return false;
  const Slot *s = slot_by_id(h->from);
  if (s) return !s->local && same_addr(&s->addr, from);
  return h->type == PK_INFO || h->type == PK_PING || h->type == PK_BYE;
}

// A player's state as it came off the network: strings ended, counts and numbers
// within what the rest of the mod expects.
void info_clean(Info *p) {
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

void state_clean(State *s) {
  if (s->n > MP_MAX) s->n = MP_MAX;
  if (s->phase > PH_RESULTS) s->phase = PH_LOBBY;
  for (int i = 0; i < MP_MAX; i++) info_clean(&s->p[i]);
  for (int i = 0; i < RACE_LANES; i++) {
    if (s->lane_horse[i] >= MY_MAX_HORSES) s->lane_horse[i] = 0;
    if (s->lane_place[i] < 0 || s->lane_place[i] > 8) s->lane_place[i] = 0;
  }
}

static bool printable(char *str, size_t n) {
  str[n - 1] = 0;
  for (char *c = str; *c; c++)
    if ((unsigned char)*c < 32 || (unsigned char)*c > 126) return false;
  return true;
}

bool beacon_read(const void *buf, int len, Beacon *out) {
  if (len != (int)sizeof *out) return false;
  memcpy(out, buf, sizeof *out);
  if (out->magic != BEACON_MAGIC || !out->id || !out->players || out->phase > PH_RESULTS) return false;
  if (!printable(out->name, sizeof out->name) || !out->name[0]) return false;
  if (!printable(out->relay, sizeof out->relay)) return false;
  if (out->flags & BEACON_RELAY) {
    for (int i = 0; i < 4; i++)
      if (!((out->room[i] >= 'A' && out->room[i] <= 'Z') || (out->room[i] >= 'a' && out->room[i] <= 'z'))) return false;
    if (!out->relay[0]) return false;
  }
  return true;
}

// A place's name as it reads after "at": "the Saloon", "Lasso-Mart", "home". Names
// of a kind of place take "the"; the names of farms, shops and people's places do not.
const char *place_text(const char *name) {
  static char out[40];
  static const char *const k_the[] = {"Race Track", "Old Abandoned Track", "Paddock", "Cave", "Tent",
                                      "Saloon", "Power Plant", "Sumo Ring", "Hypnotist", "CRISPR Lab",
                                      "Normal Suburban House", "Circus", "Jockey Club"};
  if (!strcmp(name, "My House")) return "home"; // their own house, in their game
  bool the = false;
  for (size_t i = 0; i < sizeof k_the / sizeof k_the[0]; i++) the |= !strcmp(name, k_the[i]);
  snprintf(out, sizeof out, "%s%.*s", the ? "the " : "", (int)(sizeof out - 5), name);
  return out;
}

// ---------------------------------------------------------------- a shared horse

int share_pack(const char *name, const uint8_t *game, int len, uint8_t *out, int cap) {
  char why[8];
  if (!game || len <= 0 || len > HORSE_GAME_MAX || cap < SHARE_HDR + len || !horse_check(game, len, why, sizeof why))
    return 0;
  memset(out, 0, SHARE_HDR);
  snprintf((char *)out, NAME_LEN, "%s", name ? name : "");
  uint16_t n = (uint16_t)len;
  memcpy(out + NAME_LEN, &n, 2);
  memcpy(out + SHARE_HDR, game, (size_t)len);
  return SHARE_HDR + len;
}

int share_unpack(const uint8_t *in, int len, char name[NAME_LEN], uint8_t *game, int cap, char *why, size_t why_n) {
  if (why_n) why[0] = 0;
  uint16_t n = 0;
  if (!in || len < SHARE_HDR) {
    snprintf(why, why_n, "too short");
    return 0;
  }
  memcpy(&n, in + NAME_LEN, 2);
  if (!n || n > HORSE_GAME_MAX || n > cap || len != SHARE_HDR + n) {
    snprintf(why, why_n, "the length does not add up");
    return 0;
  }
  if (!horse_check(in + SHARE_HDR, n, why, why_n)) return 0;
  memcpy(name, in, NAME_LEN);
  name[NAME_LEN - 1] = 0;
  for (char *p = name; *p; p++)
    if ((unsigned char)*p < ' ' || (unsigned char)*p > '~') *p = '?';
  if (!name[0]) snprintf(name, NAME_LEN, "Horse");
  memcpy(game, in + SHARE_HDR, n);
  return n;
}
