// Horse codes (src/horsecode.c) and ranches (src/profile.c).
#include "horsecode.h"
#include "hmp.h"
#include "plat.h"
#include "profile.h"
#include "proto.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

// The game's save of a common horse, as the game writes it (295 bytes).
int t_horse_save(uint8_t *p) {
  int o = 0;
  for (int i = 0; i < 240; i++) p[o++] = (uint8_t)((1 + (int)t_below(4)) | (1 + (int)t_below(4)) << 3);
  int64_t id = 0x1234567;
  memcpy(p + o, &id, 8), o += 8;
  int32_t rec = 77;
  memcpy(p + o, &rec, 4), o += 4;
  int16_t h = 30;
  memcpy(p + o, &h, 2), o += 2;
  const int8_t small[8] = {0, 5, 1, 4, 1, -1, 0, 0};
  memcpy(p + o, small, 8), o += 8;
  p[o++] = 2;
  float f[2] = {14.7f, 9.05f};
  memcpy(p + o, f, 8), o += 8;
  memset(p + o, 0, 16), o += 16; // string length, 4 bytes, the table, the list
  memcpy(p + o, f, 8), o += 8;
  return o;
}

static void test_code_round_trip(void) {
  uint8_t g[HORSE_GAME_MAX], back[HORSE_GAME_MAX];
  int len = t_horse_save(g);
  CHECK_EQ_INT(len, 295);
  char why[120];
  CHECK(horse_check(g, len, why, sizeof why));
  char code[HORSE_CODE_MAX + 1], name[16];
  int cl = horse_encode("Pip Pip Cheerio", g, len, code, sizeof code);
  CHECK(cl > 0 && cl < 520); // short enough for a chat message
  CHECK(!strncmp(code, HORSE_CODE_TAG, strlen(HORSE_CODE_TAG)));
  CHECK_EQ_INT(horse_decode(code, name, back, (int)sizeof back, why, sizeof why), len);
  CHECK(!memcmp(back, g, (size_t)len));
  CHECK(!strcmp(name, "Pip Pip Cheerio"));
  // pasted with words around it and wrapped by a chat program
  char text[2000];
  int w = snprintf(text, sizeof text, "look at this one!\n");
  for (int i = 0; i < cl; i++) {
    text[w++] = code[i];
    if (i % 61 == 60) text[w++] = '\n';
  }
  snprintf(text + w, sizeof text - (size_t)w, " (fast)");
  CHECK_EQ_INT(horse_decode(text, name, back, (int)sizeof back, why, sizeof why), len);
  // copied in part, or a character changed: turned away
  char cut[HORSE_CODE_MAX + 1];
  snprintf(cut, sizeof cut, "%.*s", cl - 5, code);
  CHECK_EQ_INT(horse_decode(cut, name, back, (int)sizeof back, why, sizeof why), 0);
  snprintf(cut, sizeof cut, "%s", code);
  cut[40] = cut[40] == 'A' ? 'B' : 'A';
  CHECK_EQ_INT(horse_decode(cut, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK(strstr(why, "damaged") != NULL);
  CHECK_EQ_INT(horse_decode("no code here", name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK_EQ_INT(horse_decode(NULL, name, back, (int)sizeof back, why, sizeof why), 0);
  // a name that would not print is not encoded
  CHECK_EQ_INT(horse_encode("bad\nname", g, len, code, sizeof code), 0);
  char fn[32];
  horse_file_name("Pip Pip Cheerio!", fn, sizeof fn);
  CHECK(!strcmp(fn, "Pip_Pip_Cheerio"));
  horse_file_name("../..", fn, sizeof fn);
  CHECK(!strcmp(fn, "horse"));
}

static void test_code_checks(void) {
  uint8_t g[HORSE_GAME_MAX + 16];
  char why[120];
  int len = t_horse_save(g);
  // what the game's loader would not handle: each turned away
  struct {
    int at, size;
    int64_t v;
  } bad[] = {
      {0, 1, 0x00},       // allele -1
      {17, 1, 0x05},      // allele 4
      {239, 1, 0x49},     // a top bit
      {252, 2, 2000},     // size
      {257, 1, 40},       // a small number out of what the game writes
      {262, 1, 0x80},     // flags
      {271, 4, 1000000},  // a string's length
      {271, 4, -1},
      {279, 4, 22},       // table entries
  };
  for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
    uint8_t b[HORSE_GAME_MAX];
    memcpy(b, g, (size_t)len);
    memcpy(b + bad[i].at, &bad[i].v, (size_t)bad[i].size);
    CHECK(!horse_check(b, len, why, sizeof why));
  }
  // a table entry at index 21 (the game would write past its table)
  uint8_t b[HORSE_GAME_MAX];
  memcpy(b, g, 279);
  int32_t one = 1, ix = 21, v = 5;
  memcpy(b + 279, &one, 4);
  memcpy(b + 283, &ix, 4);
  memcpy(b + 287, &v, 4);
  memcpy(b + 291, g + 283, 12);
  CHECK(!horse_check(b, 303, why, sizeof why));
  ix = 20;
  memcpy(b + 283, &ix, 4);
  CHECK(horse_check(b, 303, why, sizeof why));
  // NaN
  float nan = 0.0f / 0.0f;
  memcpy(b, g, (size_t)len);
  memcpy(b + 263, &nan, 4);
  CHECK(!horse_check(b, len, why, sizeof why));
  // cut short or too long
  CHECK(!horse_check(g, len - 1, why, sizeof why));
  memcpy(b, g, (size_t)len);
  CHECK(!horse_check(b, len + 1, why, sizeof why));
  // random bytes, and random changes to a good one: never more than the check allows
  for (int it = 0; it < t_fuzz_iters(); it++) {
    uint8_t r[HORSE_GAME_MAX];
    int rl = (int)t_below(HORSE_GAME_MAX + 1);
    t_fill(r, (size_t)rl);
    horse_check(r, rl, why, sizeof why);
    memcpy(r, g, (size_t)len);
    for (int k = 0; k < 3; k++) r[t_below((uint32_t)len)] ^= (uint8_t)(1 + t_below(255));
    horse_check(r, len, why, sizeof why);
    char text[HORSE_CODE_MAX + 40], name[16];
    int tl = (int)t_below(sizeof text - 1);
    for (int k = 0; k < tl; k++) text[k] = (char)(32 + t_below(95));
    text[tl] = 0;
    if (it % 3 == 0 && tl > 8) memcpy(text, HORSE_CODE_TAG, strlen(HORSE_CODE_TAG));
    horse_decode(text, name, r, (int)sizeof r, why, sizeof why);
  }
}

static bool file_has(const char *path, const char *want) {
  FILE *f = fopen(path, "rb");
  char b[256] = "";
  size_t n = f ? fread(b, 1, sizeof b - 1, f) : 0;
  if (f) fclose(f);
  b[n] = 0;
  return f && !strcmp(b, want);
}

static void put(const char *path, const char *text) {
  FILE *f = fopen(path, "wb");
  if (f) {
    fputs(text, f);
    fclose(f);
  }
}

static void test_ranches(void) {
  char home[600], main_dir[700], dir[700], path[800], rep[600];
  snprintf(home, sizeof home, "%s/ranch", hmp_home());
  plat_mkdir(home);
  snprintf(main_dir, sizeof main_dir, "%s/save/", home);
  plat_mkdir(main_dir);
  snprintf(path, sizeof path, "%ssave1.dat", main_dir);
  put(path, "main v1");
  snprintf(path, sizeof path, "%s/save/settings.xml", home);
  put(path, "<settings/>");
  // a ranch "Lab" to play, a backup of Main's to go back to
  snprintf(dir, sizeof dir, "%s/profiles", home);
  plat_mkdir(dir);
  snprintf(dir, sizeof dir, "%s/profiles/Lab", home);
  plat_mkdir(dir);
  snprintf(dir, sizeof dir, "%s/profiles/Lab/save", home);
  plat_mkdir(dir);
  snprintf(path, sizeof path, "%s/save1.dat", dir);
  put(path, "lab v1");
  snprintf(path, sizeof path, "%s/profile.txt", home);
  put(path, "Lab\n");
  snprintf(path, sizeof path, "%s/backups", home);
  plat_mkdir(path);
  snprintf(path, sizeof path, "%s/backups/save1-20261201-100000.dat", home);
  put(path, "main v0");
  snprintf(path, sizeof path, "%s/restore.txt", home); // noted last time: Main goes back
  put(path, "Main\nsave1-20261201-100000.dat\n");
#if defined(_WIN32)
  static char env[700];
  snprintf(env, sizeof env, "HMP_HOME=%s", home);
  _putenv(env);
#else
  setenv("HMP_HOME", home, 1);
#endif

  char save[1024];
  snprintf(save, sizeof save, "%s", main_dir);
  profile_pick(save, sizeof save, rep, sizeof rep);
  CHECK(profile_ready());
  CHECK(!strcmp(profile_now(), "Lab"));
#if defined(_WIN32)
  CHECK(strstr(save, "profiles\\Lab\\save") != NULL);
#else
  CHECK(strstr(save, "profiles/Lab/save") != NULL);
#endif
  // Main went back to its backup, after a backup of what it was
  snprintf(path, sizeof path, "%ssave1.dat", main_dir);
  CHECK(file_has(path, "main v0"));
  snprintf(path, sizeof path, "%s/restore.txt", home);
  CHECK(fopen(path, "rb") == NULL);
  snprintf(path, sizeof path, "%s/backups", home);
  char bk[8][64];
  CHECK_EQ_INT(plat_list_dir(path, ".dat", bk, 8), 2);
  // Lab was backed up at the start
  char files[8][64];
  CHECK_EQ_INT(profile_backups(files, 8), 1);
  char lab[32];
  profile_backup_label("save1-20261206-093005.dat", lab, sizeof lab);
  CHECK(!strcmp(lab, "6 Dec 09:30"));
  // a second pick gives the same folder
  char again[1024];
  snprintf(again, sizeof again, "%s", main_dir);
  profile_pick(again, sizeof again, rep, sizeof rep);
  CHECK(!strcmp(again, save));

  char names[PROFILE_MAX][PROFILE_NAME], why[96];
  CHECK_EQ_INT(profile_list(names, PROFILE_MAX), 2);
  CHECK(!strcmp(names[0], "Main") && !strcmp(names[1], "Lab"));
  CHECK(!profile_name_ok("lab", why, sizeof why)); // taken
  CHECK(!profile_name_ok("../x", why, sizeof why));
  CHECK(!profile_name_ok("", why, sizeof why));
  CHECK(!profile_name_ok("main", why, sizeof why));
  CHECK(!profile_name_ok("a very long ranch name", why, sizeof why));
  CHECK(profile_name_ok("MP Cup", why, sizeof why));
  CHECK(profile_new("MP Cup", true, why, sizeof why));
  snprintf(path, sizeof path, "%s/profiles/MP Cup/save/save1.dat", home);
  CHECK(file_has(path, "lab v1")); // a copy of the one being played
  CHECK(profile_new("Fresh", false, why, sizeof why));
  snprintf(path, sizeof path, "%s/profiles/Fresh/save/save1.dat", home);
  FILE *f = fopen(path, "rb");
  CHECK(f == NULL); // the game makes a new one
  if (f) fclose(f);
  CHECK_EQ_INT(profile_list(names, PROFILE_MAX), 4);
  CHECK(!strcmp(names[1], "Fresh") && !strcmp(names[2], "Lab") && !strcmp(names[3], "MP Cup"));

  CHECK(profile_set_next("Main"));
  CHECK(!strcmp(profile_next(), "Main"));
  snprintf(path, sizeof path, "%s/profile.txt", home);
  CHECK(file_has(path, "Main\n"));
  CHECK(!profile_set_next("Nope"));
  CHECK(!profile_restore_next("../../etc/passwd"));
  CHECK(profile_restore_next(files[0]));
  CHECK(!strcmp(profile_restore_waiting(), files[0]));
  snprintf(path, sizeof path, "%s/restore.txt", home);
  char want[200];
  snprintf(want, sizeof want, "Lab\n%s\n", files[0]);
  CHECK(file_has(path, want));
  CHECK(profile_restore_next(NULL));
  CHECK(profile_restore_waiting()[0] == 0);
  char bdir[1100];
  CHECK(profile_backups_dir(bdir, sizeof bdir));
  CHECK(plat_is_dir(bdir));
}

// PK_SHARE's body: a horse's name and the game's save of it, checked on the way in.
static void test_share_body(void) {
  uint8_t g[HORSE_GAME_MAX], back[HORSE_GAME_MAX], body[SHARE_MAX + 64];
  char name[NAME_LEN], why[120];
  int len = t_horse_save(g);
  CHECK((int)(sizeof(Hdr) + sizeof(SureHdr)) + SHARE_MAX <= WIRE_MAX); // one packet
  CHECK(SURE_BODY >= SHARE_MAX && SURE_BODY >= CHAT_LEN);
  int n = share_pack("Pip Pip Cheerio", g, len, body, (int)sizeof body);
  CHECK_EQ_INT(n, SHARE_HDR + len);
  CHECK_EQ_INT(share_unpack(body, n, name, back, (int)sizeof back, why, sizeof why), len);
  CHECK(!memcmp(back, g, (size_t)len));
  CHECK(!strcmp(name, "Pip Pip Cheerio"));
  // the name: cut to fit, made printable, never empty
  n = share_pack("A name far too long for it", g, len, body, (int)sizeof body);
  CHECK_EQ_INT(share_unpack(body, n, name, back, (int)sizeof back, why, sizeof why), len);
  CHECK_EQ_INT((int)strlen(name), NAME_LEN - 1);
  n = share_pack("", g, len, body, (int)sizeof body);
  body[0] = 0;
  CHECK_EQ_INT(share_unpack(body, n, name, back, (int)sizeof back, why, sizeof why), len);
  CHECK(!strcmp(name, "Horse"));
  n = share_pack("ok", g, len, body, (int)sizeof body);
  body[1] = '\n';
  body[3] = 'x'; // after the 0: not part of the name
  CHECK_EQ_INT(share_unpack(body, n, name, back, (int)sizeof back, why, sizeof why), len);
  CHECK(!strcmp(name, "o?"));
  // nothing that is not a good save goes out
  CHECK_EQ_INT(share_pack("x", g, 0, body, (int)sizeof body), 0);
  CHECK_EQ_INT(share_pack("x", g, HORSE_GAME_MAX + 1, body, (int)sizeof body), 0);
  CHECK_EQ_INT(share_pack("x", g, len, body, SHARE_HDR + len - 1), 0); // no room
  CHECK_EQ_INT(share_pack("x", NULL, len, body, (int)sizeof body), 0);
  uint8_t bad[HORSE_GAME_MAX];
  memcpy(bad, g, (size_t)len);
  bad[7] = 0; // a gene byte no allele makes
  CHECK_EQ_INT(share_pack("x", bad, len, body, (int)sizeof body), 0);
  // ... or comes in: lengths that do not add up, a damaged save
  n = share_pack("ok", g, len, body, (int)sizeof body);
  CHECK_EQ_INT(share_unpack(body, n - 1, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK_EQ_INT(share_unpack(body, n + 1, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK_EQ_INT(share_unpack(body, SHARE_HDR - 1, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK_EQ_INT(share_unpack(NULL, n, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK_EQ_INT(share_unpack(body, n, name, back, len - 1, why, sizeof why), 0); // no room
  uint16_t zero = 0;
  memcpy(body + NAME_LEN, &zero, 2);
  CHECK_EQ_INT(share_unpack(body, SHARE_HDR, name, back, (int)sizeof back, why, sizeof why), 0);
  n = share_pack("ok", g, len, body, (int)sizeof body);
  body[SHARE_HDR + 3] = 0xff;
  CHECK_EQ_INT(share_unpack(body, n, name, back, (int)sizeof back, why, sizeof why), 0);
  CHECK(why[0] != 0);
  // noise, and damaged good bodies: whatever comes out passed horse_check
  int iters = t_fuzz_iters(), passed = 0, unsafe = 0;
  for (int it = 0; it < iters; it++) {
    int bl;
    if (it % 2) {
      bl = share_pack("Fuzz", g, len, body, (int)sizeof body);
      for (int k = 0, nk = 1 + (int)t_below(3); k < nk; k++) body[t_below((uint32_t)bl)] = (uint8_t)t_rand();
      if (t_below(8) == 0) bl = (int)t_below((uint32_t)bl + 8);
    } else {
      bl = (int)t_below(sizeof body);
      t_fill(body, (size_t)bl);
    }
    memset(back, 0xee, sizeof back);
    int got = share_unpack(body, bl, name, back, (int)sizeof back, why, sizeof why);
    if (!got) continue;
    passed++;
    unsafe += got > HORSE_GAME_MAX || !horse_check(back, got, why, sizeof why) || !name[0] ||
              strlen(name) >= NAME_LEN;
    for (const char *q = name; *q; q++) unsafe += *q < ' ' || *q > '~';
  }
  CHECK_EQ_INT(unsafe, 0);
  CHECK(passed > 0);
}

void test_codes(void) {
  test_code_round_trip();
  test_share_body();
  test_code_checks();
  test_ranches();
}
