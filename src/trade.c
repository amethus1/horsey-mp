// Trading between players: the host's side of the handshake, offers, the trade box,
// what is in the trucks, loans (HMP_HOME/loans.dat) and the trade history
// (HMP_HOME/trades.txt).
#include "mp_internal.h"

// ---------------------------------------------------------------- trades (host)

// A trade's offers as both sides saw them: Accept sends this, so a change to either
// offer makes an earlier Accept count for nothing.
uint32_t trade_hash(const Trade *t) {
  uint32_t h = 2166136261u;
  const uint8_t *parts[3] = {(const uint8_t *)&t->id, (const uint8_t *)&t->oa, (const uint8_t *)&t->ob};
  const size_t len[3] = {sizeof t->id, sizeof t->oa, sizeof t->ob};
  for (int k = 0; k < 3; k++)
    for (size_t i = 0; i < len[k]; i++) h = (h ^ parts[k][i]) * 16777619u;
  return h ? h : 1;
}

// An offer cut down to what its giver has.
static Offer offer_checked(const Info *p) {
  Offer o = p->offer;
  if (o.cash < 0) o.cash = 0;
  if (p->money >= 0 && o.cash > p->money) o.cash = p->money;
  for (int i = 0; i < ITEMS; i++) {
    int have = p->items[i] > 0 ? p->items[i] : 0;
    if (o.item[i] < 0) o.item[i] = 0;
    if (o.item[i] > have) o.item[i] = (int16_t)have;
  }
  // animals: the giver's game checks they are still in the trailer when it is done
  for (int k = 0; k < OFFER_ANIMALS; k++)
    for (int j = 0; j < k; j++)
      if (o.animal[k] == o.animal[j]) o.animal[k] = 0;
  for (int k = 0; k < OFFER_ANIMALS; k++)
    if (!o.animal[k]) o.lend &= (uint8_t)~(1u << k);
  o.lend &= (1u << OFFER_ANIMALS) - 1;
  o.pad = 0;
  return o;
}

bool trading(uint32_t id) { // in a trade that is asked or open
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    if ((t->status == TR_ASKED || t->status == TR_OPEN) && (t->a == id || t->b == id)) return true;
  }
  return false;
}

void host_trades(int64_t now) {
  static uint32_t next_id;
  if (!next_id) next_id = (plat_random32() % 100000u) * 1000u + 1;
  State *s = &g_st;
  for (int i = 0; i < TRADES; i++) {
    Trade *t = &s->trade[i];
    if (t->status == TR_FREE) continue;
    if (t->status == TR_DONE || t->status == TR_OFF) {
      if (now > t->until) memset(t, 0, sizeof *t);
      continue;
    }
    const Info *A = player(t->a), *B = player(t->b);
    bool off = !A || !B || A->trade_with != t->b || A->trade_req != t->req;
    if (!off && t->status == TR_ASKED) {
      if (B->trade_no == t->a) off = true;
      else if (B->trade_with == t->a) t->status = TR_OPEN;
    } else if (!off && t->status == TR_OPEN && B->trade_with != t->a) {
      off = true;
    }
    if (off) {
      t->status = TR_OFF;
      t->until = now + 4000;
      hmp_log("mp: trade %u called off", t->id);
      continue;
    }
    if (t->status == TR_OPEN) {
      t->oa = offer_checked(A);
      t->ob = offer_checked(B);
      uint32_t h = trade_hash(t);
      if (A->trade_ok == h && B->trade_ok == h) {
        t->status = TR_DONE;
        t->until = now + 10000;
        int na = 0, nb = 0;
        for (int k = 0; k < OFFER_ANIMALS; k++) na += t->oa.animal[k] != 0, nb += t->ob.animal[k] != 0;
        hmp_log("mp: trade %u done: %.16s gives $%d, %d tools, %d animals; %.16s gives $%d, %d tools, %d animals",
                t->id, A->name, t->oa.cash, t->oa.item[0] + t->oa.item[1] + t->oa.item[2] + t->oa.item[3] + t->oa.item[4], na,
                B->name, t->ob.cash, t->ob.item[0] + t->ob.item[1] + t->ob.item[2] + t->ob.item[3] + t->ob.item[4], nb);
      }
    }
  }
  // new requests
  for (int i = 0; i < s->n; i++) {
    const Info *A = &s->p[i];
    if (!A->trade_with || A->trade_with == A->id || !player(A->trade_with)) continue;
    bool known = false;
    for (int k = 0; k < TRADES; k++) {
      const Trade *t = &s->trade[k];
      if (t->status == TR_FREE) continue;
      if (t->a == A->id && t->b == A->trade_with && t->req == A->trade_req) known = true;
      // they asked me: my trade_with is my answer to it (also while it is done or off,
      // until my game has seen that and cleared it), unless I asked anew since
      if (t->b == A->id && t->a == A->trade_with &&
          (t->status == TR_ASKED || t->status == TR_OPEN || A->trade_req == t->req_b))
        known = true;
    }
    if (known || trading(A->id) || trading(A->trade_with)) continue;
    for (int k = 0; k < TRADES; k++) {
      Trade *t = &s->trade[k];
      if (t->status != TR_FREE) continue;
      memset(t, 0, sizeof *t);
      t->id = next_id++;
      t->a = A->id;
      t->b = A->trade_with;
      t->req = A->trade_req;
      t->req_b = player(A->trade_with)->trade_req;
      t->status = TR_ASKED;
      hmp_log("mp: trade %u: %.16s asks %.16s", t->id, A->name, player(t->b)->name);
      break;
    }
  }
}

