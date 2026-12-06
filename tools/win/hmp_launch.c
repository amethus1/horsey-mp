// Starts Horsey Game on Windows with the mod loaded: the Windows side of
// tools/launch.sh. The Steam install is never modified: the game runs from where
// Steam put it, and the mod (hmp.dll) is loaded into it before its first
// instruction, with its own save folder.
//
//   hmp_launch.exe [NAME]           NAME defaults to PLAY_AS, else "play"
//
// Each NAME gets run\NAME\ next to this program, with its own save (save\), log
// (hook.log), screenshots (shots\) and draw dumps (dumps\). The first launch seeds
// save\ with a copy of your real save (save\save1.dat next to the game, or
// %APPDATA%\CaptainGames\Horse\save1.dat), so your real ranch is never written to.
//
// Optional environment, as on macOS:
//   HORSEY_GAME_EXE=C:\...\Crispr.exe   the game, when it is not found in Steam
//   SEED=OTHER     seed a new copy's save from run\OTHER instead of your save
//   MUTE=1         seed the copy's settings with sound off
//   WIN=X,Y,W,H    seed the window position and size (default 80,80,1440,810)
//   HMP_RELAY, HMP_NAME, HMP_HOST, HMP_JOIN, HMP_SCRIPT ...   passed on to the mod
//   HMP_CWD=run    start the game in run\NAME instead of its own folder
//   FOREGROUND=1   wait until the game ends
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define STEAM_APP_ID L"3602570"
#define PATHN 1024

static void say(const wchar_t *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfwprintf(stdout, fmt, ap);
  va_end(ap);
  fputwc(L'\n', stdout);
  fflush(stdout);
}

static int fail(const wchar_t *what) {
  DWORD e = GetLastError();
  wchar_t msg[512] = L"";
  if (e) FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, e, 0,
                        msg, 512, NULL);
  fwprintf(stderr, L"%ls%ls%ls\n", what, e ? L": " : L"", msg);
  return 1;
}

static bool exists(const wchar_t *p) { return GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }

static bool is_dir(const wchar_t *p) {
  DWORD a = GetFileAttributesW(p);
  return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void dir_of(wchar_t *path) {
  wchar_t *s = wcsrchr(path, L'\\');
  if (s) *s = 0;
}

static bool read_small(const wchar_t *path, char *out, size_t cap) {
  FILE *f = _wfopen(path, L"rb");
  if (!f) return false;
  size_t n = fread(out, 1, cap - 1, f);
  fclose(f);
  out[n] = 0;
  return true;
}

// ------------------------------------------------------------------ finding the game

// The value after "key" on a line of a Steam .vdf/.acf file: "key"  "value".
static bool vdf_value(const char *line, const char *key, char *out, size_t cap) {
  char pat[64];
  snprintf(pat, sizeof pat, "\"%s\"", key);
  const char *p = strstr(line, pat);
  if (!p) return false;
  p = strchr(p + strlen(pat), '"');
  if (!p) return false;
  p++;
  size_t n = 0;
  while (*p && *p != '"' && n + 1 < cap) {
    if (p[0] == '\\' && p[1] == '\\') p++; // paths are written with doubled backslashes
    out[n++] = *p++;
  }
  out[n] = 0;
  return n > 0;
}

// The game's .exe in its folder: Horsey.exe (the Steam build for Windows) or
// Crispr.exe, else the one .exe next to SDL3.dll.
static bool exe_in(const wchar_t *dir, wchar_t *out) {
  wchar_t p[PATHN];
  static const wchar_t *const names[] = {L"Horsey.exe", L"Crispr.exe"};
  for (int i = 0; i < 2; i++) {
    _snwprintf(p, PATHN, L"%ls\\%ls", dir, names[i]);
    if (exists(p)) {
      wcscpy(out, p);
      return true;
    }
  }
  _snwprintf(p, PATHN, L"%ls\\SDL3.dll", dir);
  if (!exists(p)) return false;
  _snwprintf(p, PATHN, L"%ls\\*.exe", dir);
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(p, &fd);
  if (h == INVALID_HANDLE_VALUE) return false;
  bool found = false;
  do {
    const wchar_t *n = fd.cFileName;
    if (_wcsnicmp(n, L"unins", 5) && !wcsstr(n, L"rash") && !wcsstr(n, L"etup") &&
        !wcsstr(n, L"edist")) {
      _snwprintf(out, PATHN, L"%ls\\%ls", dir, n);
      found = true;
    }
  } while (!found && FindNextFileW(h, &fd));
  FindClose(h);
  return found;
}

// In one Steam library: steamapps\appmanifest_<id>.acf names the game's folder.
static bool game_in_library(const wchar_t *lib, wchar_t *out) {
  wchar_t p[PATHN];
  _snwprintf(p, PATHN, L"%ls\\steamapps\\appmanifest_" STEAM_APP_ID L".acf", lib);
  static char buf[65536];
  wchar_t dir[PATHN];
  if (read_small(p, buf, sizeof buf)) {
    for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
      char inst[512];
      if (vdf_value(line, "installdir", inst, sizeof inst)) {
        wchar_t w[512];
        MultiByteToWideChar(CP_UTF8, 0, inst, -1, w, 512);
        _snwprintf(dir, PATHN, L"%ls\\steamapps\\common\\%ls", lib, w);
        if (exe_in(dir, out)) return true;
      }
    }
  }
  _snwprintf(dir, PATHN, L"%ls\\steamapps\\common\\Horsey Game", lib);
  return exe_in(dir, out);
}

