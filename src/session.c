// The session: hosting, joining (directly or through the relay), the roster, clock
// pings, receiving packets, and parcels (animals on their way to another game).
#include "mp_internal.h"

// ---------------------------------------------------------------- state

int g_mode;
State g_st; // host: the session; client: the latest from the host
static int64_t g_st_ms; // when it arrived
static uint32_t g_seq;
NetAddr g_host_addr;
char g_host_str[64];
int64_t g_offset; // host clock - our clock
static int64_t g_best_rtt = 1 << 30;
int64_t g_last_info_ms, g_last_ping_ms, g_last_state_ms, g_joined_ms;

Slot g_slot[MP_MAX]; // host only
static bool g_host_looking; // client: the host's address is being looked up
static Bases g_tx, g_rx; // each player's Info base, as sent (host) and received (client)
static void sure_reset(void);
char g_relay_str[96]; // the relay to meet through, "" none
char g_last_join[64]; // the code or address last joined (offered again next time)

// ---------------------------------------------------------------- packets

void send_pk(const NetAddr *to, int type, const void *body, size_t len) {
  static uint8_t buf[8192];
  if (len + sizeof(Hdr) > sizeof buf) return;
  Hdr h = {MAGIC, (uint8_t)type, PROTO_VERSION, 0, g_me.id, ++g_seq};
  memcpy(buf, &h, sizeof h);
  if (len) memcpy(buf + sizeof h, body, len);
  net_send(to, buf, sizeof h + len);
}

Slot *slot_by_id(uint32_t id) {
  for (int i = 0; i < MP_MAX; i++)
    if (g_slot[i].used && g_slot[i].info.id == id) return &g_slot[i];
  return NULL;
}

const Info *player(uint32_t id) {
  for (int i = 0; i < g_st.n; i++)
    if (g_st.p[i].id == id) return &g_st.p[i];
  return NULL;
}

bool in_session(void) {
  if (g_mode == MODE_HOST) return true;
  return g_mode == MODE_CLIENT && g_st_ms && now_ms() - g_st_ms < 3000;
}

// ---------------------------------------------------------------- host

static void host_add_or_update(const Info *in, const NetAddr *from, int64_t now) {
  Slot *s = slot_by_id(in->id);
  if (!s) {
    for (int i = 0; i < MP_MAX && !s; i++)
      if (!g_slot[i].used) s = &g_slot[i];
    if (!s) return; // full
    memset(s, 0, sizeof *s);
    s->used = true;
    memset(g_tx.ids, 0, sizeof g_tx.ids); // everyone's base again, for the newcomer
    char msg[96];
    snprintf(msg, sizeof msg, "%.16s joined", in->name);
    hmp_log("mp: %s", msg); // the panel's notice comes from the roster
    hmp_log("mp: player %08x is %.16s", in->id, in->name);
  }
  s->info = *in;
  s->info.name[NAME_LEN - 1] = 0;
  if (from) s->addr = *from;
  s->local = from == NULL;
  s->last_ms = now;
}

void host_update(int64_t now) {
  host_add_or_update(&g_me, NULL, now);
  for (int i = 0; i < MP_MAX; i++) {
    if (g_slot[i].used && !g_slot[i].local && now - g_slot[i].last_ms > DROP_MS) {
      char msg[96];
      snprintf(msg, sizeof msg, "%.16s left", g_slot[i].info.name);
      hmp_log("mp: %s", msg);
      g_slot[i].used = false;
    }
  }
  State *s = &g_st;
  switch (s->phase) {
  case PH_LOBBY:
    if (g_start_request) host_start(now);
    else host_auto_start(now);
    break;
  case PH_COUNTDOWN:
    if (now >= s->start_at) s->phase = PH_RACING;
    break;
  case PH_RACING:
    host_racing(now);
    break;
  case PH_RESULTS:
    if (now >= s->phase_end || (g_next_request && now >= s->phase_end - RESULTS_MS + RESULTS_MIN_MS)) {
      s->phase_end = now;
      s->phase = PH_LOBBY;
      memset(s->lane_id, 0, sizeof s->lane_id);
      memset(s->lane_horse, 0, sizeof s->lane_horse);
    }
    break;
  }
  g_start_request = g_end_request = g_next_request = false;
  if (s->phase != PH_LOBBY) s->auto_in = 0;
  s->n = 0;
  for (int i = 0; i < MP_MAX; i++) {
    if (!g_slot[i].used) continue;
    s->p[s->n] = g_slot[i].info;
    s->payout[s->n] = 0;
    for (int k = 0; k < g_npay; k++)
      if (g_pay_id[k] == g_slot[i].info.id) s->payout[s->n] += g_pay_amt[k];
    s->n++;
  }
  host_trades(now);
  g_st_ms = now_ms();
  if (now - g_last_state_ms >= 100) {
    g_last_state_ms = now;
    static uint8_t wire[8192];
    int wl = state_pack(s, &g_tx, now, wire, (int)sizeof wire);
    static int s_packets, s_max;
    if (s->n >= 2) {
      s_packets++;
      if (wl > s_max) s_max = wl;
      if (s_packets == 50 || s_packets % 3000 == 0)
        hmp_log("mp: state packet %d bytes for %d players (largest %d)", wl, s->n, s_max);
    }
    for (int i = 0; i < MP_MAX && wl > 0; i++)
      if (g_slot[i].used && !g_slot[i].local) send_pk(&g_slot[i].addr, PK_STATE, wire, (size_t)wl);
  }
}