// ---------------------------------------------------------------- trades

static uint32_t g_trade_seen[16]; // trades already applied or noted (done or called off)
static int g_trade_seen_n;
float g_trade_x0, g_trade_y0, g_trade_x1, g_trade_y1; // the trade box, output px
static int64_t g_trade_note_ms;
static char g_trade_note[160];

static bool trade_seen(uint32_t id) {
  for (int i = 0; i < 16; i++)
    if (g_trade_seen[i] == id) return true;
  return false;
}

static void trade_mark(uint32_t id) { g_trade_seen[g_trade_seen_n++ % 16] = id; }

// My trade: asked, open, or just done or called off.
const Trade *my_trade(void) {
  const Trade *best = NULL;
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    if (t->status == TR_FREE || (t->a != g_me.id && t->b != g_me.id)) continue;
    if (t->status == TR_ASKED || t->status == TR_OPEN) return t;
    if (!best) best = t;
  }
  return best;
}

void trade_start(uint32_t with) {
  if (with == g_me.id || !player(with)) return;
  g_me.trade_with = with;
  g_me.trade_req++;
  g_me.trade_no = 0;
  g_me.trade_ok = 0;
  memset(&g_me.offer, 0, sizeof g_me.offer);
  hmp_log("mp: asking %.16s to trade", player(with)->name);
}

void trade_stop(void) {
  g_me.trade_with = 0;
  g_me.trade_ok = 0;
  memset(&g_me.offer, 0, sizeof g_me.offer);
}

void trade_say(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_trade_note, sizeof g_trade_note, fmt, ap);
  va_end(ap);
  g_trade_note_ms = now_ms();
  hmp_log("mp: %s", g_trade_note);
}

// ---- what is in the trucks

// My trailer (read every quarter second), and the trailers of the others, which they
// send while they trade (PK_CARGO).
CargoAnimal g_my_cargo[CARGO_MAX];
int g_my_ncargo;
typedef struct {
  uint32_t id;
  int n;
  CargoAnimal a[CARGO_MAX];
} PlayerCargo;
static PlayerCargo g_cargo[MP_MAX];

static const CargoAnimal *cargo_of(uint32_t who, uint32_t key) {
  if (!key) return NULL;
  if (who == g_me.id) {
    for (int i = 0; i < g_my_ncargo; i++)
      if (g_my_cargo[i].key == key) return &g_my_cargo[i];
    return NULL;
  }
  for (int k = 0; k < MP_MAX; k++)
    if (g_cargo[k].id == who)
      for (int i = 0; i < g_cargo[k].n; i++)
        if (g_cargo[k].a[i].key == key) return &g_cargo[k].a[i];
  return NULL;
}

void on_cargo(uint32_t from, const uint8_t *body, int len) {
  if (len < 4 || body[0] > CARGO_MAX || len != 4 + body[0] * (int)sizeof(CargoAnimal)) return;
  PlayerCargo *pc = NULL;
  for (int k = 0; k < MP_MAX && !pc; k++)
    if (g_cargo[k].id == from) pc = &g_cargo[k];
  for (int k = 0; k < MP_MAX && !pc; k++)
    if (!g_cargo[k].id || !player(g_cargo[k].id)) pc = &g_cargo[k];
  if (!pc) return;
  pc->id = from;
  pc->n = body[0];
  memcpy(pc->a, body + 4, (size_t)pc->n * sizeof(CargoAnimal));
  for (int i = 0; i < pc->n; i++) {
    pc->a[i].name[sizeof pc->a[i].name - 1] = 0;
    pc->a[i].kind[sizeof pc->a[i].kind - 1] = 0;
  }
}

static bool in_trade(void) {
  const Trade *t = my_trade();
  return g_me.trade_with || (t && (t->status == TR_ASKED || t->status == TR_OPEN));
}

