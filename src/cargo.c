// What is inside the truck: the trailer's animals and the truck's tools (cargo.h).
//
// How the game keeps them (Crispr build 27098912, arm64; addresses are offsets from
// the image header, as in scan.c):
//   Crispr+11f2c8 -> the Trailer, a location like the race tracks: the animals riding
//                    in it are its vector<Animal*> at +0x120. +0x138 and +0x150 point
//                    at animals in it (or nothing), +0x164 and +0x168 are indexes into
//                    it (the one being dragged and the one picked, -1 none).
//   Crispr+1202e8 -> the game; its item slots at +0x328, 6 x {i32 count, u8, u8 owned,
//                    u16}: 0 the hand, 1 lasso, 2 shovel, 3 gun, 4 fence, 5 balloon.
//   An animal of any kind is one 0x480-byte object: constructor at +2c6f8, saved by
//   +16160 and loaded by +16394 through the save stream (a vector<uint8_t> at +11f2d0,
//   then its start and read/write position at +11f2e8 and +11f2f0). Its +0x1e8 is its
//   record in the game's register of animals (vector of 0x78-byte records at
//   +126658: name std::string at +0, parents at +0x38/+0x3c, results after), +0x1ec
//   its age in days, +0x1f0 the age it dies at, +0x180 its kind (six letters).
//   +563f8 adds a record (flag, +0x34, +0x54, parent, parent) and returns its index;
//   +56748 names record N; +3380 is vector<T*>::push_back.
// To send an animal, the mod points the save stream at its own buffer and has the
// game save the animal into it; to receive one, it points the stream at the bytes
// and has the game build a new animal from them, then gives it a record of its own.
#include "cargo.h"

#include "game.h"
#include "hmp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uintptr_t hmp_game_base(void); // hook.c

#define G_TRAILER 0x11f2c8
#define G_REGISTRY 0x126658
#define G_STREAM 0x11f2d0 // begin, end, cap, start, position: five words in a row
#define F_SAVE 0x16160
#define F_LOAD 0x16394
#define F_ANIMAL 0x2c6f8
#define F_REG_ADD 0x563f8
#define F_REG_NAME 0x56748
#define F_PUSH 0x3380
#define F_TOOLBAR 0x3ecc0 // rebuilds the tool buttons from the item slots (leaf, game object in x0)
#define ANIMAL_SIZE 0x480
#define REC_SIZE 0x78
#define TR_ANIMALS 0x120
#define PACK_MAGIC 0x31414d48u // "HMA1"

// Instructions that must be as in the build this was worked out on: the calls to
// the functions above, and the loads of the globals.
static const struct {
  uint32_t off, word;
} k_check[] __attribute__((unused)) = {
    {0xb888, 0x9400839c},  // bl animal constructor
    {0xb894, 0x94002ac0},  // bl animal load
    {0xb7ec, 0x94002a5d},  // bl animal save
    {0xef4, 0x94015541},   // bl add record
    {0x58cb8, 0x17fff6a4}, // b name record
    {0x39b84, 0x97ff25ff}, // bl push_back
    {0xfcec, 0x90000888},  // adrp/ldr of the stream position
    {0xfcf0, 0xf9417908},
    {0xfb3c, 0xf9400268}, // stream reset: begin -> start, position
    {0xfb40, 0x90000889},
    {0xfb44, 0xf9017528},
    {0x56768, 0x90000695}, // adrp/ldr of the register
    {0x5676c, 0xf9432ea8},
    {0x39b1c, 0xd0000739}, // adrp/add of the trailer
    {0x39b20, 0x910b2339},
    {0x2c6f8, 0x17ffff74},
    {0x3ecc0, 0xa9452009}, // tool bar rebuild: ldp x9, x8, [x0, #0x50]
    {0x43fb8, 0x97ffeb42}, // ... one of the game's own calls to it
    {0x5ca58, 0x90000628}, // adrp/add/ldr of the game object (Crispr+1202e8)
    {0x5ca5c, 0x910ba108},
    {0x5ca60, 0xf9400100},
    {0x16f64, 0xb9431660}, // ldr w0, [x19, #0x314]: the money (mp.c)
    {0x3ece0, 0xf9417c0a}, // ldr x10, [x0, #0x2f8]: the truck (mp.c, map.c)
};

__attribute__((unused)) static int g_ok = -1;

