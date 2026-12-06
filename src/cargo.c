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
#include "genes.h"
#include "hmp.h"
#include "horsecode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uintptr_t hmp_game_base(void); // hook.c

#if defined(_WIN32)
// The Windows build (Horsey.exe, x64, MSVC): the same objects, found the same way.
// Its std::string is 32 bytes (libc++'s is 24), so a record is 0x10 longer and its
// fields after the two strings sit 0x10 further on; an animal's and the trailer's
// fields after their first string sit 0x10 further on too (the kind string at +0x188
// starts 8 later). The stream keeps its start and position first, then the vector.
#define G_TRAILER 0x4613f0
#define G_REGISTRY 0x45fe70
#define G_STREAM 0x439578 // start, position, then begin, end, cap
#define S_BEGIN 2
#define S_END 3
#define S_CAP 4
#define S_START 0
#define S_POS 1
#define F_SAVE 0x7c520
#define F_LOAD 0x7c860
#define F_ANIMAL 0xcce60   // constructor (returns the animal)
#define F_REG_ADD 0xeaa60  // (flag, +0x44, +0x64, parent, parent) -> index
#define F_REG_NAME 0xead70 // (index, const std::string *)
#define F_TOOLBAR 0x1439e0 // rebuilds the tool buttons (leaf, game object in rcx)
#define F_NEW 0x308cc0     // operator new
#define F_ALLOC 0x28ed0    // the standard allocator's allocate (32-byte aligned when large)
#define F_DELETE 0x308cfc  // operator delete (pointer, size)
#define ANIMAL_SIZE 0x498
#define REC_SIZE 0x88
#define REC_WIN 0x40 // the record's flags, parents and results: 0x30 bytes from here
#define TR_ANIMALS 0x130
#define TR_PICK1 0x148 // pointers at animals in it (or nothing)
#define TR_PICK2 0x160
#define TR_INDEX1 0x174 // indexes into it (-1 none)
#define TR_INDEX2 0x178
#define AN_KIND 0x188
#define AN_RECORD 0x1f8
#define AN_AGE 0x1fc
#define AN_MAX_AGE 0x200
#define AN_FLAGS 0x204 // bytes: +1 hungry, +2 tired
#define AN_GENES 0x2b8 // two copies of 240 genes, the second at +0xf0 (the load at +7c860
                       // unpacks them there: +7a980)
#else
#define G_TRAILER 0x11f2c8
#define G_REGISTRY 0x126658
#define G_STREAM 0x11f2d0 // begin, end, cap, start, position: five words in a row
#define S_BEGIN 0
#define S_END 1
#define S_CAP 2
#define S_START 3
#define S_POS 4
#define F_SAVE 0x16160
#define F_LOAD 0x16394
#define F_ANIMAL 0x2c6f8
#define F_REG_ADD 0x563f8
#define F_REG_NAME 0x56748
#define F_PUSH 0x3380
#define F_TOOLBAR 0x3ecc0 // rebuilds the tool buttons from the item slots (leaf, game object in x0)
#define ANIMAL_SIZE 0x480
#define REC_SIZE 0x78
#define REC_WIN 0x30
#define TR_ANIMALS 0x120
#define TR_PICK1 0x138
#define TR_PICK2 0x150
#define TR_INDEX1 0x164
#define TR_INDEX2 0x168
#define AN_KIND 0x180
#define AN_RECORD 0x1e8
#define AN_AGE 0x1ec
#define AN_MAX_AGE 0x1f0
#define AN_FLAGS 0x1f4 // bytes: +1 hungry, +2 tired
#define AN_GENES 0x2a0 // two copies of 240 genes, the second at +0xf0 (the load at +16394
                       // unpacks them there: +160bc)
#define G_VERSION 0x1202e0 // the save format being read (i32): the loader reads by it
#endif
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
    {0x164b8, 0x910b8108}, // the animal load: add x8, x8, #0x2e0 (the save format, G_VERSION)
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
#if defined(__aarch64__) || defined(_WIN32)
  return cargo_ok();
