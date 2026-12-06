// Genes: reading a genes.xml, working out a gene as the game does, the notes on a
// horse, and packing them for the network. The genes file here is made up (the
// game's own is never copied): the card genes with values like the game's, then
// fillers up to the game's 240.
#include "../src/genes.h"
#include "../src/proto.h"
#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static char g_xml[64 * 1024];

static void make_xml(void) {
  static const char *const k_lines[] = {
      "<gene name=\"SPEED_FACTOR\" m=\"75\" s=\"100\" g0=\"100\" g1=\"30\" g2=\"50\" g3=\"133\" n=\"GCAT\" />",
      "<gene name=\"LEG_LENGTH\" m=\"90\" s=\"100\" g0=\"80\" g1=\"50\" g2=\"120\" g3=\"100\" n=\"GCAT\" />",
      "<gene name=\"LEG_STRENGTH\" m=\"60\" s=\"100\" g0=\"95\" g1=\"120\" g2=\"80\" g3=\"104\" n=\"GCAT\" />",
      "<gene name=\"LEG_COUNT\" m=\"100\" s=\"1\" g0=\"1\" g1=\"1\" g2=\"2\" g3=\"7\" n=\"GCAT\" />",
      "<gene name=\"SIZE\" m=\"95\" s=\"100\" g0=\"100\" g1=\"50\" g2=\"35\" g3=\"75\" n=\"ATGC\" />",
      "<gene name=\"GIANT_DWARF\" m=\"100\" s=\"100\" g0=\"100\" g1=\"66\" g2=\"133\" g3=\"100\" n=\"GACT\" />",
      "<gene name=\"BIPED\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"0\" g3=\"1\" n=\"TAGC\" />",
      "<gene name=\"NARCOLEPSY\" m=\"100\" s=\"1\" g0=\"0\" g1=\"0\" g2=\"1\" g3=\"0\" n=\"TAGC\" />",
      "<gene name=\"LIMP\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"0\" g3=\"2\" n=\"TAGC\" />",
      "<gene name=\"RAMPAGE\" m=\"100\" s=\"1\" g0=\"0\" g1=\"0\" g2=\"0\" g3=\"1\" n=\"TAGC\" />",
      "<gene name=\"BRAIN_SPASTIC\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"2\" g3=\"0\" n=\"TAGC\" />",
      "<gene name=\"HIGH_INTELLECT\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"0\" g3=\"1\" n=\"TAGC\" />",
      "<gene name=\"STIFF_JOINTS\" m=\"100\" s=\"100\" g0=\"0\" g1=\"18\" g2=\"50\" g3=\"0\" n=\"TAGC\" />",
      "<gene name=\"SPINAL_LOCO\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"0\" g3=\"2\" n=\"TAGC\" />",
      "<gene name=\"FLU_IMMUNITY\" m=\"100\" s=\"1\" g0=\"0\" g1=\"0\" g2=\"0\" g3=\"1\" n=\"TAGC\" />",
      "<gene name=\"LEG_AND_ARM_LIMP\" m=\"100\" s=\"1\" g0=\"0\" g1=\"0\" g2=\"0\" g3=\"1\" n=\"TAGC\" />",
  };
  size_t len = (size_t)snprintf(g_xml, sizeof g_xml, "<exp>\n");
  int n = 0;
  for (size_t i = 0; i < sizeof k_lines / sizeof k_lines[0]; i++, n++)
    len += (size_t)snprintf(g_xml + len, sizeof g_xml - len, "    %s\n", k_lines[i]);
  for (; n < GENES_N; n++)
    len += (size_t)snprintf(g_xml + len, sizeof g_xml - len,
                            "    <gene name=\"FILL_%d\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"2\" g3=\"-3\" n=\"ACGT\" />\n", n);
  snprintf(g_xml + len, sizeof g_xml - len, "</exp>\n");
}

static bool near(float a, float b) { return fabsf(a - b) < 1e-4f; }

// A card with every gene a common horse's (alleles 0 and 0), then some changed.
static void card_plain(uint8_t card[CARD_GENES]) {
  for (int k = 0; k < CARD_GENES; k++) card[k] = GENE_PAIR(0, 0);
}

static int card_k(const char *name) {
  for (int k = 0; k < CARD_GENES; k++)
    if (!strcmp(k_card_genes[k], name)) return k;
  return -1;
}