// cargo_ok: the game object (money, the truck, its position) is where game.h says.
// calls_ok: the game's own functions above can be called (animals, tools): worked
// out for the Mac build only so far.
bool cargo_ok(void) {
#if defined(_WIN32)
  return game_build_known();
#elif !defined(__aarch64__)
  return false;
#else
  if (g_ok >= 0) return g_ok == 1;
  uintptr_t b = hmp_game_base();
  if (!b) return false; // not found yet: ask again later
  g_ok = 1;
  for (size_t k = 0; g_ok && k < sizeof k_check / sizeof k_check[0]; k++) {
    uint32_t w = 0;
    if (!scan_read(b + k_check[k].off, &w, 4) || w != k_check[k].word) {
      hmp_log("cargo: game build not recognised at +%x (%08x), no truck trading", k_check[k].off, w);
      g_ok = 0;
    }
  }
  return g_ok == 1;
#endif
}

static bool calls_ok(void) {
#if defined(__aarch64__)
  return cargo_ok();
#else
  return false;
#endif
}

static uint64_t at(uint32_t off) { return (uint64_t)hmp_game_base() + off; }

static uint64_t rd64(uint64_t a) {
  uint64_t v = 0;
  return scan_read(a, &v, 8) ? v : 0;
}

static int32_t rd32(uint64_t a, int32_t dflt) {
  int32_t v;
  return scan_read(a, &v, 4) ? v : dflt;
}

// A libc++ std::string (24 bytes; the top bit of the last byte marks a long one).
static void read_str(uint64_t a, char *out, size_t n) {
  uint8_t s[24], tmp[64];
  out[0] = 0;
  if (!scan_read(a, s, sizeof s)) return;
  const uint8_t *p = s;
  uint64_t len = s[23] & 0x7f;
  if (s[23] & 0x80) {
    uint64_t ptr;
    memcpy(&ptr, s, 8);
    memcpy(&len, s + 8, 8);
    if (len >= sizeof tmp) len = sizeof tmp - 1;
    if (!scan_read(ptr, tmp, len)) return;
    p = tmp;
  } else if (len > 22) {
    return;
  }
  if (len >= n) len = n - 1;
  memcpy(out, p, len);
  out[len] = 0;
}

// The trailer's animals: up to max pointers, and where its vector is. -1 unknown.
static int trailer_animals(uint64_t *out, int max, uint64_t *trailer) {
  uint64_t t = rd64(at(G_TRAILER)), v[2];
  if (!t || !scan_read(t + TR_ANIMALS, v, sizeof v)) return -1;
  if (v[1] < v[0] || (v[1] - v[0]) % 8 || (v[1] - v[0]) / 8 > 4096) return -1;
  int n = (int)((v[1] - v[0]) / 8);
  if (n > max) n = max;
  if (n && !scan_read(v[0], out, (size_t)n * 8)) return -1;
  if (trailer) *trailer = t;
  return n;
}

static uint32_t key_of(uint64_t animal) {
  uint32_t k = (uint32_t)(animal >> 4);
  return k ? k : 1;
}

static uint64_t find_animal(uint32_t key) {
  static uint64_t a[4096];
  int n = trailer_animals(a, 4096, NULL);
  for (int i = 0; i < n; i++)
    if (a[i] && key_of(a[i]) == key) return a[i];
  return 0;
}

static uint64_t record(int idx) {
  uint64_t v[2];
  if (idx < 0 || !scan_read(at(G_REGISTRY), v, sizeof v) || v[1] < v[0]) return 0;
  if ((uint64_t)idx >= (v[1] - v[0]) / REC_SIZE) return 0;
  return v[0] + (uint64_t)idx * REC_SIZE;
}

static void animal_name(uint64_t a, char *out, size_t n) {
  uint64_t r = record(rd32(a + 0x1e8, -1));
  out[0] = 0;
  if (r) read_str(r, out, n);
}

int cargo_list(CargoAnimal *out, int max) {
  if (!calls_ok()) return 0;
  uint64_t a[CARGO_MAX * 2];
  if (max > CARGO_MAX * 2) max = CARGO_MAX * 2;
  int n = trailer_animals(a, max, NULL);
  if (n < 0) return 0;
  for (int i = 0; i < n; i++) {
    CargoAnimal *c = &out[i];
    memset(c, 0, sizeof *c);
    c->key = key_of(a[i]);
    animal_name(a[i], c->name, sizeof c->name);
    char kind[6] = {0};
    scan_read(a[i] + 0x180, kind, sizeof kind);
    for (int k = 0; k < 6 && kind[k] >= ' ' && kind[k] < 127; k++) c->kind[k] = kind[k];
    int age = rd32(a[i] + 0x1ec, -1), mx = rd32(a[i] + 0x1f0, -1);
    c->age = age >= 0 && age < 255 ? (uint8_t)age : 255;
    c->max_age = mx >= 0 && mx < 255 ? (uint8_t)mx : 255;
    if (!c->name[0]) snprintf(c->name, sizeof c->name, "%s", c->kind[0] ? c->kind : "animal");
  }
  return n;
}

