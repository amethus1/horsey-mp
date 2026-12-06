// A developer memory scanner that runs inside the game, used to find where the
// game keeps things we need (the truck's position, race state, horses).
//
//   scan start [f32|f64|i32|all]   snapshot every writable region of the game
//   scan unchanged | changed | increased | decreased | refresh (just re-read values)
//   scan delta D [TOL]             keep values that moved by D (+-TOL) since last pass
//   scan equal V [TOL]             keep values equal to V (+-TOL)
//   scan range LO HI               keep values within [LO, HI]
//   scan list [N]                  write survivors to HMP_HOME/scan.txt
//   scan ptrs ADDR [RANGE]         find 8-byte pointers to ADDR-RANGE..ADDR (to locate
//                                  the object that holds ADDR and a stable path to it)
//   peek ADDR [BYTES]              log memory at ADDR as hex, f32 and pointers
//   watch ADDR TYPE [LABEL]        show a live value on the overlay ("overlay 1"; TYPE f32|f64|i32|u64)
//   poke ADDR TYPE VALUE           write a value (TYPE f32|i32), for testing what it does
//
// ADDR is hex ("76c93a4f28") or a pointer path that survives restarts:
//   "Crispr+1202e8,2f8,28" = start at the game image + 0x1202e8, then for each
//   further offset read the 8-byte pointer there and add the offset.
//   unwatch                        remove all watches
//
// Each pass compares the value now with the value at the previous pass. Memory is
// read through the system (plat_read_mem), so a freed address gives an error, never a
// crash.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // dladdr, process_vm_readv (Linux runs the unit tests)
#endif
#include "hmp.h"
#include "plat.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach-o/dyld.h>
#else
#include <sys/mman.h>
#endif
#ifndef _WIN32
#include <dlfcn.h>
#endif

#define OUR_TAG 250 // VM tag for our own buffers, so scans skip them (macOS)
typedef uint64_t scan_addr_t; // an address in this process, on every system
typedef uint64_t scan_size_t;

enum { T_F32, T_F64, T_I32, T_COUNT };
static const char *const TYPE_NAME[T_COUNT] = {"f32", "f64", "i32"};
static const int TYPE_SIZE[T_COUNT] = {4, 8, 4};

typedef struct {
  scan_addr_t addr;
  scan_size_t size;
  uint8_t *data;              // value at the previous pass
  uint64_t *alive[T_COUNT];   // one bit per aligned slot, NULL when the type is off
  uint64_t count[T_COUNT];
} Region;

static Region *g_regions;
static int g_region_n;
static bool g_types[T_COUNT];
static int g_passes;

// Our own buffers come straight from the system, so that a scan can tell them apart
// from the game's memory (macOS: by their tag; Windows: the regions are listed before
// any is allocated).
static void *our_alloc(size_t size) {
#if defined(_WIN32)
  return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#elif defined(__APPLE__)
  mach_vm_address_t a = 0;
  if (mach_vm_allocate(mach_task_self(), &a, size,
                       VM_FLAGS_ANYWHERE | VM_MAKE_TAG(OUR_TAG)) != KERN_SUCCESS)
    return NULL;
  return (void *)a;
#else
  void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  return p == MAP_FAILED ? NULL : p;
#endif
}

static void our_free(void *p, size_t size) {
  if (!p) return;
#if defined(_WIN32)
  VirtualFree(p, 0, MEM_RELEASE);
#elif defined(__APPLE__)
  mach_vm_deallocate(mach_task_self(), (mach_vm_address_t)p, size);
#else
  munmap(p, size);
#endif
}

static bool read_mem(scan_addr_t addr, void *out, size_t n) {
  return plat_read_mem(addr, out, n);
}

bool scan_read(uint64_t addr, void *out, size_t n) { return read_mem(addr, out, n); }

bool scan_write_i32(uint64_t addr, int32_t v) { return plat_write_mem(addr, &v, 4); }

static void scan_reset(void) {
  for (int i = 0; i < g_region_n; i++) {
    Region *r = &g_regions[i];
    our_free(r->data, r->size);
    for (int t = 0; t < T_COUNT; t++)
      if (r->alive[t]) our_free(r->alive[t], (r->size / TYPE_SIZE[t] + 63) / 64 * 8);
  }
  free(g_regions);
  g_regions = NULL;
  g_region_n = 0;
  g_passes = 0;
}

