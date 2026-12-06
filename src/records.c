// The record book (HMP_HOME/records.txt), stakes and odds, and how the pool is split.
#include "mp_internal.h"

uint32_t g_pay_id[MP_MAX];
int32_t g_pay_amt[MP_MAX];
int g_npay;

// The pool of the race just over, and who gets what (host). Returns the pool.
int64_t pool_split(uint32_t winner, int win_horse) {
  State *s = &g_st;
  // the pool: stakes taken for this race on a racer in it
  int64_t pool = 0, on_winner = 0;
  for (int i = 0; i < MP_MAX; i++) {
    const Info *p = &g_slot[i].info;
    if (!g_slot[i].used || p->bet_race != s->race_id || p->bet <= 0 ||
        lane_of(p->bet_on, p->bet_horse) < 0)
      continue;
    pool += p->bet;
    if (p->bet_on == winner && p->bet_horse == win_horse) on_winner += p->bet;
  }
  // Backers of the winner share the pool by their stakes; losing bets are lost. With
  // nobody on the winner, the pool goes to the winning horse's owner.
  g_npay = 0;
  int64_t frac[MP_MAX]; // what rounding down left of each share
  for (int i = 0; i < MP_MAX && on_winner > 0; i++) {
    const Info *p = &g_slot[i].info;
    if (!g_slot[i].used || p->bet_race != s->race_id || p->bet <= 0 ||
        p->bet_on != winner || p->bet_horse != win_horse)
      continue;
    g_pay_id[g_npay] = p->id;
    g_pay_amt[g_npay] = (int32_t)(pool * p->bet / on_winner);
    frac[g_npay] = pool * p->bet % on_winner;
    g_npay++;
  }
  // the dollars rounding leaves over go, one each, to the largest fractions (ties:
  // the earlier backer), so the whole pool is paid out
  if (on_winner > 0) {
    int64_t paid = 0;
    for (int k = 0; k < g_npay; k++) paid += g_pay_amt[k];
    for (int64_t left = pool - paid; left > 0 && g_npay > 0; left--) {
      int best = 0;
      for (int k = 1; k < g_npay; k++)
        if (frac[k] > frac[best]) best = k;
      g_pay_amt[best]++;
      frac[best] = -1;
    }
  }
  s->pool_to_owner = 0;
  if (on_winner == 0 && pool > 0 && winner && slot_by_id(winner)) {
    g_pay_id[g_npay] = winner;
    g_pay_amt[g_npay] = (int32_t)pool;
    g_npay++;
    s->pool_to_owner = 1;
  }
  return pool;
}

int stake_on(uint32_t racer, int h, bool locked_only) {
  int sum = 0;
  for (int i = 0; i < g_st.n; i++) {
    const Info *p = &g_st.p[i];
    if (p->bet_on != racer || p->bet_horse != h || p->bet <= 0) continue;
    if (locked_only && p->bet_race != g_st.race_id) continue;
    sum += p->bet;
  }
  return sum;
}

// Each lane's stake, kept from the race: the bets are settled (cleared) once the
// results are in. Updated every frame while a race runs.
int g_lane_stake[RACE_LANES];
uint32_t g_lane_stake_race;
void keep_lane_stakes(void) {
  if (g_st.phase != PH_RACING) return;
  g_lane_stake_race = g_st.race_id;
  int k = 0; // in the order entries() lists them: the lanes that hold a horse
  for (int i = 0; i < RACE_LANES; i++)
    if (g_st.lane_id[i]) g_lane_stake[k++] = stake_on(g_st.lane_id[i], g_st.lane_horse[i], true);
}

int pool_now(bool locked_only) {
  int sum = 0;
  for (int i = 0; i < g_st.n; i++) {
    const Info *p = &g_st.p[i];
    if (!p->bet_on || p->bet <= 0 || (locked_only && p->bet_race != g_st.race_id)) continue;
    sum += p->bet;
  }
  return sum;
}