#else
  return false;
#endif
}

static uint64_t at(uint32_t off) { return (uint64_t)hmp_game_base() + off; }

// Memory the game may free or grow (the stream's buffer, an animal, the trailer's
// vector) comes from the game's own allocator, so that the game can let go of it.
#if defined(_WIN32)
static void *game_alloc(size_t n) { return ((void *(*)(size_t))at(F_ALLOC))(n); }
static void game_free(void *p, size_t n) {
  if (!p) return;
  if (n >= 0x1000) { // as the standard allocator does: the real block is noted before
    p = ((void **)p)[-1];
    n += 0x27;
  }
  ((void (*)(void *, size_t))at(F_DELETE))(p, n);
}
static void *animal_alloc(void) { return ((void *(*)(size_t))at(F_NEW))(ANIMAL_SIZE); }
#else
static void *game_alloc(size_t n) { return malloc(n); }
static void game_free(void *p, size_t n) {
  (void)n;
  free(p);
}
static void *animal_alloc(void) { return malloc(ANIMAL_SIZE); }
#endif

// vector<Animal *>::push_back
static void push_animal(uint64_t *vec, void *an) {
#if defined(_WIN32)
  uint64_t *b = (uint64_t *)vec[0], *e = (uint64_t *)vec[1], *c = (uint64_t *)vec[2];
  if (e < c) {
    *e = (uint64_t)an;
    vec[1] += 8;
    return;
  }
  size_t n = (size_t)(e - b), cap = (size_t)(c - b), want = cap ? cap + cap / 2 : 4;
  if (want < n + 1) want = n + 1;
  uint64_t *nb = game_alloc(want * 8);
  if (n) memcpy(nb, b, n * 8);
  nb[n] = (uint64_t)an;
  game_free(b, cap * 8);
  vec[0] = (uint64_t)nb;
  vec[1] = (uint64_t)(nb + n + 1);
  vec[2] = (uint64_t)(nb + want);
#else
  typedef void (*PushFn)(void *vec, void *const *value);
  ((PushFn)at(F_PUSH))(vec, &an);
#endif
}

static uint64_t rd64(uint64_t a) {
  uint64_t v = 0;
  return scan_read(a, &v, 8) ? v : 0;
}

static int32_t rd32(uint64_t a, int32_t dflt) {
  int32_t v;
  return scan_read(a, &v, 4) ? v : dflt;
}

#if defined(_WIN32)
// An MSVC std::string (32 bytes: the text or a pointer to it, its size, its capacity;
// the text is inside while the capacity is 15).
static void read_str(uint64_t a, char *out, size_t n) {
  uint8_t s[32], tmp[64];
  out[0] = 0;
  if (!scan_read(a, s, sizeof s)) return;
  uint64_t len, cap;
  memcpy(&len, s + 16, 8);
  memcpy(&cap, s + 24, 8);
  const uint8_t *p = s;
  if (len > cap) return;
  if (cap > 15) {
    uint64_t ptr;
    memcpy(&ptr, s, 8);
    if (len >= sizeof tmp) len = sizeof tmp - 1;
    if (!scan_read(ptr, tmp, len)) return;
    p = tmp;
  }
  if (len >= n) len = n - 1;
  memcpy(out, p, len);
  out[len] = 0;
}
#else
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
#endif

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
  uint64_t r = record(rd32(a + AN_RECORD, -1));
  out[0] = 0;
  if (r) read_str(r, out, n);
}

