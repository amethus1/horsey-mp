// A tiny test harness for the mod's pure logic (run with `make test`).
// No game, no SDL window: tests/stubs.c stands in for SDL3, hook.c and the network.
#pragma once
#include <stdint.h>
#include <stdio.h>

extern int t_checks, t_failures;

#define CHECK(cond)                                                                     \
  do {                                                                                  \
    t_checks++;                                                                         \
    if (!(cond)) {                                                                      \
      t_failures++;                                                                     \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
    }                                                                                   \
  } while (0)

#define CHECK_EQ_INT(a, b)                                                              \
  do {                                                                                  \
    long long _a = (long long)(a), _b = (long long)(b);                                 \
    t_checks++;                                                                         \
    if (_a != _b) {                                                                     \
      t_failures++;                                                                     \
      fprintf(stderr, "FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
              #b, _a, _b);                                                              \
    }                                                                                   \
  } while (0)

// Deterministic random numbers (xorshift64*), seeded from HMP_FUZZ_SEED.
uint64_t t_rand(void);
static inline uint32_t t_below(uint32_t n) { return n ? (uint32_t)(t_rand() % n) : 0; }
static inline float t_unit(void) { return (float)(t_rand() >> 40) / (float)(1 << 24); }
void t_fill(void *p, size_t n);
// Fuzz iterations per decoder (HMP_FUZZ_ITERS, default 20000).
int t_fuzz_iters(void);

// stubs.c: the clock the mod reads through SDL_GetTicksNS
extern uint64_t t_ticks_ns;
// stubs.c: the network stand-in. Packets queued here come out of net_recv, from
// t_net_from; net_send only counts.
void t_net_push(const void *data, int len);
extern int t_net_sent;
extern uint32_t t_net_from_ip;
extern uint16_t t_net_from_port;
// Games nearby: the last note net_beacon sent, and notes for net_find_recv.
extern uint8_t t_beacon[256];
extern int t_beacon_len, t_find_open;
void t_find_push(const void *data, int len, uint32_t ip, uint16_t port);

// test_codes.c: the game's save of a common horse, as the game writes it. Returns its length.
int t_horse_save(uint8_t *p);

void test_race(void);
void test_map(void);
void test_mp(void);
void test_genes(void);
void test_codes(void);
void test_worldmap(void);