// Every quarter second: what is in my trailer, sent to the others while I trade.
void cargo_tick(void) {
  if (g_frame_n % 15) return;
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
  for (int k = 0; k < OFFER_ANIMALS; k++) // an animal I offered has left the trailer
    if (g_me.offer.animal[k] && !cargo_of(g_me.id, g_me.offer.animal[k])) g_me.offer.animal[k] = 0;
  if (!in_trade()) return;
  uint8_t buf[4 + sizeof g_my_cargo] = {(uint8_t)g_my_ncargo};
  memcpy(buf + 4, g_my_cargo, (size_t)g_my_ncargo * sizeof(CargoAnimal));
  send_all(PK_CARGO, buf, 4 + (size_t)g_my_ncargo * sizeof(CargoAnimal));
}

// ---- loans: an animal lent, not given (a stud for breeding, say). The lender keeps a
// copy of it as it left. The borrower can give it back (Records box) or the lender ask
// for it; when the borrower is not around, the lender can take the copy back instead.
// Both sides keep their loans in HMP_HOME/loans.dat. Players go by name (their ids
// change every session). A returned animal travels as a parcel with idx | 0x80.
Loan g_loan[LOAN_MAX];

static void loans_path(char *out, size_t n) { snprintf(out, n, "%s/loans.dat", hmp_home()); }

void loans_save(void) {
  char path[1024], tmp[1040];
  loans_path(path, sizeof path);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return;
  uint32_t magic = 0x314e4c48u, n = LOAN_MAX, sz = sizeof(Loan); // "HLN1"
  fwrite(&magic, 4, 1, f);
  fwrite(&n, 4, 1, f);
  fwrite(&sz, 4, 1, f);
  fwrite(g_loan, sizeof g_loan, 1, f);
  if (fclose(f) == 0) plat_replace(tmp, path);
}

void loans_load(void) {
  char path[1024];
  loans_path(path, sizeof path);
  FILE *f = fopen(path, "rb");
  if (!f) return;
  uint32_t magic = 0, n = 0, sz = 0;
  if (fread(&magic, 4, 1, f) == 1 && fread(&n, 4, 1, f) == 1 && fread(&sz, 4, 1, f) == 1 &&
      magic == 0x314e4c48u && n == LOAN_MAX && sz == sizeof(Loan) && fread(g_loan, sizeof g_loan, 1, f) == 1) {
    for (int i = 0; i < LOAN_MAX; i++) g_loan[i].sending = false;
  } else {
    memset(g_loan, 0, sizeof g_loan);
  }
  fclose(f);
}

static Loan *loan_new(void) {
  for (int i = 0; i < LOAN_MAX; i++)
    if (!g_loan[i].used) {
      memset(&g_loan[i], 0, sizeof g_loan[i]);
      g_loan[i].used = true;
      g_loan[i].since = (int64_t)time(NULL);
      return &g_loan[i];
    }
  return NULL;
}

Loan *loan_find(bool mine, const char *other, uint32_t trade, int idx) {
  for (int i = 0; i < LOAN_MAX; i++) {
    Loan *l = &g_loan[i];
    if (l->used && l->mine == mine && l->trade == trade && l->idx == idx && (!other || !strcmp(l->other, other)))
      return l;
  }
  return NULL;
}

const Info *player_named(const char *name) {
  for (int i = 0; i < g_st.n; i++)
    if (!strcmp(g_st.p[i].name, name) && g_st.p[i].id != g_me.id) return &g_st.p[i];
  return NULL;
}

// Borrower: send it back (it must be in my trailer).
void loan_give_back(Loan *l) {
  const Info *o = player_named(l->other);
  if (!o) {
    trade_say("%s is not here: %s goes back when they are", l->other, l->name);
    return;
  }
  CargoAnimal c[CARGO_MAX];
  int n = cargo_list(c, CARGO_MAX), k = -1;
  for (int i = 0; i < n && k < 0; i++)
    if (!strcmp(c[i].name, l->name)) k = i;
  if (k < 0) {
    trade_say("Put %s in your truck's trailer to give it back to %s", l->name, l->other);
    return;
  }
  Parcel *p = NULL;
  for (int j = 0; j < OUT_MAX && !p; j++)
    if (!g_out[j].used) p = &g_out[j];
  int len = p ? cargo_pack(c[k].key, p->data, PARCEL_CAP) : -1;
  uint32_t dna = p ? cargo_dna(c[k].key) : 0;
  if (len <= 0 || !cargo_remove(c[k].key)) {
    trade_say("%s could not be packed to go back", l->name);
    return;
  }
  p->used = true;
  p->dna = dna;
  p->to = o->id;
  p->trade = l->trade;
  p->idx = (uint8_t)(l->idx | RETURN_BIT);
  p->len = len;
  snprintf(p->name, sizeof p->name, "%s", l->name);
  p->first_ms = now_ms();
  parcel_send(p);
  l->sending = true;
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
  trade_say("Giving %s back to %s...", l->name, l->other);
}