// Calls fn for every readable+writable region that belongs to the game.
typedef void (*RegionFn)(scan_addr_t addr, scan_size_t size, unsigned tag, void *ctx);

#if defined(_WIN32)
// The regions are listed first and visited after, so the buffers a visit allocates
// are never scanned themselves.
static void for_each_region(RegionFn fn, void *ctx) {
  size_t cap = 4096, n = 0;
  MEMORY_BASIC_INFORMATION *list = our_alloc(cap * sizeof *list);
  if (!list) return;
  uintptr_t addr = 0;
  MEMORY_BASIC_INFORMATION mi;
  while (n < cap && VirtualQuery((LPCVOID)addr, &mi, sizeof mi) == sizeof mi) {
    DWORD prot = mi.Protect & 0xff;
    bool rw = mi.State == MEM_COMMIT && !(mi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
              (prot == PAGE_READWRITE || prot == PAGE_WRITECOPY ||
               prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY);
    // mapped views are mostly the graphics driver's: skip them, like macOS's IOKit
    bool skip = mi.Type == MEM_MAPPED || mi.RegionSize > (256ull << 20);
    if (rw && !skip) list[n++] = mi;
    uintptr_t next = (uintptr_t)mi.BaseAddress + mi.RegionSize;
    if (next <= addr) break;
    addr = next;
  }
  for (size_t i = 0; i < n; i++)
    fn((uint64_t)(uintptr_t)list[i].BaseAddress, (uint64_t)list[i].RegionSize,
       list[i].Type == MEM_IMAGE ? 1u : 0u, ctx);
  our_free(list, cap * sizeof *list);
}
#elif defined(__APPLE__)
static void for_each_region(RegionFn fn, void *ctx) {
  mach_vm_address_t addr = 0;
  natural_t depth = 0;
  for (;;) {
    mach_vm_size_t size = 0;
    vm_region_submap_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    if (mach_vm_region_recurse(mach_task_self(), &addr, &size, &depth,
                               (vm_region_recurse_info_t)&info, &count) != KERN_SUCCESS)
      break;
    if (info.is_submap) {
      depth++;
      continue;
    }
    bool rw = (info.protection & (VM_PROT_READ | VM_PROT_WRITE)) == (VM_PROT_READ | VM_PROT_WRITE);
    unsigned tag = info.user_tag;
    bool skip = tag == OUR_TAG || tag == VM_MEMORY_STACK || tag == VM_MEMORY_IOKIT ||
                tag == VM_MEMORY_IOACCELERATOR || tag == VM_MEMORY_IOSURFACE ||
                tag == VM_MEMORY_GUARD || size > (256ull << 20);
    if (rw && !skip) fn(addr, size, tag, ctx);
    addr += size;
  }
}
#else
// Linux runs only the unit tests: no regions to scan.
static void for_each_region(RegionFn fn, void *ctx) {
  (void)fn;
  (void)ctx;
}
#endif

typedef struct {
  int cap;
  uint64_t bytes;
} StartCtx;

static void add_region(scan_addr_t addr, scan_size_t size, unsigned tag, void *vctx) {
  StartCtx *ctx = vctx;
  if (ctx->bytes + size > (3ull << 30)) return; // 3 GB cap
  if (g_region_n == ctx->cap) {
    int cap = ctx->cap ? ctx->cap * 2 : 1024;
    Region *more = realloc(g_regions, (size_t)cap * sizeof(Region));
    if (!more) return; // out of memory: scan what we have
    g_regions = more;
    ctx->cap = cap;
  }
  Region *r = &g_regions[g_region_n];
  memset(r, 0, sizeof *r);
  r->addr = addr;
  r->size = size;
  r->data = our_alloc(size);
  if (!r->data || !read_mem(addr, r->data, size)) {
    our_free(r->data, size);
    return;
  }
  for (int t = 0; t < T_COUNT; t++) {
    if (!g_types[t]) continue;
    uint64_t slots = size / TYPE_SIZE[t];
    size_t words = (slots + 63) / 64;
    r->alive[t] = our_alloc(words * 8);
    if (r->alive[t]) {
      memset(r->alive[t], 0xff, words * 8);
      if (slots % 64) r->alive[t][words - 1] = (1ull << (slots % 64)) - 1;
      r->count[t] = slots;
    }
  }
  g_region_n++;
  ctx->bytes += size;
}

static uint64_t total(int t) {
  uint64_t n = 0;
  for (int i = 0; i < g_region_n; i++) n += g_regions[i].count[t];
  return n;
}

static void log_totals(const char *what) {
  hmp_log("scan %s (pass %d): f32 %llu, f64 %llu, i32 %llu candidates", what, g_passes,
          (unsigned long long)total(T_F32), (unsigned long long)total(T_F64),
          (unsigned long long)total(T_I32));
}

static void scan_start(const char *rest) {
  scan_reset();
  bool all = !*rest || !strcmp(rest, "all");
  for (int t = 0; t < T_COUNT; t++) g_types[t] = all || strstr(rest, TYPE_NAME[t]) != NULL;
  StartCtx ctx = {0, 0};
  for_each_region(add_region, &ctx);
  hmp_log("scan start: %d regions, %.1f MB", g_region_n, (double)ctx.bytes / 1048576.0);
  log_totals("start");
}

enum { F_UNCHANGED, F_CHANGED, F_INCREASED, F_DECREASED, F_DELTA, F_EQUAL, F_RANGE };

static double as_double(const uint8_t *p, int t) {
  switch (t) {
  case T_F32: { float f; memcpy(&f, p, 4); return f; }
  case T_F64: { double d; memcpy(&d, p, 8); return d; }
  default: { int32_t i; memcpy(&i, p, 4); return i; }
  }
}

static bool keep(int filter, int t, const uint8_t *old, const uint8_t *now, double a, double b) {
  if (filter == F_UNCHANGED) return memcmp(old, now, (size_t)TYPE_SIZE[t]) == 0;
  if (filter == F_CHANGED) return memcmp(old, now, (size_t)TYPE_SIZE[t]) != 0;
  double o = as_double(old, t), n = as_double(now, t);
  if (isnan(n) || isinf(n)) return false;
  switch (filter) {
  case F_INCREASED: return n > o;
  case F_DECREASED: return n < o;
  case F_DELTA: return fabs((n - o) - a) <= b;
  case F_EQUAL: return fabs(n - a) <= b;
  case F_RANGE: return n >= a && n <= b;
  default: return false;
  }
}

static void scan_filter(int filter, double a, double b, const char *what) {
  if (!g_region_n) {
    hmp_log("scan %s: run 'scan start' first", what);
    return;
  }
  g_passes++;
  for (int i = 0; i < g_region_n; i++) {
    Region *r = &g_regions[i];
    if (!r->count[T_F32] && !r->count[T_F64] && !r->count[T_I32]) continue;
    uint8_t *now = our_alloc(r->size);
    if (!now || !read_mem(r->addr, now, r->size)) { // region went away
      our_free(now, r->size);
      for (int t = 0; t < T_COUNT; t++) r->count[t] = 0;
      continue;
    }
    for (int t = 0; t < T_COUNT; t++) {
      if (!r->alive[t] || !r->count[t]) continue;
      uint64_t slots = r->size / TYPE_SIZE[t], left = 0;
      for (uint64_t w = 0; w < (slots + 63) / 64; w++) {
        uint64_t bits = r->alive[t][w];
        if (!bits) continue;
        // Fast path: a block of memory that did not change keeps or drops all at once.
        size_t off = (size_t)(w * 64) * TYPE_SIZE[t];
        size_t len = 64 * (size_t)TYPE_SIZE[t];
        if (off + len > r->size) len = r->size - off;
        if (filter == F_UNCHANGED && !memcmp(r->data + off, now + off, len)) {
          left += (uint64_t)__builtin_popcountll(bits);
          continue;
        }
        if ((filter == F_CHANGED || filter == F_INCREASED || filter == F_DECREASED) &&
            !memcmp(r->data + off, now + off, len)) {
          r->alive[t][w] = 0;
          continue;
        }
        while (bits) {
          int k = __builtin_ctzll(bits);
          bits &= bits - 1;
          size_t o = (size_t)(w * 64 + (uint64_t)k) * TYPE_SIZE[t];
          if (keep(filter, t, r->data + o, now + o, a, b)) left++;
          else r->alive[t][w] &= ~(1ull << k);
        }
      }
      r->count[t] = left;
    }
    memcpy(r->data, now, r->size);
    our_free(now, r->size);
  }
  log_totals(what);
}

// "IMAGE+0xOFFSET" for an address inside a loaded image, else "heap".
static void describe_addr(char *out, size_t n, uint64_t addr) {
#if defined(_WIN32)
  HMODULE m = NULL;
  char path[MAX_PATH];
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         (LPCSTR)(uintptr_t)addr, &m) &&
      GetModuleFileNameA(m, path, sizeof path)) {
    const char *base = plat_last_sep(path);
    char stem[MAX_PATH];
    snprintf(stem, sizeof stem, "%s", base ? base + 1 : path);
    char *dot = strrchr(stem, '.'); // "Crispr", as scan_resolve takes it
    if (dot) *dot = 0;
    snprintf(out, n, "%s+0x%llx", stem, (unsigned long long)(addr - (uint64_t)(uintptr_t)m));
    return;
  }