// ---------------------------------------------------------------- sure messages

// Chat lines and loan calls must not get lost on the way (UDP drops a packet now and
// then): each carries a number, everyone it is for answers PK_ACK, and it goes again
// every half second to those who have not, for ten seconds or until they leave.
#define SURE_MAX 16
typedef struct {
  bool used;
  uint8_t type;
  uint16_t len;
  uint32_t msg;
  uint32_t wait[MP_MAX]; // players yet to answer (0 = answered)
  int64_t first_ms, last_ms;
  uint8_t body[SURE_BODY];
} Sure;
static Sure g_sure[SURE_MAX];
static uint32_t g_sure_no;
static uint64_t g_seen[64]; // sender << 32 | number, of those that reached me
static int g_seen_n;

static void sure_reset(void) {
  memset(g_sure, 0, sizeof g_sure);
  memset(g_seen, 0, sizeof g_seen);
  g_seen_n = 0;
}

static void sure_put(uint32_t to, const Sure *m) {
  uint8_t buf[sizeof(SureHdr) + SURE_BODY];
  SureHdr sh = {to, m->msg};
  memcpy(buf, &sh, sizeof sh);
  memcpy(buf + sizeof sh, m->body, m->len);
  if (to) send_to(to, m->type, buf, sizeof sh + m->len);
  else send_all(m->type, buf, sizeof sh + m->len);
}

void send_sure(uint32_t to, int type, const void *body, size_t len) {
  if (len > SURE_BODY) return;
  Sure *m = &g_sure[0];
  for (int i = 0; i < SURE_MAX; i++) {
    if (!g_sure[i].used) {
      m = &g_sure[i];
      break;
    }
    if (g_sure[i].first_ms < m->first_ms) m = &g_sure[i]; // all busy: the oldest goes
  }
  memset(m, 0, sizeof *m);
  if (!g_sure_no) g_sure_no = plat_random32() | 1; // not 0, and new after a restart
  m->msg = g_sure_no++;
  m->type = (uint8_t)type;
  m->len = (uint16_t)len;
  memcpy(m->body, body, len);
  int k = 0;
  if (to) m->wait[k++] = to;
  else
    for (int i = 0; i < g_st.n && k < MP_MAX; i++)
      if (g_st.p[i].id != g_me.id) m->wait[k++] = g_st.p[i].id;
  m->used = k > 0;
  m->first_ms = m->last_ms = now_ms();
  sure_put(to, m);
}

void sure_tick(void) {
  int64_t now = now_ms();
  for (int i = 0; i < SURE_MAX; i++) {
    Sure *m = &g_sure[i];
    if (!m->used || now - m->last_ms < 500) continue;
    m->last_ms = now;
    bool waiting = false;
    for (int k = 0; k < MP_MAX; k++) {
      if (!m->wait[k]) continue;
      if (!player(m->wait[k])) m->wait[k] = 0; // gone
      else {
        waiting = true;
        sure_put(m->wait[k], m);
      }
    }
    if (!waiting || now - m->first_ms > 10000) m->used = false;
  }
}

static void on_ack(const Hdr *h, const uint8_t *body, int len) {
  if (len != (int)sizeof(SureHdr)) return;
  SureHdr a;
  memcpy(&a, body, sizeof a);
  for (int i = 0; i < SURE_MAX; i++)
    if (g_sure[i].used && g_sure[i].msg == a.msg)
      for (int k = 0; k < MP_MAX; k++)
        if (g_sure[i].wait[k] == h->from) g_sure[i].wait[k] = 0;
}

// A sure message for me: answer it, and say whether it is the first copy to arrive.
static bool sure_first(const Hdr *h, const SureHdr *sh) {
  SureHdr ack = {h->from, sh->msg};
  send_to(h->from, PK_ACK, &ack, sizeof ack);
  uint64_t key = (uint64_t)h->from << 32 | sh->msg;
  for (int k = 0; k < 64; k++)
    if (g_seen[k] == key) return false;
  g_seen[g_seen_n++ % 64] = key;
  return true;
}

// ---------------------------------------------------------------- receiving