// Lender: ask for it back, or (borrower gone) take my copy back.
void loan_call_back(Loan *l) {
  const Info *o = player_named(l->other);
  if (o) {
    uint8_t b[5]; // the trade and which of its animals (sent until they have it)
    memcpy(b, &l->trade, 4);
    b[4] = l->idx;
    send_sure(o->id, PK_LOAN, b, sizeof b);
    trade_say("Asked %s to give %s back", l->other, l->name);
    return;
  }
  char nm[16];
  if (!cargo_unpack(l->data, l->len, nm)) {
    trade_say("%s could not be made again in your game", l->name);
    return;
  }
  trade_say("%s is back in your trailer (%s keeps theirs: they are not here to give it back)", nm, l->other);
  l->used = false;
  loans_save();
  g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
}

void on_loan_call(const Hdr *h, const uint8_t *body, int len) {
  if (len != 5) return;
  uint32_t trade;
  memcpy(&trade, body, 4);
  const Info *o = player(h->from);
  Loan *l = o ? loan_find(false, o->name, trade, body[4]) : NULL;
  if (!l || l->sending) return;
  trade_say("%s asks for %s back", o->name, l->name);
  loan_give_back(l);
}

// ---- offers

static const char *k_item_label[ITEMS] = {"Lassos", "Shovels", "Shots", "Fences", "Balloon"};

// "$60, 3 lassos and Jackie", "nothing"
static void offer_text(char *out, size_t n, const Offer *o, uint32_t giver) {
  const char *part[2 + ITEMS + OFFER_ANIMALS];
  char buf[2 + ITEMS + OFFER_ANIMALS][40];
  int np = 0;
  if (o->cash) snprintf(buf[np], sizeof buf[np], "$%d", o->cash), np++;
  for (int i = 0; i < ITEMS; i++)
    if (o->item[i]) snprintf(buf[np], sizeof buf[np], "%d %s", o->item[i], cargo_item_name(i, o->item[i])), np++;
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!o->animal[k]) continue;
    const CargoAnimal *c = cargo_of(giver, o->animal[k]);
    snprintf(buf[np], sizeof buf[np], "%s%s", c ? c->name : "an animal", o->lend & (1u << k) ? " (lent)" : "");
    np++;
  }
  for (int i = 0; i < np; i++) part[i] = buf[i];
  out[0] = 0;
  if (!np) snprintf(out, n, "nothing");
  for (int i = 0; i < np; i++)
    snprintf(out + strlen(out), n - strlen(out), "%s%s", i == 0 ? "" : i == np - 1 ? " and " : ", ", part[i]);
}

// Trade history: every trade I made, in HMP_HOME/trades.txt (one line each); the
// last few are shown in the Records box.
char g_hist[HIST_N][200];
int g_nhist;

static void hist_path(char *out, size_t n) { snprintf(out, n, "%s/trades.txt", hmp_home()); }

static void hist_keep(const char *line) {
  if (g_nhist == HIST_N) {
    memmove(g_hist[0], g_hist[1], sizeof g_hist[0] * (HIST_N - 1));
    g_nhist--;
  }
  snprintf(g_hist[g_nhist++], sizeof g_hist[0], "%s", line);
}

void hist_load(void) {
  char path[1024], line[256];
  hist_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    if (line[0]) hist_keep(line);
  }
  fclose(f);
}

static void hist_add(const char *with, const char *gave, const char *got) {
  char when[32], line[256];
  time_t now = time(NULL);
  strftime(when, sizeof when, "%Y-%m-%d %H:%M", localtime(&now));
  snprintf(line, sizeof line, "%s  %.16s: gave %s, got %s", when, with, gave, got);
  hist_keep(line);
  char path[1024];
  hist_path(path, sizeof path);
  FILE *f = fopen(path, "a");
  if (f) {
    fprintf(f, "%s\n", line);
    fclose(f);
  }
}