// The record book: every horse that raced while I watched, and every player's bets.
// Each player keeps their own book from the results they see, in HMP_HOME/records.txt,
// so it lasts from one session to the next. Horses go by owner and horse name (player
// ids change with each session).
Rec g_rec[REC_MAX];
int g_nrec;
Bettor g_bettor[BETTOR_MAX];
int g_nbettor;
static uint32_t g_rec_race;

static void records_path(char *out, size_t n) { snprintf(out, n, "%s/records.txt", hmp_home()); }

static void rec_key(uint32_t id, int h, char owner[NAME_LEN], char name[16]) {
  const Info *p = player(id);
  snprintf(owner, NAME_LEN, "%s", p ? p->name : "?");
  if (p && h >= 0 && h < MY_MAX_HORSES && p->hname[h][0]) snprintf(name, 16, "%s", p->hname[h]);
  else snprintf(name, 16, "Horse %d", h + 1);
}

static Rec *rec_find(const char *owner, const char *name, bool create) {
  for (int i = 0; i < g_nrec; i++)
    if (!strcmp(g_rec[i].owner, owner) && !strcmp(g_rec[i].name, name)) return &g_rec[i];
  if (!create) return NULL;
  if (g_nrec >= REC_MAX) { // full: the horse with the fewest races makes room
    int k = 0;
    for (int i = 1; i < g_nrec; i++)
      if (g_rec[i].races < g_rec[k].races) k = i;
    g_rec[k] = g_rec[--g_nrec];
  }
  Rec *r = &g_rec[g_nrec++];
  memset(r, 0, sizeof *r);
  snprintf(r->owner, sizeof r->owner, "%s", owner);
  snprintf(r->name, sizeof r->name, "%s", name);
  r->best = -1;
  return r;
}

Rec *rec_for(uint32_t id, int h, bool create) {
  char owner[NAME_LEN], name[16];
  rec_key(id, h, owner, name);
  return rec_find(owner, name, create);
}

static Bettor *bettor_find(const char *name, bool create) {
  for (int i = 0; i < g_nbettor; i++)
    if (!strcmp(g_bettor[i].name, name)) return &g_bettor[i];
  if (!create || g_nbettor >= BETTOR_MAX) return NULL;
  Bettor *b = &g_bettor[g_nbettor++];
  memset(b, 0, sizeof *b);
  snprintf(b->name, sizeof b->name, "%s", name);
  return b;
}

// Names are kept free of tabs and line breaks (the file is one record a line).
static void clean_field(char *t) {
  for (; *t; t++)
    if (*t == '\t' || *t == '\n' || *t == '\r') *t = ' ';
}

void records_load(void) {
  char path[1024], line[256];
  records_path(path, sizeof path);
  FILE *f = fopen(path, "r");
  if (!f) return;
  while (fgets(line, sizeof line, f)) {
    line[strcspn(line, "\r\n")] = 0;
    char *field[8];
    int n = 0;
    for (char *c = line, *tok; n < 8 && (tok = plat_strsep(&c, "\t"));) field[n++] = tok;
    if (n == 7 && !strcmp(field[0], "H")) {
      Rec *r = rec_find(field[1], field[2], true);
      r->races = atoi(field[3]);
      r->wins = atoi(field[4]);
      r->podium = atoi(field[5]);
      r->best = atoi(field[6]);
    } else if (n == 5 && !strcmp(field[0], "B")) {
      Bettor *b = bettor_find(field[1], true);
      if (!b) continue;
      b->bets = atoi(field[2]);
      b->won = atoi(field[3]);
      b->net = atoi(field[4]);
    }
  }
  fclose(f);
  hmp_log("mp: record book: %d horses, %d bettors", g_nrec, g_nbettor);
}