// What the panel shows of one animal object.
static void fill_animal(uint64_t a, CargoAnimal *c) {
  memset(c, 0, sizeof *c);
  c->key = key_of(a);
  animal_name(a, c->name, sizeof c->name);
  char kind[6] = {0};
  scan_read(a + AN_KIND, kind, sizeof kind);
  for (int k = 0; k < 6 && kind[k] >= ' ' && kind[k] < 127; k++) c->kind[k] = kind[k];
  int age = rd32(a + AN_AGE, -1), mx = rd32(a + AN_MAX_AGE, -1);
  c->age = age >= 0 && age < 255 ? (uint8_t)age : 255;
  c->max_age = mx >= 0 && mx < 255 ? (uint8_t)mx : 255;
  if (!c->name[0]) snprintf(c->name, sizeof c->name, "%s", c->kind[0] ? c->kind : "animal");
  uint8_t ga[GENES_N], gb[GENES_N];
  if (genes_ready() && cargo_genes(a, ga, gb)) genes_card(ga, gb, c->genes);
}

bool cargo_animal(uint64_t animal, CargoAnimal *out, bool *hungry, bool *tired) {
  if (!calls_ok() || !animal) return false;
  char kind[6] = {0};
  if (!scan_read(animal + AN_KIND, kind, sizeof kind) || kind[0] < 'A' || kind[0] > 'Z') return false;
  fill_animal(animal, out);
  uint8_t f[4] = {0};
  scan_read(animal + AN_FLAGS, f, sizeof f);
  *hungry = f[1] != 0, *tired = f[2] != 0;
  return out->kind[0] != 0;
}

int cargo_list(CargoAnimal *out, int max) {
  if (!calls_ok()) return 0;
  uint64_t a[CARGO_MAX * 2];
  if (max > CARGO_MAX * 2) max = CARGO_MAX * 2;
  int n = trailer_animals(a, max, NULL);
  if (n < 0) return 0;
  for (int i = 0; i < n; i++) fill_animal(a[i], &out[i]);
  return n;
}

bool cargo_genes(uint64_t animal, uint8_t copy_a[240], uint8_t copy_b[240]) {
#if defined(AN_GENES)
  uint8_t g[2 * GENES_N];
  if (!cargo_ok() || !animal || !scan_read(animal + AN_GENES, g, sizeof g)) return false;
  for (int i = 0; i < 2 * GENES_N; i++)
    if (g[i] > 3) return false; // not genes
  memcpy(copy_a, g, GENES_N);
  memcpy(copy_b, g + GENES_N, GENES_N);
  return true;
#else
  (void)animal, (void)copy_a, (void)copy_b;
  return false;
#endif
}

uint32_t cargo_dna(uint32_t key) {
  uint8_t a[GENES_N], b[GENES_N];
  if (!cargo_genes(find_animal(key), a, b)) return 0;
  uint32_t h = 2166136261u; // FNV-1a
  for (int i = 0; i < GENES_N; i++) h = (h ^ a[i]) * 16777619u;
  for (int i = 0; i < GENES_N; i++) h = (h ^ b[i]) * 16777619u;
  return h ? h : 1;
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
  uint8_t rec[0x30]; // the record's flags, parents and results (0x30 bytes from REC_WIN)
  uint16_t len;      // the game's save of the animal follows
} PackHdr;

typedef void (*AnimalFn)(void *animal);
typedef int (*RegAddFn)(int flag, int a34, int a54, int parent1, int parent2);
typedef void (*RegNameFn)(int idx, const void *std_string);

enum { SCRATCH = 1 << 16 };

// The stream's five words, by what they are (their order differs between builds).
static void stream_set(uint64_t *st, uint8_t *buf, size_t len) {
  st[S_BEGIN] = st[S_START] = st[S_POS] = (uint64_t)buf;
  st[S_END] = st[S_CAP] = (uint64_t)buf + len;
}