// ---------------------------------------------------------------- tools

static const char *k_item[ITEMS][2] = {{"lasso", "lassos"},      {"shovel", "shovels"},
                                       {"gun shot", "gun shots"}, {"fence", "fences"},
                                       {"balloon", "balloons"}};

const char *cargo_item_name(int i, int n) {
  if (i < 0 || i >= ITEMS) return "?";
  return k_item[i][n == 1 ? 0 : 1];
}

static uint64_t item_slot(int i) {
  uint64_t g = calls_ok() ? rd64(at(GAME_G)) : 0; // changing a tool needs F_TOOLBAR
  return g && i >= 0 && i < ITEMS ? g + GAME_SLOTS + 8 * (uint64_t)(i + 1) : 0;
}

int cargo_item_get(int i) {
  uint64_t s = item_slot(i);
  uint8_t v[8];
  if (!s || !scan_read(s, v, sizeof v)) return -1;
  int32_t n;
  memcpy(&n, v, 4);
  if (n < 0 || n > 99999) return -1;
  return v[5] ? n : 0; // a tool the player never had shows nothing
}

// The game builds its tool bar from the slots when a scene starts; rebuild it now,
// as the game itself does after buying or using a tool.
static void toolbar_refresh(void) {
  uint64_t g = rd64(at(GAME_G));
  if (g && calls_ok()) ((void (*)(uint64_t))at(F_TOOLBAR))(g);
}

bool cargo_item_add(int i, int delta) {
  uint64_t s = item_slot(i);
  int have = cargo_item_get(i);
  if (!s || have < 0) return false;
  int32_t n = have + delta < 0 ? 0 : have + delta;
  uint8_t *p = (uint8_t *)s;
  memcpy(p, &n, 4);
  if (delta > 0) p[5] = 1;
  toolbar_refresh();
  return true;
}

bool cargo_item_forget(int i) {
  uint64_t s = item_slot(i);
  if (!s || cargo_item_get(i) < 0) return false;
  memset((uint8_t *)s, 0, 4);
  ((uint8_t *)s)[5] = 0;
  toolbar_refresh();
  return true;
}

// ---------------------------------------------------------------- animals

typedef struct __attribute__((packed)) {
  uint32_t magic;
  char name[24];
  uint8_t rec[0x30]; // the record's bytes 0x30 .. 0x60 (flags, parents, results)
  uint16_t len;      // the game's save of the animal follows
} PackHdr;

typedef void (*AnimalFn)(void *animal);
typedef int (*RegAddFn)(int flag, int a34, int a54, int parent1, int parent2);
typedef void (*RegNameFn)(int idx, const void *std_string);
typedef void (*PushFn)(void *vec, void *const *value);

enum { SCRATCH = 1 << 16 };

int cargo_pack(uint32_t key, uint8_t *buf, int cap) {
  if (!calls_ok() || cap < (int)sizeof(PackHdr)) return -1;
  uint64_t a = find_animal(key);
  if (!a) return -1;
  PackHdr h;
  memset(&h, 0, sizeof h);
  h.magic = PACK_MAGIC;
  animal_name(a, h.name, sizeof h.name);
  uint64_t r = record(rd32(a + 0x1e8, -1));
  if (!r || !scan_read(r + 0x30, h.rec, sizeof h.rec)) { // no record: as the game makes one
    memset(h.rec, 0, sizeof h.rec);
    int32_t none = -1;
    memcpy(h.rec + 0x24, &none, 4);
  }
  uint8_t *s = malloc(SCRATCH);
  if (!s) return -1;
  uint64_t *st = (uint64_t *)at(G_STREAM), saved[5];
  memcpy(saved, st, sizeof saved);
  st[0] = st[3] = st[4] = (uint64_t)s;
  st[1] = st[2] = (uint64_t)s + SCRATCH;
  ((AnimalFn)at(F_SAVE))((void *)a);
  uint64_t len = st[4] - st[3];
  bool moved = st[0] != (uint64_t)s; // the game grew the buffer (it never should)
  if (moved) free((void *)st[0]);    // ... and freed ours
  memcpy(st, saved, sizeof saved);
  int total = (int)sizeof h + (int)len;
  if (moved || len == 0 || len > 0xffff || total > cap) {
    hmp_log("cargo: could not pack %s (%llu bytes%s)", h.name, (unsigned long long)len, moved ? ", moved" : "");
    if (!moved) free(s);
    return -1;
  }
  h.len = (uint16_t)len;
  memcpy(buf, &h, sizeof h);
  memcpy(buf + sizeof h, s, len);
  free(s);
  return total;
}