// Each frame: apply a trade the host has marked done, once.
void trade_update(void) {
  static uint32_t s_asked; // the last request to me that chimed
  const Trade *rq = my_trade();
  if (rq && rq->status == TR_ASKED && rq->b == g_me.id && rq->id != s_asked) {
    s_asked = rq->id;
    sound_chime(CHIME_TRADE);
  }
  for (int i = 0; i < TRADES; i++) {
    const Trade *t = &g_st.trade[i];
    bool mine_a = t->a == g_me.id, mine_b = t->b == g_me.id;
    if (!(mine_a || mine_b) || trade_seen(t->id)) continue;
    uint32_t other_id = mine_a ? t->b : t->a;
    const Info *other = player(other_id);
    const char *on = other ? other->name : "them";
    if (t->status == TR_DONE) {
      trade_mark(t->id);
      Offer give = mine_a ? t->oa : t->ob, get = mine_a ? t->ob : t->oa;
      char g1[160], g2[160];
      offer_text(g1, sizeof g1, &give, g_me.id); // names first: mine leave the trailer
      offer_text(g2, sizeof g2, &get, other_id);
      int m = money_get();
      bool ok = true;
      if (give.cash || get.cash) ok &= m >= 0 && money_set(m - give.cash + get.cash < 0 ? 0 : m - give.cash + get.cash);
      for (int k = 0; k < ITEMS; k++)
        if (give.item[k] || get.item[k]) ok &= cargo_item_add(k, get.item[k] - give.item[k]);
      g_expect[g_expect_n++ % 8].trade = t->id; // their animals may come now
      g_expect[(g_expect_n - 1) % 8].from = other_id;
      int missing = 0;
      for (int k = 0; k < OFFER_ANIMALS; k++) {
        if (!give.animal[k]) continue;
        Parcel *p = NULL;
        for (int j = 0; j < OUT_MAX && !p; j++)
          if (!g_out[j].used) p = &g_out[j];
        const CargoAnimal *c = cargo_of(g_me.id, give.animal[k]);
        int len = p ? cargo_pack(give.animal[k], p->data, PARCEL_CAP) : -1;
        uint32_t dna = p ? cargo_dna(give.animal[k]) : 0;
        if (len <= 0 || !c || !cargo_remove(give.animal[k])) {
          missing++;
          continue;
        }
        p->used = true;
        p->dna = dna;
        p->to = other_id;
        p->trade = t->id;
        p->idx = (uint8_t)k;
        p->len = len;
        snprintf(p->name, sizeof p->name, "%s", c->name);
        p->first_ms = now_ms();
        if (give.lend & (1u << k)) { // lent: keep a copy, to take back if need be
          Loan *l = loan_new();
          if (l) {
            l->mine = true;
            snprintf(l->other, sizeof l->other, "%s", on);
            snprintf(l->name, sizeof l->name, "%s", c->name);
            l->trade = t->id;
            l->idx = (uint8_t)k;
            l->len = len;
            memcpy(l->data, p->data, (size_t)len);
          }
        }
        parcel_send(p);
      }
      for (int k = 0; k < OFFER_ANIMALS; k++) { // borrowed: theirs to have back
        if (!get.animal[k] || !(get.lend & (1u << k))) continue;
        const CargoAnimal *c = cargo_of(other_id, get.animal[k]);
        Loan *l = loan_new();
        if (!l) continue;
        l->mine = false;
        snprintf(l->other, sizeof l->other, "%s", on);
        snprintf(l->name, sizeof l->name, "%s", c ? c->name : "?");
        l->trade = t->id;
        l->idx = (uint8_t)k;
      }
      loans_save();
      bool animals_in = false;
      for (int k = 0; k < OFFER_ANIMALS; k++) animals_in |= get.animal[k] != 0;
      hist_add(on, g1, g2);
      trade_say("Traded with %.16s: gave %s, got %s%s%s", on, g1, g2,
                animals_in ? " (animals on their way)" : "",
                !ok ? " (could not change your game!)" : missing ? " (an animal was no longer in your trailer)" : "");
      g_my_ncargo = cargo_list(g_my_cargo, CARGO_MAX);
      trade_stop();
    } else if (t->status == TR_OFF) {
      trade_mark(t->id);
      if (g_me.trade_with == other_id && (!mine_a || g_me.trade_req == t->req)) {
        trade_say("The trade with %.16s is off", on);
        trade_stop();
      }
      if (g_me.trade_no == other_id) g_me.trade_no = 0;
    }
  }
}

static void offer_row(float x, float y, const char *what, int have, bool mine, int *v, int step, int big) {
  ui_text_fit(x, y + 3, 8, C_INK, 50, "%s", what);
  if (!mine) {
    ui_text(x + 70, y + 3, 8, *v ? C_INK : C_DIM, what[0] == 'C' ? "$%d" : "%d", *v);
    return;
  }
  if (ui_button(x + 52, y, 16, 14, "-", false, *v > 0)) *v = *v - step < 0 ? 0 : *v - step;
  ui_text(x + 72, y + 3, 8, C_INK, what[0] == 'C' ? "$%d" : "%d", *v);
  if (ui_button(x + 112, y, 16, 14, "+", false, *v + step <= have)) *v += step;
  if (big && ui_button(x + 130, y, 30, 14, "+100", false, *v + big <= have)) *v += big;
  if (big && ui_button(x + 162, y, 20, 14, "0", false, *v > 0)) *v = 0;
  if (!big) ui_text(x + 134, y + 3, 8, C_DIM, "of %d", have);
  if (*v > have && have >= 0) *v = have;
}

