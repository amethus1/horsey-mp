// The operating system's side of the mod: see plat.h.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE // dladdr, process_vm_readv (Linux runs the unit tests)
#endif
#include "plat.h"

#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
// ------------------------------------------------------------------- Windows
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <process.h>

void *plat_sdl_sym(const char *name) {
  HMODULE sdl = GetModuleHandleA("SDL3.dll");
  return sdl ? (void *)(uintptr_t)GetProcAddress(sdl, name) : NULL;
}

uint64_t plat_mono_ns(void) {
  static LARGE_INTEGER freq;
  if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
  LARGE_INTEGER c;
  QueryPerformanceCounter(&c);
  uint64_t s = (uint64_t)(c.QuadPart / freq.QuadPart);
  uint64_t r = (uint64_t)(c.QuadPart % freq.QuadPart);
  return s * 1000000000ull + r * 1000000000ull / (uint64_t)freq.QuadPart;
}

// RtlGenRandom, exported by advapi32 as SystemFunction036.
typedef BOOLEAN(WINAPI *GenRandomFn)(PVOID, ULONG);

uint32_t plat_random32(void) {
  static GenRandomFn fn;
  static bool tried;
  if (!tried) {
    tried = true;
    HMODULE m = LoadLibraryA("advapi32.dll");
    if (m) fn = (GenRandomFn)(void (*)(void))GetProcAddress(m, "SystemFunction036");
  }
  uint32_t v = 0;
  if (fn && fn(&v, sizeof v)) return v;
  // no system random: the clock and the process id, mixed
  uint64_t x = plat_mono_ns() ^ ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)(uintptr_t)&v;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdull;
  x ^= x >> 33;
  return (uint32_t)x;
}

bool plat_exe_path(char *out, size_t n) {
  DWORD got = GetModuleFileNameA(NULL, out, (DWORD)n);
  return got > 0 && got < n;
}

int plat_getpid(void) { return (int)GetCurrentProcessId(); }

bool plat_getcwd(char *out, size_t n) {
  DWORD got = GetCurrentDirectoryA((DWORD)n, out);
  return got > 0 && got < n;
}

void plat_mkdir(const char *path) { CreateDirectoryA(path, NULL); }
void plat_unlink(const char *path) { DeleteFileA(path); }

bool plat_replace(const char *from, const char *to) {
  return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

bool plat_read_mem(uint64_t addr, void *out, size_t n) {
  SIZE_T got = 0;
  return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)addr, out, n, &got) &&
         got == n;
}

bool plat_write_mem(uint64_t addr, const void *in, size_t n) {
  SIZE_T put = 0;
  return WriteProcessMemory(GetCurrentProcess(), (LPVOID)(uintptr_t)addr, in, n, &put) && put == n;
}

#else
// ------------------------------------------------------------------- macOS (and Linux,
// for the unit tests)
#include <dlfcn.h>
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#else
#include <sys/random.h>
#include <sys/uio.h>
#endif

void *plat_sdl_sym(const char *name) { return dlsym(RTLD_DEFAULT, name); }

uint64_t plat_mono_ns(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

uint32_t plat_random32(void) {
#ifdef __APPLE__
  return arc4random();
#else
  uint32_t v = 0;
  if (getrandom(&v, sizeof v, 0) != (ssize_t)sizeof v) v = (uint32_t)(plat_mono_ns() * 2654435761u) ^ (uint32_t)getpid();
  return v;
#endif
}

bool plat_exe_path(char *out, size_t n) {
#ifdef __APPLE__
  uint32_t len = (uint32_t)n;
  return _NSGetExecutablePath(out, &len) == 0;
#else
  ssize_t got = readlink("/proc/self/exe", out, n - 1);
  if (got <= 0) return false;
  out[got] = 0;
  return true;
#endif
}

int plat_getpid(void) { return (int)getpid(); }
bool plat_getcwd(char *out, size_t n) { return getcwd(out, n) != NULL; }
void plat_mkdir(const char *path) { mkdir(path, 0755); }
void plat_unlink(const char *path) { unlink(path); }
bool plat_replace(const char *from, const char *to) { return rename(from, to) == 0; }

bool plat_read_mem(uint64_t addr, void *out, size_t n) {
#ifdef __APPLE__
  mach_vm_size_t got = 0;
  return mach_vm_read_overwrite(mach_task_self(), addr, n, (mach_vm_address_t)out, &got) ==
             KERN_SUCCESS &&
         got == n;
#else
  struct iovec local = {out, n}, remote = {(void *)(uintptr_t)addr, n};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)n;
#endif
}

bool plat_write_mem(uint64_t addr, const void *in, size_t n) {
#ifdef __APPLE__
  return mach_vm_write(mach_task_self(), addr, (vm_offset_t)in, (mach_msg_type_number_t)n) ==
         KERN_SUCCESS;
#else
  struct iovec local = {(void *)in, n}, remote = {(void *)(uintptr_t)addr, n};
  return process_vm_writev(getpid(), &local, 1, &remote, 1, 0) == (ssize_t)n;
#endif
}
#endif

char *plat_strsep(char **s, const char *delim) {
  char *start = *s;
  if (!start) return NULL;
  char *p = start + strcspn(start, delim);
  if (*p) {
    *p = 0;
    *s = p + 1;
  } else {
    *s = NULL;
  }
  return start;
}