bool cargo_remove(uint32_t key) {
  uint64_t t, a[4096];
  int n = calls_ok() ? trailer_animals(a, 4096, &t) : -1;
  int i = 0;
  while (i < n && !(a[i] && key_of(a[i]) == key)) i++;
  if (n <= 0 || i >= n) return false;
  uint64_t gone = a[i];
  uint64_t *vec = (uint64_t *)(t + TR_ANIMALS);
  uint64_t *b = (uint64_t *)vec[0];
  memmove(b + i, b + i + 1, (size_t)(n - i - 1) * 8);
  vec[1] -= 8;
  uint64_t *p138 = (uint64_t *)(t + 0x138), *p150 = (uint64_t *)(t + 0x150);
  if (*p138 == gone) *p138 = 0;
  if (*p150 == gone) *p150 = 0;
  int32_t *ix[2] = {(int32_t *)(t + 0x164), (int32_t *)(t + 0x168)};
  for (int k = 0; k < 2; k++) {
    if (*ix[k] == i) *ix[k] = -1;
    else if (*ix[k] > i) (*ix[k])--;
  }
  char name[24];
  animal_name(gone, name, sizeof name);
  hmp_log("cargo: %s left the trailer", name);
  return true; // the object itself is kept: something may still point at it
}

bool cargo_unpack(const uint8_t *buf, int len, char name[16]) {
  PackHdr h;
  if (name) name[0] = 0;
  if (!calls_ok() || len < (int)sizeof h) return false;
  memcpy(&h, buf, sizeof h);
  if (h.magic != PACK_MAGIC || (int)sizeof h + h.len != len || !h.len) return false;
  h.name[sizeof h.name - 1] = 0;
  uint64_t t = rd64(at(G_TRAILER));
  if (!t) return false;
  uint8_t *s = malloc(h.len);
  void *an = malloc(ANIMAL_SIZE);
  if (!s || !an) {
    free(s);
    free(an);
    return false;
  }
  memcpy(s, buf + sizeof h, h.len);
  uint64_t *st = (uint64_t *)at(G_STREAM), saved[5];
  memcpy(saved, st, sizeof saved);
  st[0] = st[3] = st[4] = (uint64_t)s;
  st[1] = st[2] = (uint64_t)s + h.len;
  ((AnimalFn)at(F_ANIMAL))(an);
  ((AnimalFn)at(F_LOAD))(an);
  uint64_t used = st[4] - st[3];
  memcpy(st, saved, sizeof saved);
  free(s);
  // (On failure the half-made animal is not freed: it went through the game's
  // constructor and load, which may have handed parts of it to other game objects, so
  // freeing it could crash the game later. 1 KB, in a case that should not happen.)
  if (used != h.len) { // not the same format: keep the half-made animal out of the game
    hmp_log("cargo: %s did not load (%llu of %u bytes)", h.name, (unsigned long long)used, h.len);
    return false;
  }
  int32_t flag = h.rec[0], a34, a54;
  memcpy(&a34, h.rec + 0x04, 4);
  memcpy(&a54, h.rec + 0x24, 4);
  int idx = ((RegAddFn)at(F_REG_ADD))(flag, a34, a54, -1, -1);
  uint64_t r = record(idx);
  if (r) {
    memcpy((uint8_t *)r + 0x40, h.rec + 0x10, 0x14); // results (not the parents, who
    memcpy((uint8_t *)r + 0x58, h.rec + 0x28, 0x08); // are in the giver's register)
    uint8_t str[24] = {0};
    size_t nl = strnlen(h.name, 15);
    memcpy(str, h.name, nl);
    str[23] = (uint8_t)nl;
    ((RegNameFn)at(F_REG_NAME))(idx, str);
  }
  *(int32_t *)((uint8_t *)an + 0x1e8) = r ? idx : -1;
  ((PushFn)at(F_PUSH))((void *)(t + TR_ANIMALS), &an);
  if (name) snprintf(name, 16, "%s", h.name);
  hmp_log("cargo: %s is in the trailer now (record %d, %u bytes)", h.name, idx, h.len);
  return true;
}