static int pack_object(uint64_t a, uint8_t *buf, int cap) {
  if (!calls_ok() || cap < (int)sizeof(PackHdr) || !a) return -1;
  PackHdr h;
  memset(&h, 0, sizeof h);
  h.magic = PACK_MAGIC;
  animal_name(a, h.name, sizeof h.name);
  uint64_t r = record(rd32(a + AN_RECORD, -1));
  if (!r || !scan_read(r + REC_WIN, h.rec, sizeof h.rec)) { // no record: as the game makes one
    memset(h.rec, 0, sizeof h.rec);
    int32_t none = -1;
    memcpy(h.rec + 0x24, &none, 4);
  }
  uint8_t *s = game_alloc(SCRATCH);
  if (!s) return -1;
  uint64_t *st = (uint64_t *)at(G_STREAM), saved[5];
  memcpy(saved, st, sizeof saved);
  stream_set(st, s, SCRATCH);
  ((AnimalFn)at(F_SAVE))((void *)a);
  uint64_t len = st[S_POS] - st[S_START];
  bool moved = st[S_BEGIN] != (uint64_t)s; // the game grew the buffer (it never should)
  if (moved) game_free((void *)st[S_BEGIN], st[S_CAP] - st[S_BEGIN]); // ... and freed ours
  memcpy(st, saved, sizeof saved);
  int total = (int)sizeof h + (int)len;
  if (moved || len == 0 || len > 0xffff || total > cap) {
    hmp_log("cargo: could not pack %s (%llu bytes%s)", h.name, (unsigned long long)len, moved ? ", moved" : "");
    if (!moved) game_free(s, SCRATCH);
    return -1;
  }
  h.len = (uint16_t)len;
  memcpy(buf, &h, sizeof h);
  memcpy(buf + sizeof h, s, len);
  game_free(s, SCRATCH);
  return total;
}

int cargo_pack(uint32_t key, uint8_t *buf, int cap) { return pack_object(find_animal(key), buf, cap); }

static uint64_t find_anywhere(uint32_t key);

int cargo_save_of(uint32_t key, char name[16], uint8_t *game, int cap) {
  static uint8_t b[sizeof(PackHdr) + HORSE_GAME_MAX];
  int n = pack_object(find_anywhere(key), b, (int)sizeof b);
  PackHdr h;
  if (n <= (int)sizeof h) return 0;
  memcpy(&h, b, sizeof h);
  if (h.len > cap) return 0;
  memcpy(game, b + sizeof h, h.len);
  snprintf(name, 16, "%.15s", h.name);
  return h.len;
}

// The save format the loader reads now (horsecode.h): version 8 and later.
static bool format_ok(void) {
#if defined(G_VERSION)
  int32_t v = rd32(at(G_VERSION), -1);
  if (v < 8 || v > 100) hmp_log("cargo: save format %d, not the one horse codes are read for", v);
  return v >= 8 && v <= 100;
#else
  return true;
#endif
}

