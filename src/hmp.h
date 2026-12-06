// Shared between the mod's source files.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// printf-style checking (MinGW's GCC needs gnu_printf for C99 formats such as %zu)
#if defined(__MINGW32__) && !defined(__clang__)
#define HMP_PRINTF(f, a) __attribute__((format(gnu_printf, f, a)))
#else
#define HMP_PRINTF(f, a) __attribute__((format(printf, f, a)))
#endif

// hook.c
HMP_PRINTF(1, 2) void hmp_log(const char *fmt, ...);
const char *hmp_home(void);
void hmp_quit_game(void); // as closing the window (hook.c)
uint64_t hmp_frame(void);

// scan.c: memory scanner and watches, driven by "scan ..." / "watch ..." / "peek ..." commands
bool scan_command(const char *cmd, const char *rest);
int scan_watch_lines(char lines[][96], int max);
void scan_status(char *buf, size_t n);
bool scan_resolve(const char *expr, uint64_t *out); // "IMAGE+HEX,off,..." or hex
bool scan_read(uint64_t addr, void *out, size_t n); // never crashes on a bad address
bool scan_write_i32(uint64_t addr, int32_t v);