#else
  Dl_info info;
  if (dladdr((const void *)addr, &info) && info.dli_fname) {
    const char *base = strrchr(info.dli_fname, '/');
    snprintf(out, n, "%s+0x%llx", base ? base + 1 : info.dli_fname,
             (unsigned long long)(addr - (uint64_t)info.dli_fbase));
    return;
  }
#endif
  snprintf(out, n, "heap");
}

static void scan_list(int max, const char *name) {
  char path[1200];
  snprintf(path, sizeof path, "%s/scan%s%s.txt", hmp_home(), *name ? "_" : "", name);
  FILE *f = fopen(path, "w");
  if (!f) return;
  fprintf(f, "# pass %d, frame %llu\n", g_passes, (unsigned long long)hmp_frame());
  for (int t = 0; t < T_COUNT; t++) {
    fprintf(f, "# %s: %llu candidates\n", TYPE_NAME[t], (unsigned long long)total(t));
    int shown = 0;
    for (int i = 0; i < g_region_n && shown < max; i++) {
      Region *r = &g_regions[i];
      if (!r->alive[t] || !r->count[t]) continue;
      uint64_t slots = r->size / TYPE_SIZE[t];
      for (uint64_t w = 0; w < (slots + 63) / 64 && shown < max; w++) {
        uint64_t bits = r->alive[t][w];
        while (bits && shown < max) {
          int k = __builtin_ctzll(bits);
          bits &= bits - 1;
          size_t o = (size_t)(w * 64 + (uint64_t)k) * TYPE_SIZE[t];
          char where[256];
          describe_addr(where, sizeof where, r->addr + o);
          fprintf(f, "%s 0x%llx %.6g %s\n", TYPE_NAME[t], (unsigned long long)(r->addr + o),
                  as_double(r->data + o, t), where);
          shown++;
        }
      }
    }
  }
  fclose(f);
  hmp_log("scan list written to %s", path);
}