// A packet of the mod's from another version of it (it never sees this one's). Both
// sides are told, so nobody waits for a game that cannot answer: the host answers a
// newcomer's hello with a bare PK_BYE of its own version (never more often than twice
// a second, and smaller than what it answers).
static void other_version(const Hdr *h, const NetAddr *from, int64_t now) {
  static int64_t s_said, s_answered;
  bool newer = h->version > PROTO_VERSION; // then I am the one to update
  const char *msg = NULL;
  if (g_mode == MODE_HOST && h->type == PK_INFO) {
    if (now - s_answered >= 500) {
      s_answered = now;
      send_pk(from, PK_BYE, NULL, 0);
    }
    msg = newer ? "A newer mod tried to join: restart Horsey MP to update"
                : "An older mod tried to join: they need to restart Horsey MP to update";
  } else if (g_mode == MODE_CLIENT && from->ip == g_host_addr.ip && from->port == g_host_addr.port) {
    msg = newer ? "The host's mod is newer: restart Horsey MP to update"
                : "The host's mod is older: they need to restart Horsey MP to update";
  }
  if (msg && (!s_said || now - s_said > 20000)) {
    s_said = now;
    note(msg);
    hmp_log("mp: version %d here, %d there", PROTO_VERSION, h->version);
  }
}

// Host: pass a packet on, unchanged, to everyone but its sender.
static void relay_all(const Hdr *h, const uint8_t *raw, int rawlen) {
  for (int i = 0; i < MP_MAX; i++)
    if (g_slot[i].used && !g_slot[i].local && g_slot[i].info.id != h->from)
      net_send(&g_slot[i].addr, raw, (size_t)rawlen);
}

void receive(int64_t now) {
  static uint8_t buf[16384];
  for (int k = 0; k < 400; k++) {
    NetAddr from;
    int n = net_recv(buf, sizeof buf, &from);
    if (n < 0) break;
    if (n < (int)sizeof(Hdr)) continue;
    Hdr h;
    memcpy(&h, buf, sizeof h);
    if (h.magic == MAGIC && h.version != PROTO_VERSION && h.from != g_me.id) {
      other_version(&h, &from, now);
      continue;
    }
    if (h.magic != MAGIC || h.from == g_me.id || !sender_ok(&h, &from)) continue;
    const uint8_t *body = buf + sizeof h;
    int len = n - (int)sizeof h;
    switch (h.type) {
    case PK_INFO:
      if (g_mode == MODE_HOST && len == (int)sizeof(Info)) {
        Info in;
        memcpy(&in, body, sizeof in);
        if (in.id != h.from) break; // only their own
        info_clean(&in);
        host_add_or_update(&in, &from, now);
      }
      break;
    case PK_PING:
      if (g_mode == MODE_HOST && len == (int)sizeof(Ping)) {
        Ping p;
        memcpy(&p, body, sizeof p);
        p.t_host = now;
        send_pk(&from, PK_PONG, &p, sizeof p);
      }
      break;
    case PK_PONG:
      if (g_mode == MODE_CLIENT && len == (int)sizeof(Ping)) {
        Ping p;
        memcpy(&p, body, sizeof p);
        int64_t rtt = now - p.t_client;
        g_best_rtt += 1; // let a slowly worsening network replace an old best
        if (rtt >= 0 && rtt <= g_best_rtt) {
          g_best_rtt = rtt;
          g_offset = p.t_host - (p.t_client + rtt / 2);
        }
      }
      break;
    case PK_STATE:
      if (g_mode == MODE_CLIENT && state_unpack(body, len, &g_st, &g_rx)) {
        bool first = !g_st_ms;
        state_clean(&g_st);
        g_st_ms = now;
        if (first) note("connected to the host");
      }
      break;
    case PK_POSE:
      on_pose(&h, body, len, buf, n);
      break;
    case PK_TRUCK: // where their truck is on the map, and how it looks
      if (map_decode(h.from, body, len) && g_mode == MODE_HOST)
        for (int i = 0; i < MP_MAX; i++) // pass it on, unchanged
          if (g_slot[i].used && !g_slot[i].local && g_slot[i].info.id != h.from)
            net_send(&g_slot[i].addr, buf, (size_t)n);
      break;
    case PK_CHAT: // a line someone said, or (PK_LOAN) a lender asking for their animal back,
    case PK_LOAN: // or (PK_SHARE) a horse shared in the chat
    case PK_SHARE:
      if (len >= (int)sizeof(SureHdr)) {
        SureHdr sh;
        memcpy(&sh, body, sizeof sh);
        if (h.type == PK_SHARE) { // checked before it is kept or passed on
          char nm[NAME_LEN], why[120];
          static uint8_t g[HORSE_GAME_MAX];
          if (!share_unpack(body + sizeof sh, len - (int)sizeof sh, nm, g, (int)sizeof g, why, sizeof why)) {
            hmp_log("mp: a shared horse from %u turned away: %s", h.from, why);
            break;
          }
        }
        if (sh.to == 0 && g_mode == MODE_HOST) relay_all(&h, buf, n);
        if (sh.to == 0 || sh.to == g_me.id) {
          if (!sure_first(&h, &sh)) break; // a copy sent again: answered, not acted on
          const uint8_t *b = body + sizeof sh;
          int bl = len - (int)sizeof sh;
          if (h.type == PK_CHAT) on_chat(&h, b, bl);
          else if (h.type == PK_SHARE) on_share(&h, b, bl);
          else on_loan_call(&h, b, bl);
        } else if (g_mode == MODE_HOST) {
          Slot *s = slot_by_id(sh.to);
          if (s && !s->local) net_send(&s->addr, buf, (size_t)n);
        }
      }
      break;
    case PK_CARGO: // what is in their trailer (while they trade)
      on_cargo(h.from, body, len);
      if (g_mode == MODE_HOST) relay_all(&h, buf, n);
      break;
    case PK_ANIMAL: // an animal they gave me, or (host) someone else
    case PK_GOT:    // ... and the answer
    case PK_ACK:    // a sure message arrived
      if (len >= 4) {
        uint32_t to;
        memcpy(&to, body, 4);
        if (to == g_me.id) {
          if (h.type == PK_ANIMAL) on_animal(&h, body, len);
          else if (h.type == PK_GOT) on_got(&h, body, len);
          else on_ack(&h, body, len);
        } else if (g_mode == MODE_HOST) {
          Slot *s = slot_by_id(to);
          if (s && !s->local) net_send(&s->addr, buf, (size_t)n);
        }
      }
      break;
    case PK_BYE:
      if (g_mode == MODE_HOST) {
        Slot *s = slot_by_id(h.from);
        if (s) s->last_ms = 0;
      }
      break;
    }
  }
}