static bool has_note(const uint8_t card[CARD_GENES], const char *note) {
  char t[CARD_GENES][24];
  int n = genes_traits(card, t, CARD_GENES);
  for (int i = 0; i < n; i++)
    if (!strcmp(t[i], note)) return true;
  return false;
}

static void test_parse(void) {
  make_xml();
  CHECK_EQ_INT(genes_parse(g_xml, strlen(g_xml)), GENES_N);
  CHECK_EQ_INT(gene_index("SPEED_FACTOR"), 0);
  CHECK_EQ_INT(gene_index("LEG_AND_ARM_LIMP"), 15);
  CHECK_EQ_INT(gene_index("FILL_239"), 239);
  CHECK_EQ_INT(gene_index("NO_SUCH_GENE"), -1);
  // negative values and attributes in any order
  const char *odd = "<gene s=\"10\" g3=\"-5\" g2=\"4\" g1=\"3\" g0=\"2\" m=\"50\" name=\"ODD\"/>";
  CHECK_EQ_INT(genes_parse(odd, strlen(odd)), 1);
  CHECK(near(gene_value(0, 0, 3), 0.5f * 0.2f + 0.5f * -0.5f));
  // a gene missing a value spoils the file (the order of the rest would be wrong)
  const char *bad = "<gene name=\"A\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"2\" g3=\"3\"/>"
                    "<gene name=\"B\" m=\"100\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"2\"/>";
  CHECK_EQ_INT(genes_parse(bad, strlen(bad)), 0);
  const char *zero_s = "<gene name=\"A\" m=\"100\" s=\"0\" g0=\"0\" g1=\"1\" g2=\"2\" g3=\"3\"/>";
  CHECK_EQ_INT(genes_parse(zero_s, strlen(zero_s)), 0);
  const char *big_m = "<gene name=\"A\" m=\"101\" s=\"1\" g0=\"0\" g1=\"1\" g2=\"2\" g3=\"3\"/>";
  CHECK_EQ_INT(genes_parse(big_m, strlen(big_m)), 0);
  // "<genes" or "xname=" are not the tag and attribute asked for
  const char *near_miss = "<genes name=\"A\"/><gene xname=\"B\" name=\"C\" m=\"1\" s=\"1\" g0=\"0\" g1=\"0\" g2=\"0\" g3=\"0\"/>";
  CHECK_EQ_INT(genes_parse(near_miss, strlen(near_miss)), 1);
  CHECK_EQ_INT(gene_index("C"), 0);
  // a cut-off file: the genes before the cut, none from the broken tag (genes_ready
  // turns down anything but all 240)
  make_xml();
  size_t cut = (size_t)(strstr(g_xml, "LEG_STRENGTH") - g_xml);
  CHECK_EQ_INT(genes_parse(g_xml, cut), 2);
  // anything at all: no crash, and never more genes than there is room for
  static char junk[4096];
  for (int it = 0; it < t_fuzz_iters() / 10; it++) {
    size_t n = t_below(sizeof junk);
    t_fill(junk, n);
    if (t_below(2)) memcpy(junk, "<gene name=\"x\" m=\"1\" ", n >= 21 ? 21 : n);
    int got = genes_parse(junk, n);
    CHECK(got >= 0 && got <= GENES_N);
  }
  make_xml();
  CHECK_EQ_INT(genes_parse(g_xml, strlen(g_xml)), GENES_N);
}

static void test_value(void) {
  int sp = gene_index("SPEED_FACTOR");
  // the lower allele weighs m% (75 here), whichever copy carries it
  CHECK(near(gene_value(sp, 0, 0), 1.0f));
  CHECK(near(gene_value(sp, 3, 3), 1.33f));
  CHECK(near(gene_value(sp, 0, 3), 0.75f * 1.0f + 0.25f * 1.33f));
  CHECK(near(gene_value(sp, 3, 0), gene_value(sp, 0, 3)));
  CHECK(near(gene_value(sp, 1, 2), 0.75f * 0.3f + 0.25f * 0.5f));
  // m = 100: the lower allele alone
  int nar = gene_index("NARCOLEPSY");
  CHECK(near(gene_value(nar, 2, 2), 1.0f));
  CHECK(near(gene_value(nar, 0, 2), 0.0f));
  CHECK(near(gene_value(nar, 2, 3), 1.0f));
  CHECK(isnan(gene_value(-1, 0, 0)));
  CHECK(isnan(gene_value(GENES_N, 0, 0)));
}

