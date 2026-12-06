// The wire protocol: packing the session, and checking what comes off the network.
#include "mp_internal.h"

// The session on the wire: only the players there are and the trades under way, not
// the whole State (which has room for eight players and four trades): two players
// fit in well under one network packet (about 1200 bytes travel whole on any path).
//   [State up to p] [n x Info] [n x payout] [u8 count] [count x (u8 slot, Trade)]
int state_pack(const State *s, uint8_t *out, int cap) {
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

bool state_unpack(const uint8_t *in, int len, State *s) {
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