// Everyone else (through the host), or one player.
void send_all(int type, const void *body, size_t len) {
  if (g_mode == MODE_CLIENT) {
    send_pk(&g_host_addr, type, body, len);
  } else {
    for (int i = 0; i < MP_MAX; i++)
      if (g_slot[i].used && !g_slot[i].local) send_pk(&g_slot[i].addr, type, body, len);
  }
}

void send_to(uint32_t id, int type, const void *body, size_t len) {
  if (g_mode == MODE_CLIENT) {
    send_pk(&g_host_addr, type, body, len);
  } else {
    Slot *s = slot_by_id(id);
    if (s && !s->local) send_pk(&s->addr, type, body, len);
  }
}

// ---------------------------------------------------------------- parcels

// Animals on their way (packets in proto.h: AnimalHdr), and loans going back.
Parcel g_out[OUT_MAX]; // animals I gave, until the other game has them
Expect g_expect[8]; // trades whose animals I may receive
int g_expect_n;
static uint32_t g_got[32]; // trade * 8 + idx of animals I received
static int g_got_n;
bool g_deaf; // test (mp deaf 1): ignore animals sent to me

static Assembly g_asm[ASSEMBLIES]; // animals coming in, piece by piece

// parcels.bin: the parcels on their way, so an animal is not lost when the game closes
// before the other game has it.
static void parcels_path(char *out, size_t n) { snprintf(out, n, "%s/parcels.bin", hmp_home()); }

static void parcels_save(void) {
  char path[1024], tmp[1040];
  parcels_path(path, sizeof path);
  uint32_t magic = 0x31435048u, n = 0, sz = sizeof(Parcel); // "HPC1"
  for (int i = 0; i < OUT_MAX; i++) n += g_out[i].used;
  if (!n) {
    remove(path);
    return;
  }
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return;
  fwrite(&magic, 4, 1, f);
  fwrite(&n, 4, 1, f);
  fwrite(&sz, 4, 1, f);
  for (int i = 0; i < OUT_MAX; i++)
    if (g_out[i].used) fwrite(&g_out[i], sizeof g_out[i], 1, f);
  if (fclose(f) == 0) plat_replace(tmp, path);
}