static void test_traits(void) {
  uint8_t card[CARD_GENES];
  char t[CARD_GENES][24], line[200];
  card_plain(card);
  CHECK_EQ_INT(genes_traits(card, t, CARD_GENES), 1); // a common horse: its speed only
  CHECK(!strcmp(t[0], "Speed x1.00"));
  card[card_k("SPEED_FACTOR")] = GENE_PAIR(3, 3);
  card[card_k("LEG_LENGTH")] = GENE_PAIR(2, 2);
  card[card_k("NARCOLEPSY")] = GENE_PAIR(2, 2);
  CHECK_EQ_INT(genes_traits(card, t, CARD_GENES), 3);
  CHECK(!strcmp(t[0], "Speed x1.33"));
  CHECK(has_note(card, "Long legs"));
  CHECK(has_note(card, "Narcolepsy"));
  genes_line(card, line, sizeof line);
  CHECK(!strcmp(line, "Speed x1.33, Long legs, Narcolepsy"));
  // one narcolepsy allele with a lower one: the lower wins, no narcolepsy
  card[card_k("NARCOLEPSY")] = GENE_PAIR(0, 2);
  CHECK(!has_note(card, "Narcolepsy"));
  // the rest, one at a time
  struct {
    const char *gene;
    int a, b;
    const char *note;
  } k_cases[] = {{"LEG_LENGTH", 1, 1, "Short legs"}, {"LEG_STRENGTH", 1, 1, "Strong legs"},
                 {"LEG_STRENGTH", 2, 2, "Weak legs"},  {"LEG_COUNT", 3, 3, "Extra legs"},
                 {"GIANT_DWARF", 2, 2, "Giant"},       {"GIANT_DWARF", 1, 1, "Dwarf"},
                 {"SIZE", 2, 2, "Small"},              {"BIPED", 1, 1, "Two legs"},
                 {"LIMP", 1, 3, "Limp"},               {"RAMPAGE", 3, 3, "Rampage"},
                 {"BRAIN_SPASTIC", 1, 2, "Spastic"},   {"HIGH_INTELLECT", 1, 1, "High intellect"},
                 {"STIFF_JOINTS", 2, 2, "Stiff joints"}, {"SPINAL_LOCO", 3, 3, "Spinal walk"},
                 {"FLU_IMMUNITY", 3, 3, "Flu immune"}, {"LEG_AND_ARM_LIMP", 3, 3, "Limp limbs"}};
  for (size_t i = 0; i < sizeof k_cases / sizeof k_cases[0]; i++) {
    card_plain(card);
    card[card_k(k_cases[i].gene)] = GENE_PAIR(k_cases[i].a, k_cases[i].b);
    CHECK(has_note(card, k_cases[i].note));
    CHECK_EQ_INT(genes_traits(card, t, CARD_GENES), 2);
  }
  // nothing known: no notes; a few known: those
  memset(card, 0, sizeof card);
  CHECK_EQ_INT(genes_traits(card, t, CARD_GENES), 0);
  genes_line(card, line, sizeof line);
  CHECK(!strcmp(line, ""));
  card[card_k("RAMPAGE")] = GENE_PAIR(3, 3);
  CHECK_EQ_INT(genes_traits(card, t, CARD_GENES), 1);
  // never more than asked for, and a short line is cut, not overrun
  card_plain(card);
  for (int k = 6; k < CARD_GENES; k++) card[k] = GENE_PAIR(3, 3);
  CHECK_EQ_INT(genes_traits(card, t, 2), 2);
  char tiny[12];
  memset(tiny, 'x', sizeof tiny);
  genes_line(card, tiny, 8);
  CHECK(strlen(tiny) < 8);
  CHECK(tiny[9] == 'x');
}

static void test_card(void) {
  uint8_t a[GENES_N], b[GENES_N], card[CARD_GENES];
  memset(a, 0, sizeof a);
  memset(b, 0, sizeof b);
  a[gene_index("SPEED_FACTOR")] = 3;
  b[gene_index("SPEED_FACTOR")] = 1;
  b[gene_index("RAMPAGE")] = 2;
  genes_card(a, b, card);
  CHECK_EQ_INT(card[card_k("SPEED_FACTOR")], GENE_PAIR(3, 1));
  CHECK_EQ_INT(card[card_k("RAMPAGE")], GENE_PAIR(0, 2));
  CHECK_EQ_INT(card[card_k("LIMP")], GENE_PAIR(0, 0));
  a[gene_index("LIMP")] = 7; // not an allele: not known
  genes_card(a, b, card);
  CHECK_EQ_INT(card[card_k("LIMP")], 0);
}