static bool steam_path(wchar_t *out) {
  DWORD n = PATHN * sizeof(wchar_t);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                   NULL, out, &n) == ERROR_SUCCESS) {
    for (wchar_t *c = out; *c; c++)
      if (*c == L'/') *c = L'\\';
    return true;
  }
  n = PATHN * sizeof(wchar_t);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath",
                   RRF_RT_REG_SZ, NULL, out, &n) == ERROR_SUCCESS)
    return true;
  wcscpy(out, L"C:\\Program Files (x86)\\Steam");
  return is_dir(out);
}

static bool find_game(wchar_t *out) {
  wchar_t env[PATHN];
  if (GetEnvironmentVariableW(L"HORSEY_GAME_EXE", env, PATHN) && env[0]) {
    if (is_dir(env)) return exe_in(env, out);
    wcscpy(out, env);
    return exists(out);
  }
  wchar_t steam[PATHN];
  if (!steam_path(steam)) return false;
  if (game_in_library(steam, out)) return true;
  // the other libraries: steamapps\libraryfolders.vdf, "path" lines
  wchar_t p[PATHN];
  _snwprintf(p, PATHN, L"%ls\\steamapps\\libraryfolders.vdf", steam);
  static char buf[65536];
  if (!read_small(p, buf, sizeof buf)) return false;
  // the paths first: game_in_library uses strtok too
  static wchar_t libs[32][PATHN];
  int n = 0;
  for (char *line = strtok(buf, "\n"); line && n < 32; line = strtok(NULL, "\n")) {
    char lib[512];
    if (vdf_value(line, "path", lib, sizeof lib))
      MultiByteToWideChar(CP_UTF8, 0, lib, -1, libs[n++], PATHN);
  }
  for (int i = 0; i < n; i++)
    if (game_in_library(libs[i], out)) return true;
  return false;
}

// ------------------------------------------------------------------ the copy's folder

static bool copy_if_missing(const wchar_t *from, const wchar_t *to) {
  return !exists(to) && exists(from) && CopyFileW(from, to, TRUE);
}