void parcels_load(void) {
  char path[1024];
  parcels_path(path, sizeof path);
  FILE *f = fopen(path, "rb");
  if (!f) return;
  uint32_t magic = 0, n = 0, sz = 0;
  int got = 0;
  if (fread(&magic, 4, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && fread(&sz, 4, 1, f) == 1 &&
      magic == 0x31435048u && sz == sizeof(Parcel) && n <= OUT_MAX) {
    for (uint32_t i = 0; i < n; i++) {
      Parcel p;
      if (fread(&p, sizeof p, 1, f) != 1) break;
      if (!p.used || p.len <= 0 || p.len > PARCEL_CAP) continue;
      p.name[sizeof p.name - 1] = 0;
      p.to_name[sizeof p.to_name - 1] = 0;
      p.orphan = p.saved = true; // its trade was in another session: it only goes back
      g_out[got++] = p;
    }
  }
  fclose(f);
  if (got) hmp_log("mp: %d animal(s) were on their way when the game closed", got);
}

static void parcel_free(Parcel *p) {
  p->used = false;
  if (p->saved) {
    p->saved = false;
    parcels_save();
  }
}

// Animals in my trailer of this name and dna (clones share both).
static int trailer_twins(const char *name, uint32_t dna) {
  CargoAnimal c[CARGO_MAX];
  int n = cargo_list(c, CARGO_MAX), k = 0;
  for (int i = 0; i < n && dna; i++) k += !strcmp(c[i].name, name) && cargo_dna(c[i].key) == dna;
  return k;
}

void parcel_send(Parcel *p) {
  if (!p->saved) { // a new parcel (out of the trailer now): on disk before it goes
    const Info *o = player(p->to);
    snprintf(p->to_name, sizeof p->to_name, "%s", o ? o->name : "them");
    p->twins = trailer_twins(p->name, p->dna);
    p->orphan = false;
    p->saved = true;
    parcels_save();
  }
  static uint8_t buf[sizeof(AnimalHdr) + PIECE];
  for (int off = 0; off < p->len; off += PIECE) {
    int n = p->len - off < PIECE ? p->len - off : PIECE;
    AnimalHdr h = {p->to, p->trade, p->idx, 0, (uint16_t)n, (uint16_t)off, (uint16_t)p->len};
    memcpy(buf, &h, sizeof h);
    memcpy(buf + sizeof h, p->data + off, (size_t)n);
    send_to(p->to, PK_ANIMAL, buf, sizeof h + (size_t)n);
  }
  p->last_ms = now_ms();
}

// An animal that could not be delivered goes back into my trailer.
static void parcel_back(Parcel *p, const char *why) {
  const Info *o = player(p->to);
  char nm[16];
  if (cargo_unpack(p->data, p->len, nm))
    trade_say("%s %s, so %s is back in your trailer", o ? o->name : "They", why, p->name);
  else
    trade_say("%s %s, and %s could not be put back!", o ? o->name : "They", why, p->name);
  parcel_free(p);
}

// A parcel from before the game closed: back into the trailer once the game is on the
// map (a save is loaded), unless the trailer has it already (the game was not saved
// after the trade, so the save still had it): more animals of its name and genes than
// were left when it went. When that cannot be told, it goes back: two of one animal
// beat none.
static void orphan_tick(Parcel *p, int64_t now) {
  static int64_t s_map_since, s_tried;
  if (!map_on_now()) {
    s_map_since = 0;
    return;
  }
  if (!s_map_since) s_map_since = now;
  if (now - s_map_since < 2000 || now - s_tried < 3000) return;
  s_tried = now;
  if (p->dna && trailer_twins(p->name, p->dna) > p->twins) {
    trade_say("%s did not reach %s before the game closed; it is still in your trailer", p->name, p->to_name);
    parcel_free(p);
    return;
  }
  char nm[16];
  if (cargo_unpack(p->data, p->len, nm)) {
    trade_say("%s did not reach %s before the game closed, so it is back in your trailer", p->name, p->to_name);
    g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
    parcel_free(p);
  }
}

void parcels_tick(void) {
  int64_t now = now_ms();
  for (int i = 0; i < OUT_MAX; i++) {
    Parcel *p = &g_out[i];
    if (!p->used) continue;
    if (p->orphan) {
      orphan_tick(p, now);
      continue;
    }
    if (now - p->first_ms > 60000) {
      parcel_back(p, "did not get the animal in a minute");
      for (int k = 0; k < LOAN_MAX && (p->idx & RETURN_BIT); k++)
        if (g_loan[k].used && !g_loan[k].mine && g_loan[k].trade == p->trade) g_loan[k].sending = false;
    }
    else if (now - p->last_ms > 700 && g_mode != MODE_OFF) parcel_send(p);
  }
}

void on_animal(const Hdr *h, const uint8_t *body, int len) {
  AnimalHdr a;
  if (len < (int)sizeof a) return;
  memcpy(&a, body, sizeof a);
  if ((int)sizeof a + a.len != len || a.to != g_me.id || g_deaf || (a.idx & ~RETURN_BIT) >= OFFER_ANIMALS) return;
  bool expected = false;
  const Info *sender = player(h->from);
  Loan *back = NULL; // a loan of mine coming back
  if (a.idx & RETURN_BIT) {
    back = sender ? loan_find(true, sender->name, a.trade, a.idx & 7) : NULL;
    expected = back != NULL;
  }
  for (int k = 0; k < 8 && !(a.idx & RETURN_BIT); k++)
    if (g_expect[k].trade == a.trade && g_expect[k].from == h->from) expected = true;
  if (!expected) { // not from a trade I made with them (or not yet seen done)
    if (a.idx & RETURN_BIT) { // a loan that is over: I have it back (1), or I took my copy back (2)
      bool had = false;
      for (int k = 0; k < 32; k++) had |= g_got[k] == ((a.trade * 8u + (a.idx & 7)) ^ 0x80000000u);
      AnimalHdr got = {h->from, a.trade, a.idx, had ? 1 : 2, 0, 0, 0};
      send_to(h->from, PK_GOT, &got, sizeof got);
    }
    return;
  }
  uint32_t tag = (a.trade * 8u + (a.idx & 7)) ^ (a.idx & RETURN_BIT ? 0x80000000u : 0);
  bool have = false;
  for (int k = 0; k < 32; k++)
    if (g_got[k] == tag) have = true;
  uint8_t ok = 1;
  if (!have) {
    int whole = 0;
    const uint8_t *data = animal_piece(g_asm, ASSEMBLIES, h->from, &a, body + sizeof a, a.len, now_ms(), &whole);
    if (!data) return; // more pieces to come
    char nm[16];
    const Info *o = player(h->from);
    ok = cargo_unpack(data, whole, nm);
    if (ok) {
      g_got[g_got_n++ % 32] = tag;
      if (back) {
        back->used = false;
        loans_save();
        trade_say("%s is back from %s", nm, o ? o->name : "them");
      } else {
        trade_say("%s from %s is in your trailer now", nm, o ? o->name : "them");
      }
      g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
    } else {
      trade_say("An animal from %s could not be made in your game; it goes back to them", o ? o->name : "them");
    }
  }
  AnimalHdr got = {h->from, a.trade, a.idx, ok, 0, 0, 0};
  send_to(h->from, PK_GOT, &got, sizeof got);
}

void on_got(const Hdr *h, const uint8_t *body, int len) {
  AnimalHdr a;
  if (len != (int)sizeof a) return;
  memcpy(&a, body, sizeof a);
  if (a.to != g_me.id) return;
  for (int i = 0; i < OUT_MAX; i++) {
    Parcel *p = &g_out[i];
    if (!p->used || p->orphan || p->to != h->from || p->trade != a.trade || p->idx != a.idx) continue;
    if (a.ok) {
      hmp_log("mp: %s arrived", p->name);
      parcel_free(p);
      if (p->idx & RETURN_BIT) {
        const Info *o = player(h->from);
        Loan *l = o ? loan_find(false, o->name, p->trade, p->idx & 7) : NULL;
        if (l) {
          l->used = false;
          loans_save();
        }
        if (a.ok == 2) trade_say("%s had taken %s back already: the loan is over", o ? o->name : "They", p->name);
        else trade_say("%s is back with %s", p->name, o ? o->name : "them");
      }
    } else {
      parcel_back(p, "could not take the animal");
      if (p->idx & RETURN_BIT)
        for (int k = 0; k < LOAN_MAX; k++)
          if (g_loan[k].used && !g_loan[k].mine && g_loan[k].trade == p->trade) g_loan[k].sending = false;
    }
  }
}

// ---------------------------------------------------------------- setup

void set_name(const char *name) {
  memset(g_me.name, 0, sizeof g_me.name);
  snprintf(g_me.name, sizeof g_me.name, "%s", name);
}

// HMP_BIND=127.0.0.1 keeps a test session on this Mac (and away from the firewall).
static const char *bind_addr(void) {
  const char *b = getenv("HMP_BIND");
  return b && *b ? b : "0.0.0.0";
}

// Settings kept between games: mp.cfg in the copy's folder, "key=value" lines.
//   name=Rider              my name in sessions
//   relay=host:port         the relay to meet through (else HMP_RELAY, else none)
//   join=KQXB               the code or address last joined
// mp.cfg: the name, the relay, the last game joined, and every option (kept when it
// changes, see cfg_tick). What is set at launch (HMP_CARE, HMP_RACE...) wins.
static void cfg_path(char *out, size_t n) { snprintf(out, n, "%s/mp.cfg", hmp_home()); }

void cfg_load(char *name, size_t nn) {
  char path[1024], line[160];
  cfg_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  const char *care_env = getenv("HMP_CARE");
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    char *v = strchr(line, '=');
    if (!v) continue;
    *v++ = 0;
    if (!strcmp(line, "name") && *v) snprintf(name, nn, "%s", v);
    else if (!strcmp(line, "relay")) snprintf(g_relay_str, sizeof g_relay_str, "%s", v);
    else if (!strcmp(line, "join")) snprintf(g_last_join, sizeof g_last_join, "%s", v);
    else if (!strcmp(line, "care") && !(care_env && *care_env)) race_set_care(race_care_parse(v));
    else if (!strcmp(line, "autoenter")) g_auto_enter = atoi(v) != 0;
    else if (!strcmp(line, "horses") && atoi(v) >= 1 && atoi(v) <= MY_MAX_HORSES) {
      g_old_want = atoi(v);
      g_old_want_set = true;
    } else if (!strcmp(line, "role") && (!strcmp(v, "race") || !strcmp(v, "watch"))) {
      g_me.racer = !strcmp(v, "race");
      g_role_chosen = true;
    } else {
      opt_load(line, v); // the rest of the options (mp.c)
    }
  }
  fclose(f);
}

