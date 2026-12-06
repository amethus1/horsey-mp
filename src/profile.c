// Ranches and save backups: see profile.h.
#include "profile.h"

#include "plat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SEP "\\"
#else
#include <dirent.h>
#define SEP "/"
#endif

static char g_home[1024];   // HMP_HOME
static char g_main[1024];   // Main's save folder (HMP_PROFILE), no trailing separator
static char g_now[PROFILE_NAME] = "Main", g_next[PROFILE_NAME] = "Main";
static char g_restore[64];  // the backup the next start goes back to
static bool g_picked, g_ready;

static bool is_main(const char *name) { return !strcasecmp(name, "Main"); }

// A ranch's save folder and its backups folder.
static void save_dir_of(const char *name, char *out, size_t n) {
  if (is_main(name)) snprintf(out, n, "%s", g_main);
  else snprintf(out, n, "%s" SEP "profiles" SEP "%s" SEP "save", g_home, name);
}
static void backup_dir_of(const char *name, char *out, size_t n) {
  if (is_main(name)) snprintf(out, n, "%s" SEP "backups", g_home);
  else snprintf(out, n, "%s" SEP "profiles" SEP "%s" SEP "backups", g_home, name);
}

static void home_file(const char *file, char *out, size_t n) { snprintf(out, n, "%s" SEP "%s", g_home, file); }

static bool read_line(const char *path, char *out, size_t n, int line) {
  FILE *f = fopen(path, "rb");
  if (!f) return false;
  char b[256];
  bool ok = false;
  for (int i = 0; i <= line && fgets(b, sizeof b, f); i++)
    if (i == line) {
      b[strcspn(b, "\r\n")] = 0;
      snprintf(out, n, "%s", b);
      ok = true;
    }
  fclose(f);
  return ok;
}

static bool write_text(const char *path, const char *text) {
  char tmp[1100];
  snprintf(tmp, sizeof tmp, "%s.part", path);
  FILE *f = fopen(tmp, "wb");
  if (!f) return false;
  bool ok = fputs(text, f) >= 0;
  if (fclose(f)) ok = false;
  return ok && plat_replace(tmp, path);
}

static bool same_file(const char *a, const char *b) {
  FILE *x = fopen(a, "rb"), *y = fopen(b, "rb");
  bool same = x && y;
  char p[8192], q[8192];
  while (same) {
    size_t i = fread(p, 1, sizeof p, x), j = fread(q, 1, sizeof q, y);
    if (i != j || memcmp(p, q, i)) same = false;
    if (!i) break;
  }
  if (x) fclose(x);
  if (y) fclose(y);
  return same;
}

static bool exists(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f) fclose(f);
  return f != NULL;
}

static bool backup_name_ok(const char *f) {
  if (strncmp(f, "save1-", 6) || strlen(f) > 40) return false;
  for (const char *c = f; *c; c++)
    if (!isalnum((unsigned char)*c) && *c != '-' && *c != '.' && *c != '_') return false;
  return strlen(f) > 10 && !strcmp(f + strlen(f) - 4, ".dat");
}

// A copy of the ranch's save in its backups folder (none when the newest is the same),
// the newest BACKUPS_KEEP kept, as tools/backup_save.sh does.
static void backup_now(const char *name, char *report, size_t rn) {
  char save[1200], dir[1100], path[1200];
  save_dir_of(name, save, sizeof save);
  snprintf(save + strlen(save), sizeof save - strlen(save), SEP "save1.dat");
  if (!exists(save)) return;
  backup_dir_of(name, dir, sizeof dir);
  plat_mkdir(dir);
  char files[64][64];
  int n = plat_list_dir(dir, ".dat", files, 64), k = 0;
  for (int i = 0; i < n; i++)
    if (backup_name_ok(files[i])) snprintf(files[k++], 64, "%s", files[i]);
  n = k;
  if (n) snprintf(path, sizeof path, "%s" SEP "%s", dir, files[n - 1]);
  if (!n || !same_file(path, save)) {
    char stamp[32];
    time_t t = time(NULL);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&t));
    snprintf(path, sizeof path, "%s" SEP "save1-%s.dat", dir, stamp);
    if (plat_copy_file(save, path)) {
      snprintf(files[n < 64 ? n++ : 63], 64, "save1-%s.dat", stamp);
      if (report) snprintf(report + strlen(report), rn - strlen(report), " backed up %s's save;", name);
    }
  }
  for (int i = 0; i < n - BACKUPS_KEEP; i++) {
    snprintf(path, sizeof path, "%s" SEP "%s", dir, files[i]);
    plat_unlink(path);
  }
}