static void seed_save(const wchar_t *home, const wchar_t *game_dir, const wchar_t *run,
                      const wchar_t *save) {
  wchar_t to[PATHN], from[PATHN], seed[64];
  _snwprintf(to, PATHN, L"%ls\\save1.dat", save);
  if (GetEnvironmentVariableW(L"SEED", seed, 64) && seed[0]) {
    _snwprintf(from, PATHN, L"%ls\\run\\%ls\\save\\save1.dat", home, seed);
    if (copy_if_missing(from, to)) say(L"Seeded %ls from %ls's save.", save, seed);
  }
  // the Steam build for Windows keeps its save in "save" next to Horsey.exe
  _snwprintf(from, PATHN, L"%ls\\save\\save1.dat", game_dir);
  if (copy_if_missing(from, to)) say(L"Seeded %ls with a copy of your save.", save);
  wchar_t appdata[PATHN];
  if (SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata) == S_OK) {
    _snwprintf(from, PATHN, L"%ls\\CaptainGames\\Horse\\save1.dat", appdata);
    if (copy_if_missing(from, to)) say(L"Seeded %ls with a copy of your save.", save);
  }
  _snwprintf(to, PATHN, L"%ls\\settings.xml", save);
  if (!exists(to)) {
    int x = 80, y = 80, w = 1440, h = 810;
    wchar_t v[64];
    if (GetEnvironmentVariableW(L"WIN", v, 64)) swscanf(v, L"%d,%d,%d,%d", &x, &y, &w, &h);
    int vol = 100;
    if (GetEnvironmentVariableW(L"MUTE", v, 64) && !wcscmp(v, L"1")) vol = 0;
    FILE *f = _wfopen(to, L"w");
    if (f) {
      fprintf(f,
              "<settings lang=\"en\" sound=\"1\" volume=\"%d\" music=\"%d\" fullscreen=\"0\" "
              "winx=\"%d\" winy=\"%d\" winw=\"%d\" winh=\"%d\" vsync=\"1\" "
              "background_draw=\"1\" background_sim=\"1\" />\n",
              vol, vol, x, y, w, h);
      fclose(f);
    }
  }
  _snwprintf(to, PATHN, L"%ls\\steam_appid.txt", run);
  FILE *f = _wfopen(to, L"w");
  if (f) {
    fputs("3602570\n", f);
    fclose(f);
  }
}

// The whole of a file (at most 64 MB), for comparing two saves. Free it.
static char *read_all(const wchar_t *path, size_t *n) {
  FILE *f = _wfopen(path, L"rb");
  if (!f) return NULL;
  char *buf = NULL;
  if (fseek(f, 0, SEEK_END) == 0) {
    long len = ftell(f);
    if (len >= 0 && len <= (64L << 20) && fseek(f, 0, SEEK_SET) == 0) {
      buf = malloc((size_t)len + 1);
      if (buf && fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        buf = NULL;
      }
      *n = (size_t)len;
    }
  }
  fclose(f);
  return buf;
}

static int cmp_names(const void *a, const void *b) {
  return wcscmp((const wchar_t *)a, (const wchar_t *)b);
}

// A copy of the save at each launch, in run\NAME\backups\save1-DATE.dat: the newest
// BACKUPS_KEEP (default 5) kept, nothing copied when the save is as the newest backup.
// (tools/backup_save.sh does the same on the Mac.) To go back to one: with the game
// closed, copy it over run\NAME\save\save1.dat.
static void backup_save(const wchar_t *run, const wchar_t *save) {
  wchar_t src[PATHN], bk[PATHN], pat[PATHN], p[PATHN];
  _snwprintf(src, PATHN, L"%ls\\save1.dat", save);
  if (!exists(src)) return;
  int keep = 5;
  wchar_t v[16];
  if (GetEnvironmentVariableW(L"BACKUPS_KEEP", v, 16) && _wtoi(v) > 0) keep = _wtoi(v);
  _snwprintf(bk, PATHN, L"%ls\\backups", run);
  CreateDirectoryW(bk, NULL);
  enum { MAXB = 256 };
  static wchar_t names[MAXB][64];
  int n = 0;
  WIN32_FIND_DATAW fd;
  _snwprintf(pat, PATHN, L"%ls\\save1-*.dat", bk);
  HANDLE h = FindFirstFileW(pat, &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && wcslen(fd.cFileName) < 64 && n < MAXB)
        wcscpy(names[n++], fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  qsort(names, (size_t)n, sizeof names[0], cmp_names); // by name: oldest first
  bool same = false;
  if (n) {
    _snwprintf(p, PATHN, L"%ls\\%ls", bk, names[n - 1]);
    size_t na = 0, nb = 0;
    char *a = read_all(src, &na), *b = read_all(p, &nb);
    same = a && b && na == nb && !memcmp(a, b, na);
    free(a);
    free(b);
  }
  if (!same) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    _snwprintf(p, PATHN, L"%ls\\save1-%04u%02u%02u-%02u%02u%02u.dat", bk, t.wYear, t.wMonth, t.wDay,
               t.wHour, t.wMinute, t.wSecond);
    if (CopyFileW(src, p, TRUE) && n < MAXB) {
      wcscpy(names[n++], p + wcslen(bk) + 1);
    } else {
      say(L"Note: could not back up the save.");
    }
  }
  for (int i = 0; i < n - keep; i++) {
    _snwprintf(p, PATHN, L"%ls\\%ls", bk, names[i]);
    DeleteFileW(p);
  }
}