typedef struct {
  uint64_t lo, hi, target;
  FILE *f;
  int found;
} PtrCtx;

static void find_ptrs(scan_addr_t addr, scan_size_t size, unsigned tag, void *vctx) {
  PtrCtx *c = vctx;
  uint8_t *buf = our_alloc(size);
  if (!buf) return;
  if (read_mem(addr, buf, size)) {
    for (size_t o = 0; o + 8 <= size && c->found < 400; o += 8) {
      uint64_t v;
      memcpy(&v, buf + o, 8);
      if (v >= c->lo && v <= c->hi) {
        char where[256];
        describe_addr(where, sizeof where, addr + o);
        fprintf(c->f, "0x%llx -> 0x%llx (target-0x%llx) %s tag=%u\n",
                (unsigned long long)(addr + o), (unsigned long long)v,
                (unsigned long long)(c->target - v), where, tag);
        c->found++;
      }
    }
  }
  our_free(buf, size);
}

// scan vecs ADDR: the vectors (begin, end, capacity: three words) that hold the
// pointer ADDR, given the places that hold it (found first, as scan ptrs does).
typedef struct {
  uint64_t target;
  uint64_t locs[400];
  int nlocs;
  FILE *f;
  int found;
} VecCtx;

static void find_locs(scan_addr_t addr, scan_size_t size, unsigned tag, void *vctx) {
  (void)tag;
  VecCtx *c = vctx;
  uint8_t *buf = our_alloc(size);
  if (!buf) return;
  if (read_mem(addr, buf, size))
    for (size_t o = 0; o + 8 <= size && c->nlocs < 400; o += 8) {
      uint64_t v;
      memcpy(&v, buf + o, 8);
      if (v == c->target) c->locs[c->nlocs++] = addr + o;
    }
  our_free(buf, size);
}

