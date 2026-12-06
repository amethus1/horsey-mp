// Horse genes: see genes.h.
#include "genes.h"
#include "hmp.h"
#include "plat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char name[24];
  int m, s;
  int g[4];
} Gene;

static Gene g_gene[GENES_N];
static int g_ngene;
static int g_loaded; // 0 not tried, 1 ok, -1 failed

const char *const k_card_genes[CARD_GENES] = {
    "SPEED_FACTOR", "LEG_LENGTH",  "LEG_STRENGTH",  "LEG_COUNT",      "SIZE",         "GIANT_DWARF",
    "BIPED",        "NARCOLEPSY",  "LIMP",          "RAMPAGE",        "BRAIN_SPASTIC", "HIGH_INTELLECT",
    "STIFF_JOINTS", "SPINAL_LOCO", "FLU_IMMUNITY", "LEG_AND_ARM_LIMP"};

// The value of attribute key="..." inside one tag (tag .. end), or false.
static bool attr(const char *tag, const char *end, const char *key, char *out, size_t n) {
  size_t kl = strlen(key);
  for (const char *p = tag; p + kl + 2 < end; p++) {
    if (memcmp(p, key, kl) || p[kl] != '=' || p[kl + 1] != '"') continue;
    if (p > tag && p[-1] != ' ' && p[-1] != '\t' && p[-1] != '\n' && p[-1] != '\r') continue;
    const char *v = p + kl + 2, *q = memchr(v, '"', (size_t)(end - v));
    if (!q || (size_t)(q - v) >= n) return false;
    memcpy(out, v, (size_t)(q - v));
    out[q - v] = 0;
    return true;
  }
  return false;
}

static bool attr_int(const char *tag, const char *end, const char *key, int *out) {
  char v[16], *e;
  if (!attr(tag, end, key, v, sizeof v)) return false;
  long x = strtol(v, &e, 10);
  if (e == v || *e || x < -100000 || x > 100000) return false;
  *out = (int)x;
  return true;
}

int genes_parse(const char *xml, size_t len) {
  g_ngene = 0;
  const char *p = xml, *end = xml + len;
  while (g_ngene < GENES_N) {
    const char *t = NULL;
    for (const char *q = p; q + 6 <= end; q++)
      if (!memcmp(q, "<gene", 5) && (q[5] == ' ' || q[5] == '\t' || q[5] == '\n' || q[5] == '\r')) {
        t = q;
        break;
      }
    if (!t) break;
    const char *te = memchr(t, '>', (size_t)(end - t));
    if (!te) break;
    Gene g;
    memset(&g, 0, sizeof g);
    bool ok = attr(t, te, "name", g.name, sizeof g.name) && attr_int(t, te, "m", &g.m) &&
              attr_int(t, te, "s", &g.s) && attr_int(t, te, "g0", &g.g[0]) && attr_int(t, te, "g1", &g.g[1]) &&
              attr_int(t, te, "g2", &g.g[2]) && attr_int(t, te, "g3", &g.g[3]);
    if (!ok || g.s == 0 || g.m < 0 || g.m > 100) { // one bad gene: the order is lost
      g_ngene = 0;
      return 0;
    }
    g_gene[g_ngene++] = g;
    p = te + 1;
  }
  return g_ngene;
}

// genes.xml: HMP_GENES, else beside the game's font (the app's Resources on macOS).
static FILE *open_genes_file(void) {
  const char *env = getenv("HMP_GENES");
  if (env && *env) return fopen(env, "rb");
  char exe[1024];
  if (!plat_exe_path(exe, sizeof exe)) return NULL;
  char *slash = plat_last_sep(exe);
  if (!slash) return NULL;
  *slash = 0;
  static const char *const k_dirs[] = {"../Resources/", "", "Resources/", "resources/", "data/", "Data/"};
  for (size_t i = 0; i < sizeof k_dirs / sizeof k_dirs[0]; i++) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%sgenes.xml", exe, k_dirs[i]);
    FILE *f = fopen(path, "rb");
    if (f) return f;
  }
  return NULL;
}