// A restore noted for the next start: the backup goes over the save, after a backup of
// the save it replaces.
static void restore_waiting(char *report, size_t rn) {
  char note[1100], name[PROFILE_NAME * 2], file[80];
  home_file("restore.txt", note, sizeof note);
  if (!read_line(note, name, sizeof name, 0)) return;
  bool ok = read_line(note, file, sizeof file, 1) && backup_name_ok(file) && strlen(name) < PROFILE_NAME;
  plat_unlink(note);
  char dir[1100], from[1200], tmp[1200], save[1200];
  if (ok) {
    backup_dir_of(name, dir, sizeof dir);
    snprintf(from, sizeof from, "%s" SEP "%s", dir, file);
    save_dir_of(name, save, sizeof save);
    snprintf(save + strlen(save), sizeof save - strlen(save), SEP "save1.dat");
    snprintf(tmp, sizeof tmp, "%s.restore", save);
    ok = plat_copy_file(from, tmp); // first, as the backup below may trim it away
  }
  if (ok) {
    backup_now(name, report, rn);
    ok = plat_replace(tmp, save);
    if (!ok) plat_unlink(tmp);
  }
  if (report)
    snprintf(report + strlen(report), rn - strlen(report), ok ? " %s went back to %s;" : " could not take %s back to %s;",
             name, file);
}

void profile_pick(char *save_dir, size_t n, char *report, size_t rn) {
  if (report && rn) report[0] = 0;
  if (g_picked) {
    if (g_ready) save_dir_of(g_now, save_dir, n);
    return;
  }
  g_picked = true;
  const char *home = getenv("HMP_HOME");
  if (!save_dir[0] || !home || !*home) return; // no launcher: the game's own folder, one ranch
  snprintf(g_home, sizeof g_home, "%s", home);
  snprintf(g_main, sizeof g_main, "%s", save_dir);
  for (size_t k = strlen(g_home); k > 1 && plat_is_sep(g_home[k - 1]); k--) g_home[k - 1] = 0;
  for (size_t k = strlen(g_main); k > 1 && plat_is_sep(g_main[k - 1]); k--) g_main[k - 1] = 0;
  g_ready = true;
  char path[1100], name[64] = "";
  home_file("profile.txt", path, sizeof path);
  read_line(path, name, sizeof name, 0);
  char dir[1200];
  if (*name && !is_main(name) && strlen(name) < PROFILE_NAME) {
    save_dir_of(name, dir, sizeof dir);
    if (plat_is_dir(dir)) snprintf(g_now, sizeof g_now, "%s", name);
    else if (report) snprintf(report, rn, " no ranch called %s, playing Main;", name);
  }
  snprintf(g_next, sizeof g_next, "%s", g_now);
  restore_waiting(report, rn);
  if (!is_main(g_now)) backup_now(g_now, report, rn); // (the launcher backs up Main)
  save_dir_of(g_now, save_dir, n);
  if (report) snprintf(report + strlen(report), rn - strlen(report), " playing the ranch %s", g_now);
}

bool profile_ready(void) { return g_ready; }
const char *profile_now(void) { return g_now; }
const char *profile_next(void) { return g_next; }

bool profile_set_next(const char *name) {
  char path[1100], dir[1200], line[64];
  if (!g_ready || !name || strlen(name) >= PROFILE_NAME) return false;
  save_dir_of(name, dir, sizeof dir);
  if (!is_main(name) && !plat_is_dir(dir)) return false;
  home_file("profile.txt", path, sizeof path);
  snprintf(line, sizeof line, "%s\n", is_main(name) ? "Main" : name);
  if (!write_text(path, line)) return false;
  snprintf(g_next, sizeof g_next, "%s", is_main(name) ? "Main" : name);
  return true;
}

int profile_list(char names[][PROFILE_NAME], int max) {
  if (max <= 0) return 0;
  snprintf(names[0], PROFILE_NAME, "Main");
  if (!g_ready) return 1;
  // the folders in profiles/ (each has a save folder)
#ifdef _WIN32
  char pat[1100];
  snprintf(pat, sizeof pat, "%s\\profiles\\*", g_home);
  WIN32_FIND_DATAA fd;
  int n = 1;
  HANDLE h = FindFirstFileA(pat, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do
      if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.' &&
          strlen(fd.cFileName) < PROFILE_NAME && !is_main(fd.cFileName))
        snprintf(names[n++], PROFILE_NAME, "%s", fd.cFileName);
    while (n < max && FindNextFileA(h, &fd));
    FindClose(h);
  }
#else
  char dir[1100];
  snprintf(dir, sizeof dir, "%s/profiles", g_home);
  DIR *d = opendir(dir);
  int n = 1;
  for (struct dirent *e; d && n < max && (e = readdir(d));) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    if (e->d_name[0] != '.' && strlen(e->d_name) < PROFILE_NAME && !is_main(e->d_name) && plat_is_dir(p))
      snprintf(names[n++], PROFILE_NAME, "%s", e->d_name);
  }
  if (d) closedir(d);