static void find_vecs(scan_addr_t addr, scan_size_t size, unsigned tag, void *vctx) {
  VecCtx *c = vctx;
  uint8_t *buf = our_alloc(size);
  if (!buf) return;
  if (read_mem(addr, buf, size))
    for (size_t o = 0; o + 24 <= size && c->found < 200; o += 8) {
      uint64_t v[3];
      memcpy(v, buf + o, 24);
      if (v[0] >= v[1] || v[1] > v[2] || (v[1] - v[0]) % 8 || v[1] - v[0] > 0x8000) continue;
      for (int i = 0; i < c->nlocs; i++)
        if (c->locs[i] >= v[0] && c->locs[i] < v[1] && (c->locs[i] - v[0]) % 8 == 0) {
          char where[256];
          describe_addr(where, sizeof where, addr + o);
          fprintf(c->f, "0x%llx: vector 0x%llx..0x%llx (%llu items, item %llu) %s tag=%u\n",
                  (unsigned long long)(addr + o), (unsigned long long)v[0], (unsigned long long)v[1],
                  (unsigned long long)((v[1] - v[0]) / 8), (unsigned long long)((c->locs[i] - v[0]) / 8),
                  where, tag);
          c->found++;
          break;
        }
    }
  our_free(buf, size);
}

// find TEXT: every occurrence of the bytes of TEXT.
// findruns MIN: runs of at least MIN bytes that are all 0..3 and use all four
// values (a horse genome is 240 genes, one letter A/T/G/C each).
typedef struct {
  const char *text;
  size_t len;
  int min_run;
  FILE *f;
  int found;
} FindCtx;

static void find_in_region(scan_addr_t addr, scan_size_t size, unsigned tag, void *vctx) {
  FindCtx *c = vctx;
  if (c->found >= 300) return;
  uint8_t *buf = our_alloc(size);
  if (!buf) return;
  if (read_mem(addr, buf, size)) {
    if (c->text) {
      for (size_t o = 0; o + c->len <= size && c->found < 300; o++) {
        if (buf[o] == (uint8_t)c->text[0] && !memcmp(buf + o, c->text, c->len)) {
          char where[256];
          describe_addr(where, sizeof where, addr + o);
          fprintf(c->f, "0x%llx %s tag=%u\n", (unsigned long long)(addr + o), where, tag);
          c->found++;
        }
      }
    } else {
      size_t o = 0;
      while (o < size && c->found < 300) {
        if (buf[o] > 3) { o++; continue; }
        size_t start = o;
        int seen[4] = {0};
        while (o < size && buf[o] <= 3) seen[buf[o++]]++;
        size_t len = o - start;
        if ((int)len >= c->min_run && seen[0] > (int)len / 10 && seen[1] > (int)len / 10 &&
            seen[2] > (int)len / 10 && seen[3] > (int)len / 10) {
          char where[256], head[80] = {0};
          describe_addr(where, sizeof where, addr + start);
          for (size_t k = 0; k < 64 && k < len; k++) head[k] = "ATGC"[buf[start + k]];
          fprintf(c->f, "0x%llx len=%zu %s %s\n", (unsigned long long)(addr + start), len, head, where);
          c->found++;
        }
      }
    }
  }
  our_free(buf, size);
}

static void find_cmd(const char *text, int min_run) {
  char path[1200];
  snprintf(path, sizeof path, "%s/find.txt", hmp_home());
  FindCtx c = {text, text ? strlen(text) : 0, min_run, fopen(path, "w"), 0};
  if (!c.f || (text && !c.len)) {
    if (c.f) fclose(c.f);
    return;
  }
  for_each_region(find_in_region, &c);
  fclose(c.f);
  hmp_log("find: %d results in %s", c.found, path);
}