bool genes_ready(void) {
  if (g_loaded) return g_loaded == 1;
  g_loaded = -1;
  FILE *f = open_genes_file();
  if (!f) {
    hmp_log("genes: cannot find genes.xml next to the game (HMP_GENES=path sets it)");
    return false;
  }
  static char b[1 << 17];
  size_t len = fread(b, 1, sizeof b, f);
  fclose(f);
  int n = genes_parse(b, len);
  // the game has GENES_N genes, in this order; anything else is not what we know
  if (n != GENES_N) {
    hmp_log("genes: genes.xml has %d genes, expected %d: no gene notes", n, GENES_N);
    g_ngene = 0;
    return false;
  }
  g_loaded = 1;
  hmp_log("genes: %d genes from genes.xml", n);
  return true;
}

int gene_index(const char *name) {
  for (int i = 0; i < g_ngene; i++)
    if (!strcmp(g_gene[i].name, name)) return i;
  return -1;
}

float gene_value(int i, int a, int b) {
  if (i < 0 || i >= g_ngene) return NAN;
  const Gene *g = &g_gene[i];
  int lo = (a & 3) < (b & 3) ? (a & 3) : (b & 3), hi = (a & 3) > (b & 3) ? (a & 3) : (b & 3);
  float w = (float)g->m / 100.0f;
  return w * (float)g->g[lo] / (float)g->s + (1.0f - w) * (float)g->g[hi] / (float)g->s;
}

void genes_card(const uint8_t *copy_a, const uint8_t *copy_b, uint8_t card[CARD_GENES]) {
  for (int k = 0; k < CARD_GENES; k++) {
    int i = gene_index(k_card_genes[k]);
    card[k] = i >= 0 && copy_a[i] < 4 && copy_b[i] < 4 ? GENE_PAIR(copy_a[i], copy_b[i]) : 0;
  }
}

// The value of card gene k, and the value with both alleles 0 (a common horse).
static bool card_value(const uint8_t card[CARD_GENES], int k, float *v, float *base) {
  int i = gene_index(k_card_genes[k]);
  if (i < 0 || !(card[k] & 0x10)) return false;
  *v = gene_value(i, card[k] & 3, (card[k] >> 2) & 3);
  *base = gene_value(i, 0, 0);
  return !isnan(*v);
}

int genes_traits(const uint8_t card[CARD_GENES], char out[][24], int max) {
  int n = 0;
  if (!g_ngene) genes_ready();
  float v, base;
#define NOTE(...)                                    \
  do {                                               \
    if (n < max) snprintf(out[n++], 24, __VA_ARGS__); \
  } while (0)
  if (card_value(card, 0, &v, &base)) NOTE("Speed x%.2f", (double)v);
  if (card_value(card, 1, &v, &base) && v >= base + 0.15f) NOTE("Long legs");
  else if (card_value(card, 1, &v, &base) && v <= base - 0.2f) NOTE("Short legs");
  if (card_value(card, 2, &v, &base) && v >= base + 0.05f) NOTE("Strong legs");
  else if (card_value(card, 2, &v, &base) && v <= base - 0.1f) NOTE("Weak legs");
  if (card_value(card, 3, &v, &base) && v > base + 0.5f) NOTE("Extra legs");
  if (card_value(card, 5, &v, &base) && v >= base + 0.2f) NOTE("Giant");
  else if (card_value(card, 5, &v, &base) && v <= base - 0.2f) NOTE("Dwarf");
  else if (card_value(card, 4, &v, &base) && v <= base - 0.2f) NOTE("Small");
  // the rest are on or off: anything but a common horse's value
  static const char *const k_flag[CARD_GENES] = {NULL, NULL, NULL, NULL, NULL, NULL,
                                                 "Two legs", "Narcolepsy", "Limp", "Rampage",
                                                 "Spastic", "High intellect", "Stiff joints",
                                                 "Spinal walk", "Flu immune", "Limp limbs"};
  for (int k = 6; k < CARD_GENES; k++)
    if (card_value(card, k, &v, &base) && fabsf(v - base) > 0.01f) NOTE("%s", k_flag[k]);
#undef NOTE
  return n;
}