// The options as mp.cfg keeps them (also to see when they change).
static void cfg_options(char *out, size_t n) {
  int care = race_care();
  int k = snprintf(out, n, "care=%s%s%s%s\nautoenter=%d\n", care ? "" : "none", care & CARE_FOOD ? "food," : "",
                   care & CARE_REST ? "rest," : "", care & CARE_AGE ? "age," : "", g_auto_enter ? 1 : 0);
  if (g_old_want_set && k > 0 && (size_t)k < n) k += snprintf(out + k, n - (size_t)k, "horses=%d\n", g_old_want);
  if (g_role_chosen && !g_lane_manual && k > 0 && (size_t)k < n)
    k += snprintf(out + k, n - (size_t)k, "role=%s\n", g_me.racer ? "race" : "watch");
  if (k > 0 && (size_t)k < n) opt_save(out + k, n - (size_t)k);
}

void cfg_save(void) {
  char path[1024], opts[512];
  cfg_path(path, sizeof path);
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "name=%s\n", g_me.name);
  if (g_relay_str[0]) fprintf(f, "relay=%s\n", g_relay_str);
  if (g_last_join[0]) fprintf(f, "join=%s\n", g_last_join);
  cfg_options(opts, sizeof opts);
  fputs(opts, f);
  fclose(f);
}