static void peek(uint64_t addr, int bytes) {
  if (bytes <= 0 || bytes > 4096) bytes = 256;
  uint8_t buf[4096];
  if (!read_mem(addr, buf, (size_t)bytes)) {
    hmp_log("peek 0x%llx: unreadable", (unsigned long long)addr);
    return;
  }
  hmp_log("peek 0x%llx, %d bytes:", (unsigned long long)addr, bytes);
  for (int o = 0; o < bytes; o += 16) {
    char hex[64] = {0}, fl[96] = {0};
    for (int k = 0; k < 16 && o + k < bytes; k++)
      snprintf(hex + strlen(hex), sizeof hex - strlen(hex), "%02x", buf[o + k]);
    for (int k = 0; k < 16 && o + k + 4 <= bytes; k += 4) {
      float v;
      memcpy(&v, buf + o + k, 4);
      snprintf(fl + strlen(fl), sizeof fl - strlen(fl), " %10.4g", v);
    }
    hmp_log("  +%03x %-32s |%s", o, hex, fl);
  }
}

static bool image_base(const char *name, size_t len, uint64_t *out) {
  // the last image asked for (in practice always the game) is kept: images do not
  // move once loaded, and there are hundreds to look through
  static char s_name[64];
  static uint64_t s_base;
  if (s_base && len < sizeof s_name && strlen(s_name) == len && !strncmp(s_name, name, len)) {
    *out = s_base;
    return true;
  }
  uint64_t found = 0;
#if defined(_WIN32)
  // "Crispr" or "Crispr.exe": a module's file name, with or without its extension
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
  if (snap != INVALID_HANDLE_VALUE) {
    MODULEENTRY32 me;
    me.dwSize = sizeof me;
    for (BOOL ok = Module32First(snap, &me); ok && !found; ok = Module32Next(snap, &me)) {
      const char *m = me.szModule;
      const char *dot = strrchr(m, '.');
      size_t stem = dot ? (size_t)(dot - m) : strlen(m);
      if ((strlen(m) == len || stem == len) && !_strnicmp(m, name, len))
        found = (uint64_t)(uintptr_t)me.modBaseAddr;
    }
    CloseHandle(snap);
  }
#elif defined(__APPLE__)
  for (uint32_t i = 0; i < _dyld_image_count() && !found; i++) {
    const char *path = _dyld_get_image_name(i);
    const char *base = path ? strrchr(path, '/') : NULL;
    base = base ? base + 1 : path;
    if (base && strlen(base) == len && !strncmp(base, name, len))
      found = (uint64_t)_dyld_get_image_header(i);
  }
#endif
  if (!found) return false;
  *out = found;
  if (len < sizeof s_name) {
    memcpy(s_name, name, len);
    s_name[len] = 0;
    s_base = found;
  }
  return true;
}

// Resolves "HEX" or "IMAGE+HEX[,HEX...]" (see the top of this file).
static bool resolve_addr(const char *expr, uint64_t *out) {
  const char *p = expr;
  const char *comma = strchr(p, ',');
  size_t first_len = comma ? (size_t)(comma - p) : strlen(p);
  const char *plus = memchr(p, '+', first_len);
  uint64_t addr;
  if (plus) {
    if (!image_base(p, (size_t)(plus - p), &addr)) return false;
    addr += strtoull(plus + 1, NULL, 16);
  } else {
    addr = strtoull(p, NULL, 16);
  }
  while (comma) {
    p = comma + 1;
    comma = strchr(p, ',');
    uint64_t ptr;
    if (!read_mem(addr, &ptr, 8) || !ptr) return false;
    addr = ptr + strtoull(p, NULL, 16);
  }
  *out = addr;
  return true;
}

bool scan_resolve(const char *expr, uint64_t *out) { return resolve_addr(expr, out); }

// ---------------------------------------------------------------- watches

typedef struct {
  char expr[96];
  char type[8];
  char label[32];
} Watch;

static Watch g_watch[8];
static int g_watch_n;

