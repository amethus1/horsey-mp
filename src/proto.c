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
// Eight players racing fit in well under one network packet (about 1200 bytes travel
// whole on any path).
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
  int need = len + n * (player_max() + 4) + 1 + TRADES * (int)(1 + sizeof(Trade));
  if (need > cap) return -1;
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
  // what each player gets: new bases first (at most WHOLE_PER_PACKET whole Infos in all),
  // then the second sending of recent ones, then changes
  int whole_left = WHOLE_PER_PACKET, how[MP_MAX], dsize[MP_MAX];
  InfoBase *base[MP_MAX];
  for (int i = 0; i < n; i++) {
    const Info *p = &s->p[i];
    InfoBase *b = base[i] = bs ? base_for(bs, p->id, true) : NULL;
    how[i] = -1;
    dsize[i] = b && b->info.id ? delta_write(p, &b->info, NULL) : 1 << 30;
    if (b && whole_left > 0 && (dsize[i] > 1 + DELTA_MAX || now >= b->renew)) {
      b->no++; // a new base
      b->info = *p;
      b->fulls = 1; // and once more, in case this one is lost
      b->renew = now + BASE_RENEW_MS + (int64_t)(i * 397 % 1000); // not all at once
      dsize[i] = 1;
      how[i] = INFO_WHOLE;
      whole_left--;
    }
  }
  for (int i = 0; i < n; i++) {
    InfoBase *b = base[i];
    if (how[i] >= 0) continue;
    if (!b || (b->fulls > 0 && whole_left > 0)) {
      how[i] = INFO_WHOLE;
      if (b) {
        b->fulls--;
        whole_left--;
      }
    } else {
      how[i] = b->info.id && dsize[i] <= 1 + DELTA_MAX ? INFO_DELTA : INFO_SAME;
    }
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