// Twice a second: the options changed (a button, a command), so mp.cfg is written.
void cfg_tick(void) {
  static char last[512];
  static bool have;
  if (g_frame_n % 30) return;
  char now[512];
  cfg_options(now, sizeof now);
  if (have && strcmp(now, last)) cfg_save();
  snprintf(last, sizeof last, "%s", now);
  have = true;
}

static void session_reset(void) {
  sure_reset();
  memset(&g_tx, 0, sizeof g_tx);
  memset(&g_rx, 0, sizeof g_rx);
  memset(&g_st, 0, sizeof g_st);
  memset(g_slot, 0, sizeof g_slot);
  g_st_ms = 0;
  g_offset = 0;
  g_best_rtt = 1 << 30;
}

// Host: through the relay when there is one (friends join with its code), else on
// this Mac's UDP port (friends on the same network join with its address).
bool start_host(int port) {
  bool relay = g_relay_str[0] && port <= 0;
  if (relay ? !net_open(bind_addr(), 0) || !net_relay_open(g_relay_str, NULL) : !net_open(bind_addr(), port > 0 ? port : DEFAULT_PORT)) {
    note(relay ? "cannot reach the relay" : "cannot open the network port");
    return false;
  }
  g_mode = MODE_HOST;
  session_reset();
  char msg[96];
  if (relay) snprintf(msg, sizeof msg, "hosting: getting a room code...");
  else snprintf(msg, sizeof msg, "hosting on UDP port %d", net_port());
  note(msg);
  return true;
}

// A four-letter room code (through the relay) or HOST:PORT.
static bool is_code(const char *s) {
  if (strlen(s) != 4) return false;
  for (int i = 0; i < 4; i++)
    if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z'))) return false;
  return true;
}

bool start_join(const char *addr) {
  bool code = is_code(addr);
  if (code && !g_relay_str[0]) {
    note("a room code needs a relay: set relay= in mp.cfg (README)");
    return false;
  }
  if (code) {
    if (!net_open(bind_addr(), 0) || !net_relay_open(g_relay_str, addr)) {
      net_close();
      note("cannot reach the relay");
      return false;
    }
    memset(&g_host_addr, 0, sizeof g_host_addr); // the host is tag 0 in the room
    snprintf(g_host_str, sizeof g_host_str, "room %.4s", net_relay_code());
  } else {
    // looked up off the game's thread (a name can take seconds): see session_tick
    if (!net_lookup_start(addr)) {
      note("that is not an address (HOST:PORT, or a room code)");
      return false;
    }
    if (!net_open(bind_addr(), 0)) return false;
    snprintf(g_host_str, sizeof g_host_str, "%s", addr);
  }
  if (strcmp(g_last_join, addr)) {
    snprintf(g_last_join, sizeof g_last_join, "%s", addr);
    cfg_save();
  }
  g_mode = MODE_CLIENT;
  session_reset();
  memset(&g_host_addr, 0, sizeof g_host_addr); // nothing is sent until it is known
  g_host_looking = !code;
  g_joined_ms = now_ms();
  char msg[96];
  snprintf(msg, sizeof msg, "joining %s", g_host_str);
  note(msg);
  return true;
}

// ---------------------------------------------------------------- games nearby

Nearby g_nearby[NEARBY_MAX];
int g_nnearby;