#define C_TEAL rgb(18, 150, 140)  // lent
#define C_AMBER rgb(222, 132, 20) // given

// A two-way switch half: filled in its colour when on.
static bool toggle(float x, float y, float w, float h, const char *label, bool on, Rgba col) {
  bool hov = ui_hover(x, y, w, h);
  ui_rect(x, y, w, h, on ? col : hov ? rgb(255, 246, 196) : rgb(255, 255, 255));
  ui_frame(x, y, w, h, 1, on ? col : rgb(168, 165, 158));
  float tw = ui_text_w(8, label);
  ui_text(x + (w - tw) / 2, y + (h - 8) / 2, 8, on ? rgb(255, 255, 255) : C_DIM, "%s", label);
  return ui_area(x, y, w, h);
}

// My offer: cash, the tools I have, and animals from my trailer. Returns the y below.
static float my_offer_rows(float x, float y, Offer *my) {
  int cash = my->cash;
  offer_row(x, y, "Cash", g_me.money, true, &cash, 10, 100);
  my->cash = cash;
  y += 17;
  for (int i = 0; i < ITEMS; i++) {
    int have = g_me.items[i] > 0 ? g_me.items[i] : 0, v = my->item[i];
    if (!have && !v) continue;
    offer_row(x, y, k_item_label[i], have, true, &v, 1, 0);
    my->item[i] = (int16_t)v;
    y += 17;
  }
  y += 2;
  ui_text(x, y, 8, rgb(150, 145, 135), g_my_ncargo ? "FROM YOUR TRAILER" : "Your trailer is empty");
  y += 11;
  int picked = 0;
  for (int k = 0; k < OFFER_ANIMALS; k++) picked += my->animal[k] != 0;
  for (int i = 0; i < g_my_ncargo; i++) {
    const CargoAnimal *c = &g_my_cargo[i];
    int slot = -1;
    for (int k = 0; k < OFFER_ANIMALS; k++)
      if (my->animal[k] == c->key) slot = k;
    // two to a row; three (narrower) for a full trailer, so the box fits the window
    int cols = g_my_ncargo > 6 ? 3 : 2;
    float cwid = cols == 3 ? 60 : 88;
    float bx = x + (float)(i % cols) * (cwid + 4), by = y + (float)(i / cols) * 16;
    if (ui_button(bx, by, cwid, 14, c->name, slot >= 0, slot >= 0 || picked < OFFER_ANIMALS)) {
      if (slot >= 0) {
        my->animal[slot] = 0;
      } else {
        for (int k = 0; k < OFFER_ANIMALS; k++)
          if (!my->animal[k]) {
            my->animal[k] = c->key;
            break;
          }
      }
    }
    if (ui_hover(bx, by, cwid, 14)) {
      char gl[160];
      genes_line(c->genes, gl, sizeof gl);
      ui_tooltip("%s: %s, %d of %d days.%s%s%s Click to %s.", c->name, c->kind[0] ? c->kind : "animal", c->age,
                 c->max_age, gl[0] ? " Genes: " : "", gl, gl[0] ? "." : "", slot >= 0 ? "take it back" : "offer it");
    }
  }
  int cols = g_my_ncargo > 6 ? 3 : 2;
  y += (float)((g_my_ncargo + cols - 1) / cols) * 16;
  // each animal picked: given (the default) or only lent
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!my->animal[k]) continue;
    const CargoAnimal *c = cargo_of(g_me.id, my->animal[k]);
    bool lend = my->lend & (1u << k);
    ui_text_fit(x, y + 3, 8, C_INK, 86, "%s", c ? c->name : "?");
    if (toggle(x + 92, y, 42, 13, "GIVE", !lend, C_AMBER)) my->lend &= (uint8_t)~(1u << k);
    if (toggle(x + 136, y, 42, 13, "LEND", lend, C_TEAL)) my->lend |= (uint8_t)(1u << k);
    if (ui_hover(x + 92, y, 42, 13)) ui_tooltip("Give: it is theirs for good.");
    if (ui_hover(x + 136, y, 42, 13)) ui_tooltip("Lend: it comes back when they give it back or you ask for it.");
    y += 15;
  }
  return y;
}

