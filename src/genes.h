// Horse genes (src/genes.c): the game's own description of them (genes.xml, read
// from the game's folder at run time, never shipped), and what a horse's genes make
// of it, worked out the way the game does.
//
// An animal carries every gene twice, as two copies of 240 bytes (on the Mac build at
// +0x2a0 and +0x390 of the animal), each byte one of four alleles (0..3). For gene i,
// with lo and hi the lower and higher of its two alleles, the game takes
//   value = m/100 * g[lo] + (1 - m/100) * g[hi],   g[k] = gK / s
// (genes.xml: <gene name="SPEED_FACTOR" m="75" s="100" g0="100" g1="30" .../>), so m is
// how far the lower allele wins.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GENES_N 240

// A few genes that matter for racing, sent with each racing horse and each trailer
// animal in a trade: one byte each, GENE_PAIR(a, b), or 0 not known.
#define CARD_GENES 16
#define GENE_PAIR(a, b) ((uint8_t)(0x10 | ((a) & 3) | (((b) & 3) << 2)))
extern const char *const k_card_genes[CARD_GENES];

// Reads genes.xml text. Returns how many genes it found (0: not a genes file).
int genes_parse(const char *xml, size_t len);
// Loads genes.xml from the game's folder (HMP_GENES=path overrides), once. True if
// the genes are known.
bool genes_ready(void);
int gene_index(const char *name); // -1 not known

// The value of gene i for alleles a and b, as the game works it out (NAN if unknown).
float gene_value(int i, int a, int b);

// Packs the card genes of a genome (two copies of GENES_N bytes) into card[].
void genes_card(const uint8_t *copy_a, const uint8_t *copy_b, uint8_t card[CARD_GENES]);

// Short notes on what stands out ("Speed x1.33", "Long legs", "Narcolepsy"), most
// telling first. Returns how many (0 if nothing is known).
int genes_traits(const uint8_t card[CARD_GENES], char out[][24], int max);
// A foal of two horses (their cards), if it takes one of each parent's two alleles of
// every gene, at random: "Speed x0.90 to x1.20" (its least and most), then the other
// notes, each with its chance unless sure ("Long legs 50%", "Narcolepsy"). Returns how
// many (0 unless both cards are known).
int genes_foal(const uint8_t ca[CARD_GENES], const uint8_t cb[CARD_GENES], char out[][28], int max);
// The notes in one line, ", " between them ("" if nothing is known).
void genes_line(const uint8_t card[CARD_GENES], char *out, size_t n);

// The card genes in half the room, for the players' state: 4 bits each. Returns false
// (and zeros) unless every one is known.
bool genes_to_nibbles(const uint8_t card[CARD_GENES], uint8_t out[CARD_GENES / 2]);
void genes_from_nibbles(const uint8_t in[CARD_GENES / 2], bool known, uint8_t card[CARD_GENES]);