bool cargo_import(const char *name, const uint8_t *game, int len, char out_name[16], char *why, size_t why_n) {
  if (out_name) out_name[0] = 0;
  if (!horse_check(game, len, why, why_n)) return false;
  if (!calls_ok() || !format_ok() || !rd64(at(G_TRAILER))) {
    snprintf(why, why_n, "this game build cannot take animals");
    return false;
  }
  static uint8_t b[sizeof(PackHdr) + HORSE_GAME_MAX];
  PackHdr h;
  memset(&h, 0, sizeof h);
  h.magic = PACK_MAGIC;
  snprintf(h.name, sizeof h.name, "%.15s", name && *name ? name : "Horse");
  int32_t none = -1; // a record as the game makes one (no results, no parents)
  memcpy(h.rec + 0x24, &none, 4);
  h.len = (uint16_t)len;
  memcpy(b, &h, sizeof h);
  memcpy(b + sizeof h, game, (size_t)len);
  if (!cargo_unpack(b, (int)sizeof h + len, out_name)) {
    snprintf(why, why_n, "the game did not take it");
    return false;
  }
  // the genes make the kind: a person or a car does not ride in a trailer
  uint64_t a[4096];
  int n = trailer_animals(a, 4096, NULL);
  char kind[7] = {0};
  if (n > 0 && a[n - 1]) scan_read(a[n - 1] + AN_KIND, kind, 6);
  if (n > 0 && a[n - 1] && (!strcmp(kind, "SmartH") || !strcmp(kind, "Car"))) {
    cargo_remove(key_of(a[n - 1]));
    snprintf(why, why_n, "that is not an animal (%s)", !strcmp(kind, "Car") ? "a car" : "a person");
    return false;
  }
  return true;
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
  uint64_t *pick1 = (uint64_t *)(t + TR_PICK1), *pick2 = (uint64_t *)(t + TR_PICK2);
  if (*pick1 == gone) *pick1 = 0;
  if (*pick2 == gone) *pick2 = 0;
  int32_t *ix[2] = {(int32_t *)(t + TR_INDEX1), (int32_t *)(t + TR_INDEX2)};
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
  uint8_t *s = game_alloc(h.len);
  void *an = animal_alloc();
  if (!s || !an) { // (the game's allocator throws rather than fail; this is for malloc)
    game_free(s, h.len);
    return false;
  }
  memcpy(s, buf + sizeof h, h.len);
  uint64_t *st = (uint64_t *)at(G_STREAM), saved[5];
  memcpy(saved, st, sizeof saved);
  stream_set(st, s, h.len);
  ((AnimalFn)at(F_ANIMAL))(an);
  ((AnimalFn)at(F_LOAD))(an);
  uint64_t used = st[S_POS] - st[S_START];
  memcpy(st, saved, sizeof saved);
  game_free(s, h.len);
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
    memcpy((uint8_t *)r + REC_WIN + 0x10, h.rec + 0x10, 0x14); // results (not the parents,
    memcpy((uint8_t *)r + REC_WIN + 0x28, h.rec + 0x28, 0x08); // who are in the giver's register)
    size_t nl = strnlen(h.name, 15);
#if defined(_WIN32)
    uint8_t str[32] = {0}; // MSVC: the text inside, its size, capacity 15
    memcpy(str, h.name, nl);
    uint64_t sz = nl, cp = 15;
    memcpy(str + 16, &sz, 8);
    memcpy(str + 24, &cp, 8);
#else
    uint8_t str[24] = {0}; // libc++: the text inside, its size in the last byte
    memcpy(str, h.name, nl);
    str[23] = (uint8_t)nl;
#endif
    ((RegNameFn)at(F_REG_NAME))(idx, str);
  }
  *(int32_t *)((uint8_t *)an + AN_RECORD) = r ? idx : -1;
  push_animal((uint64_t *)(t + TR_ANIMALS), an);
  if (name) snprintf(name, 16, "%s", h.name);
  hmp_log("cargo: %s is in the trailer now (record %d, %u bytes)", h.name, idx, h.len);
  return true;
}

// ---------------------------------------------------------------- locations

// Where the player is, and taking them somewhere:
//   game+0x254   the location they are in (i32): -1 the map, else an index into...
//   game+0x448 -> the game's locations: an array of pointers (null: not in this
//                 save), each a location object with its place on the map at +0xc
//                 (x, y floats) and its name at +0x18 (std::string, "Race Track").
//   +3b1a0       enter location (game, index, bool from the save): what the game
//                 calls when the truck reaches a building on the map.
// (Mac offsets; Windows below.) On the Mac its own instruction checks, so a different
// build turns off only this; on Windows the build check (game_build_known).
#if defined(_WIN32)
#define G_SCENE 0x264
#define G_LOCS 0x458
#define F_ENTER 0x143f20 // (game, index, bool): stores the index at +0x264 (+144310)
#define LOC_XY 0xc
#define LOC_NAME 0x18
#define LOC_ANIMALS 0x130 // as in the Trailer (a location's save at +7aa10 writes it)
#define LOCS_MAX 40
static bool scene_ok(void) { return game_build_known(); }
#elif defined(__aarch64__)
#define G_SCENE 0x254
#define G_LOCS 0x448
#define F_ENTER 0x3b1a0
#define LOC_XY 0xc
#define LOC_NAME 0x18
#define LOC_ANIMALS 0x120 // vector<Animal*>: the animals there (as in the Trailer)
#define LOCS_MAX 40 // the ids seen go up to 39
static const struct {
  uint32_t off, word;
} k_scene_check[] = {
    {0x3b1a0, 0xd10203ff}, // enter location: sub sp, sp, #0x80
    {0x3b1b8, 0xf9422408}, // ... ldr x8, [x0, #0x448]: the locations
    {0x3b46c, 0xb9025674}, // ... str w20, [x19, #0x254]: now in it
    {0x16f64, 0xb9431660}, // the game object as cargo_ok knows it (money)
};
static int g_scene_ok = -1;

