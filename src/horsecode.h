// Horse codes (src/horsecode.c): one animal as text to paste ("HORSE1:..."), or as a
// .horse file holding that text, so players can share horses.
//
// The code carries the animal's name and the game's own save of it (cargo.c packs
// it). A code comes from anyone, so before the game is given those bytes the mod
// reads them the way the game's loader does (Crispr +16394, build 27098912) and turns
// away anything that loader would not handle safely:
//   240 genes       one byte each: (allele a + 1) | (allele b + 1) << 3, alleles 0..3
//   i64, i32, i16   (the i32 is its record, which the mod sets itself)
//   8 x i8          each within what the game itself writes (some may pick from
//                   tables), a byte of flags (7 bits)
//   2 floats
//   a string        i32 length, then the bytes
//   4 bytes
//   i32 count, then count x (i32 index, i32 value): the game stores the value at
//                   index i of a 21-entry table without checking i, so 0..20 here
//   i32 count, then count x i32: one per entry of a list the animal has (0..32 here)
//   2 floats
// Numbers in the tables and lists are kept to -1..1000, the floats to finite ones.
// (the save format of version 8 and later, the one the game writes today).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define HORSE_CODE_TAG "HORSE1:"
#define HORSE_CODE_MAX 1400 // characters, the tag included
#define HORSE_GAME_MAX 600  // bytes of the game's save of one animal

// Is this the game's save of an animal, safe to load? why: what is wrong (or "").
bool horse_check(const uint8_t *p, int len, char *why, size_t why_n);
// The two gene copies in a checked save (alleles 0..3 each).
void horse_genes(const uint8_t *p, uint8_t copy_a[240], uint8_t copy_b[240]);

// The code for an animal: its name and the game's save of it. Returns the length of
// the text (0: did not fit, or the save does not pass horse_check).
int horse_encode(const char *name, const uint8_t *game, int len, char *out, size_t cap);
// Reads a code anywhere in text (spaces and line breaks inside it are skipped, so a
// code wrapped by a chat program still reads). Returns the length of the game's save
// put in game (0: no code, or a bad one; why says which).
int horse_decode(const char *text, char name[16], uint8_t *game, int cap, char *why, size_t why_n);

// A name for a file: letters, digits, '-' and '_' of the horse's name ("horse" if none).
void horse_file_name(const char *name, char *out, size_t n);
