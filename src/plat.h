// The few things the mod needs from the operating system, for macOS and Windows
// (src/plat.c). Everything else in src/ is plain C and SDL3.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifndef _WIN32
#include <strings.h> // strcasecmp (Windows: string.h has it)
#endif

uint64_t plat_mono_ns(void);              // a monotonic clock, in nanoseconds
uint32_t plat_random32(void);             // a random number from the system
void *plat_sdl_sym(const char *name);     // an SDL3 function looked up at run time, or NULL
bool plat_exe_path(char *out, size_t n);  // the running program (the game)
int plat_getpid(void);
bool plat_getcwd(char *out, size_t n);
void plat_mkdir(const char *path);        // one level; fine if it is there already
void plat_unlink(const char *path);
bool plat_replace(const char *from, const char *to); // rename, over an existing file too
char *plat_strsep(char **s, const char *delim);
// The names of the files (not folders) in dir ending in ext (".horse"; "" any), at
// most max, sorted. Returns how many.
int plat_list_dir(const char *dir, const char *ext, char names[][64], int max);
bool plat_is_dir(const char *path);
bool plat_copy_file(const char *from, const char *to); // over an existing file too
bool plat_open_dir(const char *path); // open a folder in Finder / Explorer

// Memory of this process, read and written without crashing on a bad address.
bool plat_read_mem(uint64_t addr, void *out, size_t n);
bool plat_write_mem(uint64_t addr, const void *in, size_t n);

static inline bool plat_is_sep(char c) {
#ifdef _WIN32
  return c == '/' || c == '\\';
#else
  return c == '/';
#endif
}

// The last path separator in s, or NULL.
static inline char *plat_last_sep(char *s) {
  char *r = NULL;
  for (; *s; s++)
    if (plat_is_sep(*s)) r = s;
  return r;
}