static bool scene_ok(void) {
  if (g_scene_ok >= 0) return g_scene_ok == 1;
  uintptr_t b = hmp_game_base();
  if (!b) return false;
  g_scene_ok = 1;
  for (size_t k = 0; g_scene_ok && k < sizeof k_scene_check / sizeof k_scene_check[0]; k++) {
    uint32_t w = 0;
    if (!scan_read(b + k_scene_check[k].off, &w, 4) || w != k_scene_check[k].word) {
      hmp_log("scene: game build not recognised at +%x (%08x), no locations", k_scene_check[k].off, w);
      g_scene_ok = 0;
    }
  }
  return g_scene_ok == 1;
}
#endif

#if defined(G_SCENE)
static uint64_t scene_loc(int id) {
  if (id < 0 || id >= LOCS_MAX) return 0;
  uint64_t g = rd64(at(GAME_G));
  uint64_t arr = g ? rd64(g + G_LOCS) : 0;
  return arr ? rd64(arr + 8 * (uint64_t)id) : 0;
}

int game_scene(void) {
  if (!scene_ok()) return GAME_SCENE_UNKNOWN;
  uint64_t g = rd64(at(GAME_G));
  if (!g) return GAME_SCENE_UNKNOWN;
  int32_t id = rd32(g + G_SCENE, GAME_SCENE_UNKNOWN - 1);
  return id >= -1 && id < LOCS_MAX ? id : GAME_SCENE_UNKNOWN;
}

bool game_scene_name(int id, char *out, size_t n) {
  if (!n) return false;
  out[0] = 0;
  uint64_t loc = scene_ok() ? scene_loc(id) : 0;
  if (!loc) return false;
  char buf[48];
  read_str(loc + LOC_NAME, buf, sizeof buf); // libc++'s string on the Mac, MSVC's on Windows
  for (char *c = buf; *c; c++)
    if ((unsigned char)*c < 32 || (unsigned char)*c > 126) return false;
  snprintf(out, n, "%s", buf);
  return out[0] != 0;
}

bool game_scene_xy(int id, float *x, float *y) {
  uint64_t loc = scene_ok() ? scene_loc(id) : 0;
  float v[2];
  if (!loc || !scan_read(loc + LOC_XY, v, sizeof v) || !(v[0] > 0) || !(v[1] > 0)) return false;
  *x = v[0];
  *y = v[1];
  return true;
}

int game_scene_find(const char *name) {
  char nm[48];
  for (int id = 0; id < LOCS_MAX; id++)
    if (game_scene_name(id, nm, sizeof nm) && !strcmp(nm, name)) return id;
  return -1;
}

int game_care_animals(uint64_t *out, int max) {
  int n = 0;
  if (!scene_ok() || max <= 0) return 0;
  uint64_t lists[2] = {rd64(at(G_TRAILER)) ? rd64(at(G_TRAILER)) + TR_ANIMALS : 0, 0};
  int here = game_scene();
  uint64_t loc = here >= 0 ? scene_loc(here) : 0;
  if (loc) lists[1] = loc + LOC_ANIMALS;
  for (int l = 0; l < 2; l++) {
    uint64_t b = lists[l] ? rd64(lists[l]) : 0, e = lists[l] ? rd64(lists[l] + 8) : 0;
    if (!b || e < b || (e - b) % 8 || (e - b) / 8 > 64) continue; // not a list we know
    for (uint64_t p = b; p < e && n < max; p += 8) {
      uint64_t a = rd64(p);
      if (a) out[n++] = a;
    }
  }
  return n;
}

