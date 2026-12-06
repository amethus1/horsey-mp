// What is inside the truck (src/cargo.c): the animals riding in the trailer, and the
// truck's tools. Trades move them from one player's game to the other's: an animal
// is packed with the game's own save code, taken out of the giver's trailer, and
// rebuilt in the receiver's trailer with the game's own load code.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CARGO_MAX 12 // animals listed from one trailer
#define ITEMS 5      // the truck's tools, item slots 1..5 (slot 0 is the hand)

typedef struct __attribute__((packed)) {
  uint32_t key;  // which animal, while it stays in this game (0 = none)
  char name[16]; // as the game names it ("" none)
  char kind[8];  // "Horse", "Giraff"... (the game keeps six letters)
  uint8_t age, max_age; // days, and the age it dies at (255 unknown)
  uint8_t pad[2];
  uint8_t genes[16];     // its racing genes (genes.h CARD_GENES; 0 not known)
} CargoAnimal;

// An animal's two gene copies (2 x 240 bytes, genes.h), from its object. False on a
// build where they are not known or if they do not look like genes.
bool cargo_genes(uint64_t animal, uint8_t copy_a[240], uint8_t copy_b[240]);
// A trailer animal's genes as one number (both copies hashed; 0 not known): no two
// animals but clones share it, so it tells one "Horse" from another.
uint32_t cargo_dna(uint32_t key);

// One animal from its game object (one the game draws, say): what the panel shows of it,
// and whether it is hungry or tired. False if it does not look like an animal.
bool cargo_animal(uint64_t animal, CargoAnimal *out, bool *hungry, bool *tired);

// The game build has everything where the mod expects it (else no truck trading).
bool cargo_ok(void);
// The animals in my trailer now. Returns how many (0 .. max).
int cargo_list(CargoAnimal *out, int max);

const char *cargo_item_name(int i, int n); // "lasso" / "lassos" for item i (0 .. ITEMS-1)
int cargo_item_get(int i);                 // how many I have, -1 unknown
bool cargo_item_add(int i, int delta);     // never below 0
bool cargo_item_forget(int i);             // tests: the tool leaves the truck entirely

// Packs the animal into buf (its name, its record and the game's own save of it).
// Returns the length, or -1 (not in my trailer, buf too small, unknown build).
int cargo_pack(uint32_t key, uint8_t *buf, int cap);
// The game's save of one of my animals, in the trailer or in a place (key as in
// cargo_roster), and its name: for a horse code (horsecode.h). Returns its length, 0
// if it could not be packed.
int cargo_save_of(uint32_t key, char name[16], uint8_t *game, int cap);
// Builds an animal from a horse code's save in my trailer, after horse_check, with a
// record of its own (no results, no parents). Its name, on success, goes to out_name;
// why says what went wrong.
bool cargo_import(const char *name, const uint8_t *game, int len, char out_name[16], char *why, size_t why_n);
// Takes the animal out of my trailer (the game's object is kept, unused).
bool cargo_remove(uint32_t key);
// Builds a packed animal in my trailer. Its name, on success, goes to name.
bool cargo_unpack(const uint8_t *buf, int len, char name[16]);

// Locations (src/cargo.c; the Mac and Windows Steam builds): the game's buildings and
// places, by the game's own index into its list of them.
#define GAME_SCENE_UNKNOWN (-2)
int game_scene(void); // where I am: -1 the map, an index, or GAME_SCENE_UNKNOWN
bool game_scene_name(int id, char *out, size_t n); // the game's name for it ("Race Track")
bool game_scene_xy(int id, float *x, float *y);    // where it is on the map
int game_scene_find(const char *name);             // the index of the one so named, -1 none
bool game_enter_scene(int id); // from the map: go in, as reaching it by truck does
// Every animal in the game: the trailer's (place -1), then each place's (its index).
// mine: in the trailer or in a place no one lives in (the neighbours' places and the
// Race Track's entrants are theirs). Returns how many (0 .. max). Only the trailer
// where places are not known.
typedef struct {
  CargoAnimal a;
  int place;
  bool mine;
} RosterAnimal;
int cargo_roster(RosterAnimal *out, int max);
// The animals in the trailer and in the place I am in (their objects), drawn or not.
int game_care_animals(uint64_t *out, int max);