static void test_nibbles(void) {
  uint8_t card[CARD_GENES], back[CARD_GENES], nib[CARD_GENES / 2];
  for (int it = 0; it < 2000; it++) {
    for (int k = 0; k < CARD_GENES; k++) card[k] = GENE_PAIR(t_below(4), t_below(4));
    CHECK(genes_to_nibbles(card, nib));
    genes_from_nibbles(nib, true, back);
    CHECK(!memcmp(card, back, sizeof card));
  }
  card[5] = 0; // one not known: none sent
  CHECK(!genes_to_nibbles(card, nib));
  for (int k = 0; k < CARD_GENES / 2; k++) CHECK_EQ_INT(nib[k], 0);
  genes_from_nibbles(nib, false, back);
  for (int k = 0; k < CARD_GENES; k++) CHECK_EQ_INT(back[k], 0);
  CHECK_EQ_INT(sizeof(((Info *)0)->hgenes[0]), CARD_GENES / 2);
}

static void test_place(void) {
  CHECK(!strcmp(place_text("Saloon"), "the Saloon"));
  CHECK(!strcmp(place_text("Old Abandoned Track"), "the Old Abandoned Track"));
  CHECK(!strcmp(place_text("Lasso-Mart"), "Lasso-Mart"));
  CHECK(!strcmp(place_text("Bob's Farm"), "Bob's Farm"));
  CHECK(!strcmp(place_text("My House"), "home"));
  char longname[64];
  memset(longname, 'a', sizeof longname - 1);
  longname[sizeof longname - 1] = 0;
  CHECK(strlen(place_text(longname)) < 40);
  CHECK_EQ_INT(sizeof(((Info *)0)->place), 20);
}

static void test_foal(void) {
  uint8_t a[CARD_GENES], b[CARD_GENES];
  char t[CARD_GENES][28];
  // a common horse and a fast one with two narcolepsy alleles: every foal gets one of
  // each, so a bit faster, and no narcolepsy (the lower allele wins)
  card_plain(a);
  card_plain(b);
  b[card_k("SPEED_FACTOR")] = GENE_PAIR(3, 3);
  b[card_k("NARCOLEPSY")] = GENE_PAIR(2, 2);
  CHECK_EQ_INT(genes_foal(a, b, t, CARD_GENES), 1);
  CHECK(!strcmp(t[0], "Speed x1.08"));
  // both carry one fast allele: from common to fast
  a[card_k("SPEED_FACTOR")] = GENE_PAIR(0, 3);
  b[card_k("SPEED_FACTOR")] = GENE_PAIR(3, 0);
  CHECK(genes_foal(a, b, t, CARD_GENES) >= 1);
  CHECK(!strcmp(t[0], "Speed x1.00 to x1.33"));
  // narcolepsy from both sides: sure; from one side with a carrier: half the foals
  a[card_k("NARCOLEPSY")] = GENE_PAIR(2, 2);
  CHECK_EQ_INT(genes_foal(a, b, t, CARD_GENES), 2);
  CHECK(!strcmp(t[1], "Narcolepsy"));
  b[card_k("NARCOLEPSY")] = GENE_PAIR(0, 2);
  CHECK_EQ_INT(genes_foal(a, b, t, CARD_GENES), 2);
  CHECK(!strcmp(t[1], "Narcolepsy 50%"));
  // a quarter: both parents carry one long-legs allele
  card_plain(a);
  card_plain(b);
  a[card_k("LEG_LENGTH")] = GENE_PAIR(2, 0);
  b[card_k("LEG_LENGTH")] = GENE_PAIR(0, 2);
  CHECK_EQ_INT(genes_foal(a, b, t, CARD_GENES), 2);
  CHECK(!strcmp(t[1], "Long legs 25%"));
  // never more than asked for; nothing when a card is not known
  CHECK_EQ_INT(genes_foal(a, b, t, 1), 1);
  b[3] = 0;
  CHECK_EQ_INT(genes_foal(a, b, t, CARD_GENES), 0);
}

void test_genes(void) {
  test_parse();
  test_value();
  test_traits();
  test_foal();
  test_card();
  test_nibbles();
  test_place();
}