int cargo_roster(RosterAnimal *out, int max) {
  int n = 0;
  if (!calls_ok() || max <= 0) return 0;
  uint64_t t = rd64(at(G_TRAILER));
  for (int place = -1; place < LOCS_MAX && n < max; place++) {
    uint64_t loc = place < 0 ? 0 : scene_ok() ? scene_loc(place) : 0;
    uint64_t list = place < 0 ? (t ? t + TR_ANIMALS : 0) : loc ? loc + LOC_ANIMALS : 0;
    uint64_t b = list ? rd64(list) : 0, e = list ? rd64(list + 8) : 0;
    if (!b || e < b || (e - b) % 8 || (e - b) / 8 > 256) continue; // empty, or not a list we know
    // Someone else's: a place a person lives in ("SmartHuman": the owner and their
    // horses), and the Race Track's entrants (copies of the neighbours' horses).
    char nm[48];
    bool theirs = place >= 0 && game_scene_name(place, nm, sizeof nm) && !strcmp(nm, "Race Track");
    for (uint64_t p = b; p < e && !theirs; p += 8) {
      char kind[6] = {0};
      uint64_t a = rd64(p);
      theirs = a && scan_read(a + AN_KIND, kind, sizeof kind) && !memcmp(kind, "SmartH", 6);
    }
    for (uint64_t p = b; p < e && n < max; p += 8) {
      uint64_t a = rd64(p);
      if (!a) continue;
      fill_animal(a, &out[n].a);
      out[n].mine = !theirs;
      out[n++].place = place;
    }
  }
  return n;
}

static uint64_t find_anywhere(uint32_t key) {
  uint64_t a = find_animal(key);
  for (int place = 0; !a && place < LOCS_MAX; place++) {
    uint64_t loc = scene_ok() ? scene_loc(place) : 0;
    uint64_t b = loc ? rd64(loc + LOC_ANIMALS) : 0, e = loc ? rd64(loc + LOC_ANIMALS + 8) : 0;
    if (!b || e < b || (e - b) % 8 || (e - b) / 8 > 256) continue;
    for (uint64_t p = b; p < e && !a; p += 8) {
      uint64_t x = rd64(p);
      if (x && key_of(x) == key) a = x;
    }
  }
  return a;
}

bool game_enter_scene(int id) {
  if (game_scene() != -1 || !scene_loc(id)) return false; // from the map, to a place it has
  uint64_t g = rd64(at(GAME_G));
  hmp_log("scene: entering location %d", id);
  ((void (*)(uint64_t, int32_t, bool))at(F_ENTER))(g, id, false);
  return true;
}
#else
static uint64_t find_anywhere(uint32_t key) { return find_animal(key); }
int game_scene(void) { return GAME_SCENE_UNKNOWN; }
bool game_scene_name(int id, char *out, size_t n) {
  (void)id;
  if (n) out[0] = 0;
  return false;
}
bool game_scene_xy(int id, float *x, float *y) {
  (void)id, (void)x, (void)y;
  return false;
}
int game_scene_find(const char *name) {
  (void)name;
  return -1;
}
int game_care_animals(uint64_t *out, int max) {
  (void)out, (void)max;
  return 0;
}
int cargo_roster(RosterAnimal *out, int max) {
  CargoAnimal c[CARGO_MAX];
  int n = cargo_list(c, max < CARGO_MAX ? max : CARGO_MAX);
  for (int i = 0; i < n; i++) out[i].a = c[i], out[i].place = -1, out[i].mine = true;
  return n;
}
bool game_enter_scene(int id) {
  (void)id;
  return false;
}
#endif