static bool still_running(const wchar_t *run, const wchar_t *game) {
  wchar_t p[PATHN];
  _snwprintf(p, PATHN, L"%ls\\pid", run);
  char buf[32];
  if (!read_small(p, buf, sizeof buf)) return false;
  DWORD pid = (DWORD)strtoul(buf, NULL, 10);
  if (!pid) return false;
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
  if (!h) return false;
  bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
  wchar_t img[PATHN];
  DWORD n = PATHN;
  // a recycled pid belongs to some other program
  if (alive && QueryFullProcessImageNameW(h, 0, img, &n)) alive = !_wcsicmp(img, game);
  CloseHandle(h);
  return alive;
}

// ------------------------------------------------------------------ loading the mod

// Loads dll into the suspended process: a thread of its own calls LoadLibraryW.
// (The process's own start-up runs first in that thread, so the game's imports,
// SDL3.dll among them, are loaded by the time the mod's DllMain runs.)
static bool inject(HANDLE proc, const wchar_t *dll) {
  size_t bytes = (wcslen(dll) + 1) * sizeof(wchar_t);
  void *mem = VirtualAllocEx(proc, NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!mem) return false;
  bool ok = false;
  if (WriteProcessMemory(proc, mem, dll, bytes, NULL)) {
    LPTHREAD_START_ROUTINE load = (LPTHREAD_START_ROUTINE)(void (*)(void))GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW");
    HANDLE t = CreateRemoteThread(proc, NULL, 0, load, mem, 0, NULL);
    if (t) {
      if (WaitForSingleObject(t, 60000) == WAIT_OBJECT_0) {
        DWORD code = 0;
        ok = GetExitCodeThread(t, &code) && code != 0; // the module handle's low half
        if (!ok) SetLastError(ERROR_DLL_INIT_FAILED);
      } else {
        SetLastError(ERROR_TIMEOUT);
      }
      CloseHandle(t);
    }
  }
  DWORD e = GetLastError();
  VirtualFreeEx(proc, mem, 0, MEM_RELEASE);
  SetLastError(e);
  return ok;
}