// Host: say so to the local network once a second (through a relay: once it has the
// room's code, which is how players nearby join).
static void beacon_tick(int64_t now) {
  static int64_t s_next;
  if (g_mode != MODE_HOST || now < s_next) return;
  s_next = now + 1000;
  bool relay = net_relay_state() != NET_RELAY_OFF;
  if (relay && (net_relay_state() != NET_RELAY_READY || strlen(net_relay_code()) != 4)) return;
  if (relay && strlen(g_relay_str) >= sizeof((Beacon *)0)->relay) return; // cannot say where
  Beacon b;
  memset(&b, 0, sizeof b);
  b.magic = BEACON_MAGIC;
  b.version = PROTO_VERSION;
  b.players = 1;
  for (int i = 0; i < MP_MAX; i++) b.players += g_slot[i].used && !g_slot[i].local;
  b.phase = g_st.phase;
  b.id = g_me.id;
  snprintf(b.name, sizeof b.name, "%s", g_me.name);
  if (relay) {
    b.flags = BEACON_RELAY;
    memcpy(b.room, net_relay_code(), 4);
    snprintf(b.relay, sizeof b.relay, "%s", g_relay_str);
  }
  net_beacon(bind_addr(), &b, sizeof b);
}

// Not in a session, looking (the panel's Play tab): listen for hosts nearby, and
// forget those not heard for a while. Else no listening.
void nearby_tick(bool look) {
  static int64_t s_retry;
  int64_t now = now_ms();
  if (g_mode != MODE_OFF || !look) {
    net_find_close();
    g_nnearby = 0;
    return;
  }
  if (now >= s_retry && !net_find_listen(bind_addr())) s_retry = now + 5000;
  uint8_t buf[256];
  NetAddr from;
  int n;
  for (int k = 0; k < 32 && (n = net_find_recv(buf, sizeof buf, &from)) >= 0; k++) {
    Beacon b;
    if (!beacon_read(buf, n, &b) || b.id == g_me.id) continue;
    int i = 0;
    while (i < g_nnearby && g_nearby[i].b.id != b.id) i++;
    if (i == g_nnearby) {
      if (g_nnearby == NEARBY_MAX) continue;
      g_nnearby++;
      hmp_log("mp: a game nearby: %s's (%d players%s)", b.name, b.players, b.flags & BEACON_RELAY ? ", relay" : "");
    }
    g_nearby[i].b = b;
    g_nearby[i].from = from;
    g_nearby[i].seen = now;
  }
  for (int i = 0; i < g_nnearby;)
    if (now - g_nearby[i].seen > 3500) g_nearby[i] = g_nearby[--g_nnearby];
    else i++;
}

// Join game i of the list: by its room code through its relay, else at its address.
bool join_nearby(int i) {
  if (i < 0 || i >= g_nnearby || g_mode != MODE_OFF) return false;
  const Beacon *b = &g_nearby[i].b;
  if (b->version != PROTO_VERSION) {
    note(b->version > PROTO_VERSION ? "that game has a newer mod: update yours" : "that game has an older mod");
    return false;
  }
  char addr[64];
  if (b->flags & BEACON_RELAY) {
    if (strcmp(g_relay_str, b->relay)) { // their relay, to find their room
      snprintf(g_relay_str, sizeof g_relay_str, "%s", b->relay);
      cfg_save();
    }
    snprintf(addr, sizeof addr, "%.4s", b->room);
  } else {
    net_addr_str(&g_nearby[i].from, addr, sizeof addr);
  }
  return start_join(addr);
}

// Once a frame in a session: the host's address, once its lookup is done; the host's
// note to players nearby.
void session_tick(void) {
  beacon_tick(now_ms());
  if (!g_host_looking) return;
  int r = net_lookup_poll(&g_host_addr);
  if (r == NET_LOOKUP_WAITING) return;
  g_host_looking = false;
  if (r == NET_LOOKUP_FAILED) {
    leave_session("cannot find that address");
    g_off_panel = true;
  }
  else {
    char a[64];
    net_addr_str(&g_host_addr, a, sizeof a);
    hmp_log("mp: %s is at %s", g_host_str, a);
  }
}

// Client: the host was there and has said nothing for a while (Wi-Fi, a restart).
bool host_lost(void) { return g_mode == MODE_CLIENT && g_st_ms && now_ms() - g_st_ms > 8000; }

// Leave, and join the last game again (its code or address).
void rejoin(void) {
  char again[64];
  snprintf(again, sizeof again, "%s", g_last_join);
  leave_session(NULL);
  if (again[0]) start_join(again);
}

// Back to playing alone.
void leave_session(const char *why) {
  g_host_looking = false;
  if (g_mode == MODE_CLIENT) send_pk(&g_host_addr, PK_BYE, NULL, 0);
  net_close();
  g_mode = MODE_OFF;
  session_reset();
  g_me.trade_with = 0;
  g_me.trade_ok = 0;
  g_view_on = false;
  race_set_hidden(false);
  if (why) note(why);
}