// What they give, as text. Returns the y below.
static float their_offer_rows(float x, float y, float w, const Offer *o, uint32_t them) {
  ui_text(x, y + 3, 8, o->cash ? C_INK : C_DIM, "Cash");
  ui_text(x + 70, y + 3, 8, o->cash ? C_INK : C_DIM, "$%d", o->cash);
  y += 17;
  bool any = false;
  for (int i = 0; i < ITEMS; i++) {
    if (!o->item[i]) continue;
    ui_text_fit(x, y + 3, 8, C_INK, 66, "%s", k_item_label[i]);
    ui_text(x + 70, y + 3, 8, C_INK, "%d", o->item[i]);
    y += 14;
    any = true;
  }
  for (int k = 0; k < OFFER_ANIMALS; k++) {
    if (!o->animal[k]) continue;
    const CargoAnimal *c = cargo_of(them, o->animal[k]);
    bool lent = o->lend & (1u << k);
    if (c) {
      ui_text_fit(x, y + 3, 8, C_BLUE, w, "%s", c->name);
      y += 12;
      float pw = ui_pill(x, y + 3, lent ? C_TEAL : C_AMBER, rgb(255, 255, 255), "%s", lent ? "LENT TO YOU" : "GIVEN");
      ui_text_fit(x + pw + 4, y + 3, 8, C_DIM, w - pw - 4, "%s, %d of %d days", c->kind[0] ? c->kind : "animal", c->age, c->max_age);
      char gl[160];
      genes_line(c->genes, gl, sizeof gl);
      if (gl[0]) { // its genes, so the deal can be judged
        y += 12;
        ui_text_fit(x, y + 3, 8, C_INK, w, "%s", gl);
        if (ui_hover(x, y + 1, w, 11)) ui_tooltip("Its genes, as the game reads them: %s.", gl);
      }
    } else {
      ui_text(x, y + 3, 8, C_BLUE, "an animal");
    }
    y += 15;
    any = true;
  }
  if (!any) {
    ui_text(x, y + 3, 8, C_DIM, "nothing else yet");
    y += 14;
  }
  return y;
}

// Escape: the trade box goes (a request is turned down, a trade called off, a note put
// away). False when there was none.
bool trade_escape(void) {
  const Trade *t = my_trade();
  bool open = t && t->status != TR_DONE && t->status != TR_OFF;
  if (open && t->status == TR_ASKED && t->b == g_me.id && !g_me.trade_with) {
    g_me.trade_no = t->a;
    return true;
  }
  if (g_me.trade_with || open) {
    trade_stop();
    return true;
  }
  if (g_trade_note[0] && now_ms() - g_trade_note_ms < 8000) {
    g_trade_note[0] = 0;
    return true;
  }
  return false;
}

