// Runs every test group; exits non-zero on any failure.
#include "test.h"

#include <stdlib.h>
#include <string.h>

int t_checks, t_failures;
static uint64_t g_rng = 0x9e3779b97f4a7c15ull;

uint64_t t_rand(void) {
  g_rng ^= g_rng >> 12;
  g_rng ^= g_rng << 25;
  g_rng ^= g_rng >> 27;
  return g_rng * 2685821657736338717ull;
}

void t_fill(void *p, size_t n) {
  uint8_t *b = p;
  for (size_t i = 0; i < n; i++) b[i] = (uint8_t)t_rand();
}

int t_fuzz_iters(void) {
  const char *s = getenv("HMP_FUZZ_ITERS");
  int n = s ? atoi(s) : 0;
  return n > 0 ? n : 20000;
}

int main(void) {
  const char *seed = getenv("HMP_FUZZ_SEED");
  if (seed && *seed) g_rng = strtoull(seed, NULL, 0) | 1;
  printf("seed 0x%llx, %d fuzz iterations per decoder\n", (unsigned long long)g_rng, t_fuzz_iters());
  struct {
    const char *name;
    void (*fn)(void);
  } groups[] = {{"race", test_race}, {"map", test_map}, {"mp", test_mp}, {"genes", test_genes}, {"codes", test_codes}, {"worldmap", test_worldmap}};
  for (size_t i = 0; i < sizeof groups / sizeof groups[0]; i++) {
    int before = t_failures, checks = t_checks;
    groups[i].fn();
    printf("%-5s %6d checks, %d failed\n", groups[i].name, t_checks - checks, t_failures - before);
  }
  if (t_failures) printf("FAILED: %d of %d checks\n", t_failures, t_checks);
  else printf("ok: all %d checks passed\n", t_checks);
  return t_failures ? 1 : 0;
}
