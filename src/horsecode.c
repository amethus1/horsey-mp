// Horse codes: see horsecode.h.
#include "horsecode.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define GENES 240
#define TABLE 21     // the 21-entry table the loader fills by index
#define LIST_MAX 32  // entries of the animal's list (the game stops at its own size)
#define STR_MAX 32   // the string's length
#define FMT 1        // the code's own format

static void say(char *why, size_t n, const char *fmt, ...) {
  if (!why || !n) return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(why, n, fmt, ap);
  va_end(ap);
}

typedef struct {
  const uint8_t *p;
  int len, at;
  bool bad;
} Rd;

static bool take(Rd *r, void *out, int n) {
  if (r->bad || n < 0 || r->len - r->at < n) {
    r->bad = true;
    if (out) memset(out, 0, (size_t)(n > 0 ? n : 0));
    return false;
  }
  if (out) memcpy(out, r->p + r->at, (size_t)n);
  r->at += n;
  return true;
}
static int32_t i32(Rd *r) {
  int32_t v;
  take(r, &v, 4);
  return v;
}
static bool floats(Rd *r, int n) {
  for (int i = 0; i < n; i++) {
    float f;
    take(r, &f, 4);
    if (!isfinite(f) || fabsf(f) > 1e6f) return false;
  }
  return !r->bad;
}

bool horse_check(const uint8_t *p, int len, char *why, size_t why_n) {
  say(why, why_n, "");
  if (!p || len <= 0 || len > HORSE_GAME_MAX) {
    say(why, why_n, "not an animal (%d bytes)", len);
    return false;
  }
  Rd r = {p, len, 0, false};
  for (int i = 0; i < GENES; i++) {
    uint8_t g = 0;
    take(&r, &g, 1);
    int a = g & 7, b = (g >> 3) & 7;
    if (r.bad || g >> 6 || a < 1 || a > 4 || b < 1 || b > 4) {
      say(why, why_n, "gene %d is not a gene (%02x)", i, g);
      return false;
    }
  }
  take(&r, NULL, 8 + 4); // i64 (a number of its own), its record (the mod sets it)
  int16_t h = 0;
  take(&r, &h, 2);
  if (h < 0 || h > 1300) { // horses up to 131, a car 1289
    say(why, why_n, "a size of %d", h);
    return false;
  }
  // the eight small numbers, each within what the game itself was seen to write (74
  // animals of every kind, people and cars included): some may pick from tables
  static const struct {
    int8_t lo, hi;
  } k_small[8] = {{0, 3}, {0, 100}, {0, 3}, {0, 11}, {0, 1}, {-1, -1}, {0, 0}, {-1, 0}};
  for (int i = 0; i < 8; i++) {
    int8_t v = 0;
    take(&r, &v, 1);
    if (r.bad || v < k_small[i].lo || v > k_small[i].hi) {
      say(why, why_n, "value %d of %d at %d", i, v, r.at - 1);
      return false;
    }
  }
  uint8_t flags = 0;
  take(&r, &flags, 1);
  if (flags & 0x80) {
    say(why, why_n, "flags %02x", flags);
    return false;
  }
  if (!floats(&r, 2)) {
    say(why, why_n, "a bad number at %d", r.at);
    return false;
  }
  int32_t sl = i32(&r);
  if (r.bad || sl < 0 || sl > STR_MAX) {
    say(why, why_n, "a string of %d bytes", (int)sl);
    return false;
  }
  for (int i = 0; i < sl; i++) {
    uint8_t c = 0;
    take(&r, &c, 1);
    if (c < 32 || c > 126) {
      say(why, why_n, "a string with byte %02x", c);
      return false;
    }
  }
  take(&r, NULL, 4); // four bytes (a colour, for people)
  int32_t n = i32(&r);
  if (r.bad || n < 0 || n > TABLE) {
    say(why, why_n, "a table of %d", (int)n);
    return false;
  }
  for (int i = 0; i < n; i++) {
    int32_t ix = i32(&r), v = i32(&r);
    if (r.bad || ix < 0 || ix >= TABLE || v < -1 || v > 1000) { // the game writes there unchecked
      say(why, why_n, "table entry %d = %d", (int)ix, (int)v);
      return false;
    }
  }
  n = i32(&r);
  if (r.bad || n < 0 || n > LIST_MAX) {
    say(why, why_n, "a list of %d", (int)n);
    return false;
  }
  for (int i = 0; i < n; i++) {
    int32_t v = i32(&r);
    if (r.bad || v < -1 || v > 1000) {
      say(why, why_n, "list entry %d", (int)v);
      return false;
    }
  }
  if (!floats(&r, 2)) {
    say(why, why_n, "a bad number at %d", r.at);
    return false;
  }
  if (r.bad || r.at != len) {
    say(why, why_n, r.bad ? "cut short" : "%d bytes too many", len - r.at);
    return false;
  }
  return true;
}

void horse_genes(const uint8_t *p, uint8_t copy_a[240], uint8_t copy_b[240]) {
  for (int i = 0; i < GENES; i++) {
    copy_a[i] = (uint8_t)(((p[i] & 7) - 1) & 3);
    copy_b[i] = (uint8_t)((((p[i] >> 3) & 7) - 1) & 3);
  }
}