static void records_save(void) {
  char path[1024], tmp[1040];
  records_path(path, sizeof path);
  snprintf(tmp, sizeof tmp, "%s.tmp", path);
  FILE *f = fopen(tmp, "w");
  if (!f) return;
  fprintf(f, "# Horsey MP record book: H owner horse races wins podium best-frames / B name bets won net\n");
  for (int i = 0; i < g_nrec; i++)
    fprintf(f, "H\t%s\t%s\t%d\t%d\t%d\t%d\n", g_rec[i].owner, g_rec[i].name, g_rec[i].races, g_rec[i].wins,
            g_rec[i].podium, g_rec[i].best);
  for (int i = 0; i < g_nbettor; i++)
    fprintf(f, "B\t%s\t%d\t%d\t%d\n", g_bettor[i].name, g_bettor[i].bets, g_bettor[i].won, g_bettor[i].net);
  if (fclose(f) == 0) plat_replace(tmp, path);
}

// Each player's stake in the race on now, noted while it runs: by the results a
// player may already have settled theirs (the host's own does so at once).
static struct {
  uint32_t id;
  int bet;
} g_stake_seen[MP_MAX];
static uint32_t g_stake_seen_race;

static int stake_seen(uint32_t id) {
  if (g_stake_seen_race != g_st.race_id) return 0;
  for (int i = 0; i < MP_MAX; i++)
    if (g_stake_seen[i].id == id) return g_stake_seen[i].bet;
  return 0;
}

void update_records(void) {
  const State *s = &g_st;
  if (s->phase == PH_COUNTDOWN || s->phase == PH_RACING) {
    if (g_stake_seen_race != s->race_id) memset(g_stake_seen, 0, sizeof g_stake_seen);
    g_stake_seen_race = s->race_id;
    for (int i = 0; i < s->n && i < MP_MAX; i++)
      if (s->p[i].bet_race == s->race_id && s->p[i].bet > 0) g_stake_seen[i] = (typeof(g_stake_seen[0])){s->p[i].id, s->p[i].bet};
  }
  if (s->phase != PH_RESULTS || g_rec_race == s->race_id) return;
  g_rec_race = s->race_id;
  for (int i = 0; i < RACE_LANES; i++) {
    if (!s->lane_id[i]) continue;
    char owner[NAME_LEN], name[16];
    rec_key(s->lane_id[i], s->lane_horse[i], owner, name);
    clean_field(owner);
    clean_field(name);
    Rec *r = rec_find(owner, name, true);
    r->races++;
    // the host's places count, also when nobody finished (ranked by distance then)
    bool fin = s->lane_frames[i] >= 0;
    if (s->lane_place[i] == 1) r->wins++;
    if (s->lane_place[i] >= 1 && s->lane_place[i] <= 3) r->podium++;
    if (fin && (r->best < 0 || s->lane_frames[i] < r->best)) r->best = s->lane_frames[i];
  }
  for (int i = 0; i < s->n; i++) {
    const Info *p = &s->p[i];
    int stake = p->bet_race == s->race_id && p->bet > 0 ? p->bet : stake_seen(p->id);
    bool bet = stake > 0;
    if (!bet && s->payout[i] <= 0) continue;
    char nm[NAME_LEN];
    snprintf(nm, sizeof nm, "%s", p->name);
    clean_field(nm);
    Bettor *b = bettor_find(nm, true);
    if (!b) continue;
    if (bet) b->bets++;
    if (bet && s->payout[i] > 0) b->won++;
    b->net += s->payout[i] - stake;
  }
  records_save();
}

// Pari-mutuel odds: what a winning stake gets back, as a multiple ("3.2x"), from the
// pool as it stands. "--" when nobody has backed the horse yet.
void odds_text(char *out, size_t n, int stake, int pool) {
  if (stake <= 0 || pool <= 0) snprintf(out, n, "--");
  else if (pool >= stake * 100) snprintf(out, n, "99x");
  else snprintf(out, n, "%.1fx", (double)pool / stake);
}

const char *place_name(int p) {
  static const char *s[] = {"", "1st", "2nd", "3rd", "4th", "5th", "6th", "7th", "8th"};
  return p >= 0 && p <= 8 ? s[p] : "";
}