// What is in the trade box, from (x0, y0). Returns its bottom.
static float trade_body(const Trade *t, float x0, float y0, float bw) {
  float pad = 10, x = x0 + pad, y = y0, iw = bw - 2 * pad;
  bool a = t && t->a == g_me.id;
  const Info *o = t ? player(a ? t->b : t->a) : player(g_me.trade_with);
  const char *on = o ? o->name : "?";
  Rgba white = rgb(255, 255, 255);
  if (!t || t->status == TR_DONE || t->status == TR_OFF) {
    if (g_me.trade_with && !t) { // asked, the host has not seen it yet
      ui_text_shadow(x, y + 5, 10, white, "TRADE");
      y += 26;
      ui_text_fit(x, y, 10, C_INK, iw, "Asking %.16s to trade...", on);
      y += 18;
      if (ui_button_style(x, y, 64, 15, "Cancel", BTN_DANGER, false, true)) trade_stop();
      y += 20;
    } else {
      ui_text_shadow(x, y + 5, 10, white, "TRADE");
      y += 26;
      // the note can be long: two lines
      char l1[80], l2[96];
      snprintf(l1, sizeof l1, "%s", g_trade_note);
      l2[0] = 0;
      if (strlen(g_trade_note) > 70) {
        int cut = 70;
        while (cut > 30 && g_trade_note[cut] != ' ') cut--;
        snprintf(l1, sizeof l1, "%.*s", cut, g_trade_note);
        snprintf(l2, sizeof l2, "%s", g_trade_note + cut + 1);
      }
      ui_text_fit(x, y, 8, C_INK, iw, "%s", l1);
      y += 12;
      if (l2[0]) ui_text_fit(x, y, 8, C_INK, iw, "%s", l2), y += 12;
      y += 3;
      if (ui_button_style(x, y, 44, 15, "OK", BTN_PRIMARY, false, true)) g_trade_note[0] = 0;
      y += 20;
    }
  } else if (t->status == TR_ASKED && a) {
    ui_text_shadow(x, y + 5, 10, white, "TRADE");
    y += 26;
    ui_text_fit(x, y, 10, C_INK, iw, "Asking %.16s to trade...", on);
    y += 16;
    ui_text(x, y, 8, C_DIM, "Waiting for them to answer.");
    y += 14;
    if (ui_button_style(x, y, 64, 15, "Cancel", BTN_DANGER, false, true)) trade_stop();
    y += 20;
  } else if (t->status == TR_ASKED) {
    ui_text_shadow(x, y + 5, 10, white, "TRADE");
    y += 26;
    ui_text_fit(x, y, 10, C_INK, iw, "%.16s wants to trade with you", on);
    y += 18;
    if (ui_button_style(x, y, 64, 15, "Trade", BTN_PRIMARY, false, true)) {
      g_me.trade_with = t->a;
      g_me.trade_ok = 0;
      memset(&g_me.offer, 0, sizeof g_me.offer);
    }
    if (ui_button(x + 70, y, 76, 15, "No thanks", false, true)) g_me.trade_no = t->a;
    y += 20;
  } else { // open: the two offers, side by side
    ui_text_shadow(x, y + 5, 10, white, "TRADE WITH %.16s", on);
    if (ui_hover(x0, y0, bw, 18)) ui_tooltip("Esc or Cancel calls the trade off.");
    y += 26;
    float cx = x + 196, cw = iw - 196;
    ui_text(x, y, 8, C_AMBER, "YOU GIVE");
    ui_text_fit(cx, y, 8, C_TEAL, cw, "%.16s GIVES", on);
    y += 13;
    float top = y;
    const Offer *mine_seen = a ? &t->oa : &t->ob, *theirs = a ? &t->ob : &t->oa;
    Offer my = g_me.offer;
    float ly = my_offer_rows(x, y, &my);
    float ry = their_offer_rows(cx, y, cw, theirs, a ? t->b : t->a);
    y = ly > ry ? ly : ry;
    ui_rect(x + 188, top - 12, 1, y - top + 12, rgb(214, 208, 192)); // between the two
    ui_text(x, y + 1, 8, C_DIM, "You have $%d", g_me.money);
    y += 13;
    if (!ui_dry() && memcmp(&my, &g_me.offer, sizeof my)) g_me.offer = my;
    bool synced = !memcmp(mine_seen, &g_me.offer, sizeof g_me.offer);
    uint32_t h = trade_hash(t);
    bool i_ok = g_me.trade_ok == h, they_ok = o && o->trade_ok == h;
    y = separator(x, y, iw);
    ui_text(x, y, 8, i_ok ? C_GREEN : C_DIM, i_ok ? "You accepted" : "You have not accepted");
    ui_text_fit(cx, y, 8, they_ok ? C_GREEN : C_DIM, cw, they_ok ? "%.16s accepted" : "%.16s has not accepted", on);
    y += 14;
    if (ui_button_style(x, y, 80, 16, i_ok ? "Accepted" : "Accept", BTN_PRIMARY, i_ok, synced))
      g_me.trade_ok = i_ok ? 0 : h;
    if (ui_button_style(x + 86, y, 64, 16, "Cancel", BTN_DANGER, false, true)) trade_stop();
    ui_text_fit(x + 158, y + 4, 8, C_DIM, iw - 158, "%s", !synced ? "sending your offer..." : they_ok && !i_ok ? "Accept to trade" : "");
    y += 21;
    ui_text_fit(x, y, 8, rgb(150, 145, 135), iw, "Any change to the offers undoes both accepts.");
    y += 11;
  }
  return y + 2;
}

// The trade box in the middle of the screen: a request, the two offers, Accept.
void draw_trade(SDL_Renderer *r, bool click) {
  g_trade_x0 = g_trade_y0 = g_trade_x1 = g_trade_y1 = 0;
  const Trade *t = my_trade();
  bool noting = g_trade_note[0] && now_ms() - g_trade_note_ms < 8000;
  if (!t && !noting && !g_me.trade_with) return;
  ui_mouse(g_mouse_x, g_mouse_y);
  ui_begin(r, g_out_w, g_out_h, click, g_click_x, g_click_y);
  float W = ui_width(), H = ui_height(), bw = 400, x0 = (W - bw) / 2, y0 = 30;
  // clear of the panel, when it is open and there is room beside it
  if (g_panel_frame + 2 >= g_frame_n && x0 < g_panel_right + 6) {
    float right = W - bw - 6;
    x0 = g_panel_right + 6 < right ? g_panel_right + 6 : right > x0 ? right : x0;
  }
  ui_set_dry(true);
  float h = trade_body(t, x0, y0, bw) - y0;
  ui_set_dry(false);
  if (y0 + h > H - 6) y0 = H - 6 - h > 4 ? H - 6 - h : 4; // a tall one: up, to fit
  ui_box(x0, y0, bw, h, rgb(255, 175, 64), 18); // the game's menu orange
  trade_body(t, x0, y0, bw);
  ui_area(x0, y0, bw, h);
  g_trade_x0 = x0 * ui_scale();
  g_trade_y0 = y0 * ui_scale();
  g_trade_x1 = (x0 + bw) * ui_scale();
  g_trade_y1 = (y0 + h) * ui_scale();
  ui_end();
}