static void watch_value(const Watch *w, char *out, size_t n) {
  uint8_t b[8];
  int size = (!strcmp(w->type, "f64") || !strcmp(w->type, "u64")) ? 8 : 4;
  uint64_t addr;
  if (!resolve_addr(w->expr, &addr) || !read_mem(addr, b, (size_t)size)) {
    snprintf(out, n, "?");
    return;
  }
  if (!strcmp(w->type, "f32")) { float v; memcpy(&v, b, 4); snprintf(out, n, "%.3f", v); }
  else if (!strcmp(w->type, "f64")) { double v; memcpy(&v, b, 8); snprintf(out, n, "%.3f", v); }
  else if (!strcmp(w->type, "u64")) { uint64_t v; memcpy(&v, b, 8); snprintf(out, n, "0x%llx", (unsigned long long)v); }
  else { int32_t v; memcpy(&v, b, 4); snprintf(out, n, "%d", v); }
}

int scan_watch_lines(char lines[][96], int max) {
  int n = 0;
  for (int i = 0; i < g_watch_n && n < max; i++, n++) {
    char v[48];
    watch_value(&g_watch[i], v, sizeof v);
    snprintf(lines[n], 96, "%s = %s", g_watch[i].label, v);
  }
  return n;
}

void scan_status(char *buf, size_t n) {
  size_t used = strlen(buf);
  for (int i = 0; i < g_watch_n && used < n; i++) {
    char v[48];
    watch_value(&g_watch[i], v, sizeof v);
    snprintf(buf + used, n - used, "watch_%s=%s\n", g_watch[i].label, v);
    used = strlen(buf);
  }
}

// ---------------------------------------------------------------- commands