int wmain(int argc, wchar_t **argv) {
  wchar_t name[64] = L"play";
  if (argc > 1) wcsncpy(name, argv[1], 63);
  else if (!GetEnvironmentVariableW(L"PLAY_AS", name, 64) || !name[0]) wcscpy(name, L"play");
  name[63] = 0;
  for (const wchar_t *c = name; *c; c++)
    if (!iswalnum(*c) && *c != L'_' && *c != L'-') {
      fwprintf(stderr, L"Bad name: %ls (letters, digits, _ and - only)\n", name);
      return 1;
    }

  // the mod's folder: where this program is
  wchar_t home[PATHN], dll[PATHN];
  GetModuleFileNameW(NULL, home, PATHN);
  dir_of(home);
  _snwprintf(dll, PATHN, L"%ls\\hmp.dll", home);
  if (!exists(dll)) {
    fwprintf(stderr, L"hmp.dll is missing: it goes next to hmp_launch.exe (%ls).\n", home);
    return 1;
  }

  wchar_t game[PATHN];
  if (!find_game(game)) {
    fwprintf(stderr,
             L"Horsey Game was not found in your Steam libraries.\n"
             L"Set HORSEY_GAME_EXE to the game's .exe or folder (Steam > Horsey Game > Manage >\n"
             L"Browse local files), e.g.  set HORSEY_GAME_EXE=D:\\Games\\Horsey Game\n");
    return 1;
  }
  wchar_t game_dir[PATHN];
  wcscpy(game_dir, game);
  dir_of(game_dir);
  say(L"Game: %ls", game);

  wchar_t run[PATHN], save[PATHN];
  _snwprintf(run, PATHN, L"%ls\\run", home);
  CreateDirectoryW(run, NULL);
  _snwprintf(run, PATHN, L"%ls\\run\\%ls", home, name);
  CreateDirectoryW(run, NULL);
  _snwprintf(save, PATHN, L"%ls\\save", run);
  CreateDirectoryW(save, NULL);
  if (still_running(run, game)) {
    fwprintf(stderr, L"Horsey MP (%ls) is already running.\n", name);
    return 1;
  }
  seed_save(home, game_dir, run, save);
  backup_save(run, save);

  // The Steam build for Windows has SDL3 built into Horsey.exe (no SDL3.dll next to
  // it). Its SDL then takes its functions from the library SDL3_DYNAMIC_API names:
  // hmp.dll, which passes the game on to the SDL3.dll in this folder with our hooks
  // in place (src/hook.c). Either way hmp.dll needs SDL3.dll, so this folder goes
  // first on the game's PATH.
  {
    wchar_t p[PATHN];
    _snwprintf(p, PATHN, L"%ls\\SDL3.dll", game_dir);
    if (!exists(p)) {
      _snwprintf(p, PATHN, L"%ls\\SDL3.dll", home);
      if (!exists(p)) {
        fwprintf(stderr, L"SDL3.dll is missing: it goes next to hmp_launch.exe (%ls).\n", home);
        return 1;
      }
      SetEnvironmentVariableW(L"SDL3_DYNAMIC_API", dll);
    }
    static wchar_t path[32768];
    int n = _snwprintf(path, 32768, L"%ls;", home);
    if (n > 0) GetEnvironmentVariableW(L"PATH", path + n, 32768 - (DWORD)n);
    SetEnvironmentVariableW(L"PATH", path);
  }

  // what the mod reads (src/hook.c, src/mp.c), the rest of our environment passed on
  wchar_t prof[PATHN], v[PATHN];
  _snwprintf(prof, PATHN, L"%ls\\", save);
  SetEnvironmentVariableW(L"HMP_HOME", run);
  SetEnvironmentVariableW(L"HMP_PROFILE", prof);
  SetEnvironmentVariableW(L"SteamAppId", STEAM_APP_ID);
  SetEnvironmentVariableW(L"SteamGameId", STEAM_APP_ID);
  if (!GetEnvironmentVariableW(L"HMP_RELAY", v, PATHN) || !v[0]) {
    wchar_t p[PATHN];
    char relay[256];
    _snwprintf(p, PATHN, L"%ls\\relay\\default.txt", home);
    if (read_small(p, relay, sizeof relay)) {
      char *e = relay + strcspn(relay, " \t\r\n");
      *e = 0;
      if (relay[0]) {
        MultiByteToWideChar(CP_UTF8, 0, relay, -1, v, PATHN);
        SetEnvironmentVariableW(L"HMP_RELAY", v);
        say(L"Relay: %ls", v);
      }
    }
  }
  bool cwd_run = GetEnvironmentVariableW(L"HMP_CWD", v, PATHN) && !_wcsicmp(v, L"run");

  wchar_t cmdline[PATHN + 8];
  _snwprintf(cmdline, PATHN + 8, L"\"%ls\"", game);
  STARTUPINFOW si;
  PROCESS_INFORMATION pi;
  memset(&si, 0, sizeof si);
  si.cb = sizeof si;
  if (!CreateProcessW(game, cmdline, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL,
                      cwd_run ? run : game_dir, &si, &pi))
    return fail(L"Could not start the game");

  BOOL wow = FALSE;
  if (IsWow64Process(pi.hProcess, &wow) && wow) {
    TerminateProcess(pi.hProcess, 1);
    SetLastError(0);
    return fail(L"This is a 32-bit build of the game; the mod is built for 64-bit");
  }
  if (!inject(pi.hProcess, dll)) {
    DWORD e = GetLastError();
    TerminateProcess(pi.hProcess, 1);
    SetLastError(e);
    fwprintf(stderr, L"The mod did not load into the game (see %ls\\hook.log if it exists).\n"
                     L"An SDL3.dll older than 3.2 is one cause.\n", run);
    return fail(L"Loading hmp.dll");
  }
  ResumeThread(pi.hThread);

  wchar_t p[PATHN];
  _snwprintf(p, PATHN, L"%ls\\pid", run);
  FILE *f = _wfopen(p, L"w");
  if (f) {
    fprintf(f, "%lu\n", (unsigned long)pi.dwProcessId);
    fclose(f);
  }
  say(L"Started %ls (pid %lu). Log: %ls\\hook.log", name, (unsigned long)pi.dwProcessId, run);
  say(L"In the game, press Tab for the multiplayer panel.");

  if (GetEnvironmentVariableW(L"FOREGROUND", v, PATHN) && !wcscmp(v, L"1")) {
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    say(L"The game ended (exit code %lu).", (unsigned long)code);
  }
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return 0;
}