#endif
  for (int i = 1; i < n; i++) // by name (insertion sort: a few)
    for (int j = i; j > 1 && strcasecmp(names[j - 1], names[j]) > 0; j--) {
      char t[PROFILE_NAME];
      memcpy(t, names[j], PROFILE_NAME);
      memcpy(names[j], names[j - 1], PROFILE_NAME);
      memcpy(names[j - 1], t, PROFILE_NAME);
    }
  return n;
}

bool profile_name_ok(const char *name, char *why, size_t n) {
  size_t len = name ? strlen(name) : 0;
  if (!len || len >= PROFILE_NAME) {
    snprintf(why, n, len ? "at most %d characters" : "give it a name", PROFILE_NAME - 1);
    return false;
  }
  if (name[0] == ' ' || name[len - 1] == ' ') {
    snprintf(why, n, "no space at the start or end");
    return false;
  }
  for (const char *c = name; *c; c++)
    if (!isalnum((unsigned char)*c) && *c != ' ' && *c != '-' && *c != '_') {
      snprintf(why, n, "letters, digits, spaces, - and _ only");
      return false;
    }
  char names[PROFILE_MAX + 4][PROFILE_NAME];
  int k = profile_list(names, PROFILE_MAX + 4);
  for (int i = 0; i < k; i++)
    if (!strcasecmp(names[i], name)) {
      snprintf(why, n, "there is a ranch called %s", names[i]);
      return false;
    }
  if (k >= PROFILE_MAX) {
    snprintf(why, n, "%d ranches at most", PROFILE_MAX);
    return false;
  }
  return true;
}

bool profile_new(const char *name, bool copy_this, char *why, size_t n) {
  if (!g_ready) {
    snprintf(why, n, "ranches need the Horsey MP launcher");
    return false;
  }
  if (!profile_name_ok(name, why, n)) return false;
  char dir[1100], from[1200], to[1200];
  snprintf(dir, sizeof dir, "%s" SEP "profiles", g_home);
  plat_mkdir(dir);
  snprintf(dir + strlen(dir), sizeof dir - strlen(dir), SEP "%s", name);
  plat_mkdir(dir);
  snprintf(dir + strlen(dir), sizeof dir - strlen(dir), SEP "save");
  plat_mkdir(dir);
  if (!plat_is_dir(dir)) {
    snprintf(why, n, "could not make its folder");
    return false;
  }
  char here[1100];
  save_dir_of(g_now, here, sizeof here);
  static const char *const k_files[2] = {"settings.xml", "save1.dat"};
  for (int i = 0; i < (copy_this ? 2 : 1); i++) {
    snprintf(from, sizeof from, "%s" SEP "%s", here, k_files[i]);
    snprintf(to, sizeof to, "%s" SEP "%s", dir, k_files[i]);
    if (exists(from) && !plat_copy_file(from, to)) {
      snprintf(why, n, "could not copy %s", k_files[i]);
      return false;
    }
  }
  return true;
}

int profile_backups(char files[][64], int max) {
  if (!g_ready || max <= 0) return 0;
  char dir[1100], all[64][64];
  backup_dir_of(g_now, dir, sizeof dir);
  int n = plat_list_dir(dir, ".dat", all, 64), k = 0;
  for (int i = n - 1; i >= 0 && k < max; i--) // newest first
    if (backup_name_ok(all[i])) snprintf(files[k++], 64, "%s", all[i]);
  return k;
}

void profile_backup_label(const char *file, char *out, size_t n) {
  int y, mo, d, h, mi, s;
  static const char *const k_mon[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  if (sscanf(file, "save1-%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6 && mo >= 1 && mo <= 12)
    snprintf(out, n, "%d %s %02d:%02d", d, k_mon[mo - 1], h, mi);
  else snprintf(out, n, "%s", file);
}

bool profile_restore_next(const char *file) {
  char path[1100], text[200];
  if (!g_ready) return false;
  home_file("restore.txt", path, sizeof path);
  if (!file || !*file) {
    plat_unlink(path);
    g_restore[0] = 0;
    return true;
  }
  if (!backup_name_ok(file)) return false;
  snprintf(text, sizeof text, "%s\n%s\n", g_now, file);
  if (!write_text(path, text)) return false;
  snprintf(g_restore, sizeof g_restore, "%s", file);
  return true;
}

const char *profile_restore_waiting(void) { return g_restore; }

bool profile_backups_dir(char *out, size_t n) {
  if (!g_ready || !out || !n) return false;
  backup_dir_of(g_now, out, n);
  plat_mkdir(out);
  return true;
}