bool scan_command(const char *cmd, const char *rest) {
  if (!strcmp(cmd, "scan")) {
    char sub[16] = {0};
    int used = 0;
    sscanf(rest, "%15s %n", sub, &used);
    const char *arg = rest + used;
    double a = 0, b = 0;
    if (!strcmp(sub, "start")) scan_start(arg);
    else if (!strcmp(sub, "unchanged")) scan_filter(F_UNCHANGED, 0, 0, sub);
    else if (!strcmp(sub, "changed")) scan_filter(F_CHANGED, 0, 0, sub);
    else if (!strcmp(sub, "refresh")) scan_filter(F_RANGE, -INFINITY, INFINITY, sub); // values only
    else if (!strcmp(sub, "increased")) scan_filter(F_INCREASED, 0, 0, sub);
    else if (!strcmp(sub, "decreased")) scan_filter(F_DECREASED, 0, 0, sub);
    else if (!strcmp(sub, "delta")) {
      b = 0.001;
      sscanf(arg, "%lf %lf", &a, &b);
      scan_filter(F_DELTA, a, b, "delta");
    } else if (!strcmp(sub, "equal")) {
      b = 0.001;
      sscanf(arg, "%lf %lf", &a, &b);
      scan_filter(F_EQUAL, a, b, "equal");
    } else if (!strcmp(sub, "range")) {
      sscanf(arg, "%lf %lf", &a, &b);
      scan_filter(F_RANGE, a, b, "range");
    } else if (!strcmp(sub, "list")) { // scan list [N] [NAME] -> scan_NAME.txt
      int n = 0;
      char name[32] = {0};
      sscanf(arg, "%d %31s", &n, name);
      for (char *c = name; *c; c++)
        if (!(*c >= 'a' && *c <= 'z') && !(*c >= '0' && *c <= '9')) *c = '_';
      scan_list(n > 0 ? n : 300, name);
    } else if (!strcmp(sub, "ptrs")) {
      unsigned long long target = 0, range = 4096;
      sscanf(arg, "%llx %llx", &target, &range);
      char path[1200];
      snprintf(path, sizeof path, "%s/ptrs.txt", hmp_home());
      PtrCtx c = {target - range, target, target, fopen(path, "w"), 0};
      if (!c.f) return true;
      fprintf(c.f, "# pointers into 0x%llx-0x%llx .. 0x%llx\n", target - range, range, target);
      for_each_region(find_ptrs, &c);
      fclose(c.f);
      hmp_log("scan ptrs: %d pointers written to %s", c.found, path);
    } else if (!strcmp(sub, "vecs")) { // scan vecs ADDR -> vecs.txt
      static VecCtx c;
      memset(&c, 0, sizeof c);
      c.target = strtoull(arg, NULL, 16);
      char path[1200];
      snprintf(path, sizeof path, "%s/vecs.txt", hmp_home());
      for_each_region(find_locs, &c);
      c.f = fopen(path, "w");
      if (!c.f) return true;
      for_each_region(find_vecs, &c);
      fclose(c.f);
      hmp_log("scan vecs: %d places hold 0x%llx, %d vectors written to %s", c.nlocs,
              (unsigned long long)c.target, c.found, path);
    } else if (!strcmp(sub, "reset")) {
      scan_reset();
      hmp_log("scan reset");
    } else {
      hmp_log("unknown scan command: %s", rest);
    }
    return true;
  }
  if (!strcmp(cmd, "save")) { // save ADDR BYTES NAME: raw copy to HMP_HOME/mem_NAME.bin
    char expr[96] = {0}, name[64] = {0};
    int bytes = 0;
    sscanf(rest, "%95s %d %63s", expr, &bytes, name);
    uint64_t addr;
    if (bytes <= 0 || bytes > (64 << 20) || !name[0] || !resolve_addr(expr, &addr)) {
      hmp_log("save: bad arguments: %s", rest);
      return true;
    }
    for (char *c = name; *c; c++)
      if (!(*c >= 'a' && *c <= 'z') && !(*c >= 'A' && *c <= 'Z') && !(*c >= '0' && *c <= '9')) *c = '_';
    uint8_t *buf = our_alloc((size_t)bytes);
    char path[1200];
    snprintf(path, sizeof path, "%s/mem_%s.bin", hmp_home(), name);
    FILE *f = fopen(path, "wb");
    if (buf && f && read_mem(addr, buf, (size_t)bytes)) {
      fwrite(buf, 1, (size_t)bytes, f);
      hmp_log("save: 0x%llx, %d bytes -> %s", (unsigned long long)addr, bytes, path);
    } else {
      hmp_log("save: 0x%llx unreadable", (unsigned long long)addr);
    }
    if (f) fclose(f);
    our_free(buf, (size_t)bytes);
    return true;
  }
  if (!strcmp(cmd, "find")) {
    find_cmd(rest, 0);
    return true;
  }
  if (!strcmp(cmd, "findruns")) {
    int n = atoi(rest);
    find_cmd(NULL, n > 0 ? n : 200);
    return true;
  }
  if (!strcmp(cmd, "peek")) {
    char expr[96] = {0};
    int bytes = 256;
    sscanf(rest, "%95s %d", expr, &bytes);
    uint64_t addr;
    if (resolve_addr(expr, &addr)) peek(addr, bytes);
    else hmp_log("peek %s: cannot resolve", expr);
    return true;
  }
  if (!strcmp(cmd, "watch")) {
    if (g_watch_n >= 8) return true;
    Watch *w = &g_watch[g_watch_n];
    memset(w, 0, sizeof *w);
    sscanf(rest, "%95s %7s %31s", w->expr, w->type, w->label);
    if (!w->type[0]) snprintf(w->type, sizeof w->type, "f32");
    if (!w->label[0]) snprintf(w->label, sizeof w->label, "%.31s", w->expr);
    g_watch_n++;
    return true;
  }
  if (!strcmp(cmd, "poke")) {
    char expr[96] = {0}, type[8] = {0};
    double v = 0;
    uint64_t addr;
    if (sscanf(rest, "%95s %7s %lf", expr, type, &v) != 3 || !resolve_addr(expr, &addr)) {
      hmp_log("poke %s: cannot resolve", expr);
      return true;
    }
    bool ok = false;
    if (!strcmp(type, "i32")) ok = scan_write_i32(addr, (int32_t)v);
    else if (!strcmp(type, "f32")) {
      float f = (float)v;
      ok = plat_write_mem(addr, &f, 4);
    }
    hmp_log("poke %s (0x%llx) %s %g: %s", expr, (unsigned long long)addr, type, v,
            ok ? "ok" : "failed");
    return true;
  }
  if (!strcmp(cmd, "unwatch")) {
    g_watch_n = 0;
    return true;
  }
  return false;
}