// ---------------------------------------------------------------- the text

static uint32_t crc32(const uint8_t *p, size_t n) {
  uint32_t c = 0xffffffffu;
  for (size_t i = 0; i < n; i++) {
    c ^= p[i];
    for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xedb88320u : c >> 1;
  }
  return ~c;
}

static const char k_b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

static int b64_val(char c) {
  const char *q = c ? strchr(k_b64, c) : NULL;
  return q ? (int)(q - k_b64) : -1;
}

static bool name_ok(const char *s, size_t n) {
  for (size_t i = 0; i < n; i++)
    if ((unsigned char)s[i] < 32 || (unsigned char)s[i] > 126) return false;
  return true;
}

// The code's bytes: format, crc32 of what follows, name length and name, the save's
// length (u16) and the save.
int horse_encode(const char *name, const uint8_t *game, int len, char *out, size_t cap) {
  if (!out || !cap) return 0;
  out[0] = 0;
  size_t nl = name ? strnlen(name, 15) : 0;
  if (!horse_check(game, len, NULL, 0) || !name_ok(name, nl)) return 0;
  uint8_t b[8 + 16 + HORSE_GAME_MAX];
  size_t o = 5;
  b[o++] = (uint8_t)nl;
  memcpy(b + o, name, nl);
  o += nl;
  b[o++] = (uint8_t)(len & 0xff);
  b[o++] = (uint8_t)(len >> 8);
  memcpy(b + o, game, (size_t)len);
  o += (size_t)len;
  b[0] = FMT;
  uint32_t c = crc32(b + 5, o - 5);
  for (int i = 0; i < 4; i++) b[1 + i] = (uint8_t)(c >> (8 * i));
  size_t need = strlen(HORSE_CODE_TAG) + (o * 4 + 2) / 3 + 1;
  if (need > cap || need > HORSE_CODE_MAX + 1) return 0;
  size_t w = (size_t)snprintf(out, cap, "%s", HORSE_CODE_TAG);
  for (size_t i = 0; i < o; i += 3) {
    uint32_t v = (uint32_t)b[i] << 16 | (i + 1 < o ? (uint32_t)b[i + 1] << 8 : 0) | (i + 2 < o ? b[i + 2] : 0);
    int chars = i + 2 < o ? 4 : i + 1 < o ? 3 : 2;
    for (int k = 0; k < chars; k++) out[w++] = k_b64[(v >> (18 - 6 * k)) & 63];
  }
  out[w] = 0;
  return (int)w;
}

int horse_decode(const char *text, char name[16], uint8_t *game, int cap, char *why, size_t why_n) {
  if (name) name[0] = 0;
  say(why, why_n, "no horse code (they start %s)", HORSE_CODE_TAG);
  const char *s = text ? strstr(text, HORSE_CODE_TAG) : NULL;
  if (!s) return 0;
  s += strlen(HORSE_CODE_TAG);
  uint8_t b[8 + 16 + HORSE_GAME_MAX];
  size_t o = 0;
  uint32_t acc = 0;
  int bits = 0;
  for (int chars = 0; *s && chars < HORSE_CODE_MAX; s++) {
    if (*s == ' ' || *s == '\n' || *s == '\r' || *s == '\t') continue;
    int v = b64_val(*s);
    if (v < 0) break; // the code ends at the first character not in it
    chars++;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      if (o == sizeof b) {
        say(why, why_n, "the code is too long");
        return 0;
      }
      b[o++] = (uint8_t)(acc >> bits);
    }
  }
  if (o < 8 || b[0] != FMT) {
    say(why, why_n, o < 8 ? "the code is cut short" : "a horse code from a newer mod");
    return 0;
  }
  uint32_t c = 0;
  for (int i = 0; i < 4; i++) c |= (uint32_t)b[1 + i] << (8 * i);
  if (crc32(b + 5, o - 5) != c) {
    say(why, why_n, "the code is damaged (copied in part?)");
    return 0;
  }
  size_t nl = b[5], p = 6;
  if (nl > 15 || p + nl + 2 > o || !name_ok((const char *)b + p, nl)) {
    say(why, why_n, "a bad name");
    return 0;
  }
  char nm[16];
  memcpy(nm, b + p, nl);
  nm[nl] = 0;
  p += nl;
  int len = b[p] | b[p + 1] << 8;
  p += 2;
  if ((size_t)len != o - p || len > cap) {
    say(why, why_n, "the code's length is wrong");
    return 0;
  }
  char w[80];
  if (!horse_check(b + p, len, w, sizeof w)) {
    say(why, why_n, "not an animal the game can load: %s", w);
    return 0;
  }
  memcpy(game, b + p, (size_t)len);
  if (name) memcpy(name, nm, nl + 1);
  say(why, why_n, "");
  return len;
}

void horse_file_name(const char *name, char *out, size_t n) {
  if (!n) return;
  size_t w = 0;
  for (const char *c = name ? name : ""; *c && w + 1 < n && w < 24; c++)
    if ((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '-' || *c == '_')
      out[w++] = *c;
    else if (*c == ' ' && w && out[w - 1] != '_')
      out[w++] = '_';
  out[w] = 0;
  if (!w) snprintf(out, n, "horse");
}