int genes_foal(const uint8_t ca[CARD_GENES], const uint8_t cb[CARD_GENES], char out[][28], int max) {
  if (!g_ngene) genes_ready();
  for (int k = 0; k < CARD_GENES; k++)
    if (!(ca[k] & 0x10) || !(cb[k] & 0x10)) return 0;
  // the four foals: allele i of the first parent with allele j of the second, for
  // every gene at once (each gene's chances are its own, so the notes' are right)
  uint8_t foal[4][CARD_GENES];
  for (int c = 0; c < 4; c++)
    for (int k = 0; k < CARD_GENES; k++) {
      int a = (ca[k] >> (c & 1 ? 2 : 0)) & 3, b = (cb[k] >> (c & 2 ? 2 : 0)) & 3;
      foal[c][k] = GENE_PAIR(a, b);
    }
  int n = 0;
  float lo = 1e9f, hi = -1e9f, v, base;
  for (int c = 0; c < 4; c++)
    if (card_value(foal[c], 0, &v, &base)) {
      if (v < lo) lo = v;
      if (v > hi) hi = v;
    }
  if (lo <= hi && n < max) {
    if (hi - lo < 0.005f) snprintf(out[n++], 28, "Speed x%.2f", (double)lo);
    else snprintf(out[n++], 28, "Speed x%.2f to x%.2f", (double)lo, (double)hi);
  }
  // the other notes, and in how many of the four foals each shows
  char seen[CARD_GENES * 2][24];
  int count[CARD_GENES * 2], ns = 0;
  for (int c = 0; c < 4; c++) {
    char t[CARD_GENES][24];
    int k = genes_traits(foal[c], t, CARD_GENES);
    for (int i = 0; i < k; i++) {
      if (!strncmp(t[i], "Speed x", 7)) continue;
      int j = 0;
      while (j < ns && strcmp(seen[j], t[i])) j++;
      if (j == ns) {
        if (ns == CARD_GENES * 2) continue;
        snprintf(seen[ns], sizeof seen[ns], "%s", t[i]);
        count[ns++] = 0;
      }
      count[j]++;
    }
  }
  for (int j = 0; j < ns && n < max; j++)
    if (count[j] == 4) snprintf(out[n++], 28, "%s", seen[j]);
    else snprintf(out[n++], 28, "%s %d%%", seen[j], count[j] * 25);
  return n;
}

void genes_line(const uint8_t card[CARD_GENES], char *out, size_t n) {
  char t[CARD_GENES][24];
  int k = genes_traits(card, t, CARD_GENES);
  size_t len = 0;
  if (n) out[0] = 0;
  for (int i = 0; i < k && len + 1 < n; i++)
    len += (size_t)snprintf(out + len, n - len, "%s%s", i ? ", " : "", t[i]);
}

bool genes_to_nibbles(const uint8_t card[CARD_GENES], uint8_t out[CARD_GENES / 2]) {
  memset(out, 0, CARD_GENES / 2);
  for (int k = 0; k < CARD_GENES; k++)
    if (!(card[k] & 0x10)) {
      memset(out, 0, CARD_GENES / 2);
      return false;
    } else {
      out[k / 2] |= (uint8_t)((card[k] & 0xf) << (k % 2 ? 4 : 0));
    }
  return true;
}

void genes_from_nibbles(const uint8_t in[CARD_GENES / 2], bool known, uint8_t card[CARD_GENES]) {
  for (int k = 0; k < CARD_GENES; k++) card[k] = known ? (uint8_t)(0x10 | ((in[k / 2] >> (k % 2 ? 4 : 0)) & 0xf)) : 0;
}
