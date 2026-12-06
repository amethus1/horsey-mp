// Sound: see sound.h. The SDL3 audio functions are looked up at run time
// (plat_sdl_sym), so the mod loads whatever the SDL3 it finds can do.
#include "sound.h"
#include "hmp.h"
#include "plat.h"

#include <math.h>
#include <stdint.h>

typedef SDL_AudioStream *(*OpenFn)(SDL_AudioDeviceID, const SDL_AudioSpec *, SDL_AudioStreamCallback, void *);
typedef bool (*PutFn)(SDL_AudioStream *, const void *, int);
typedef bool (*GainFn)(SDL_AudioStream *, float);
typedef bool (*ResumeFn)(SDL_AudioStream *);
typedef int (*QueuedFn)(SDL_AudioStream *);

#define GAME_STREAMS 8
static SDL_AudioStream *g_game[GAME_STREAMS];
static int g_ngame;
static bool g_muted;
static bool g_opening_own; // the chimes' own stream is not the game's
bool g_chimes = true;

static void apply_gain(SDL_AudioStream *s) {
  static GainFn gain;
  if (!gain) gain = (GainFn)(uintptr_t)plat_sdl_sym("SDL_SetAudioStreamGain");
  if (gain && s) gain(s, g_muted ? 0.0f : 1.0f);
}

void sound_game_stream(SDL_AudioStream *s) {
  if (g_opening_own || !s) return;
  if (g_ngame < GAME_STREAMS) g_game[g_ngame++] = s;
  hmp_log("sound: the game opened audio stream %d", g_ngame);
  if (g_muted) apply_gain(s);
}

void sound_set_muted(bool muted) {
  if (muted == g_muted) return;
  g_muted = muted;
  for (int i = 0; i < g_ngame; i++) apply_gain(g_game[i]);
  hmp_log("sound: %s", muted ? "muted" : "on");
}

bool sound_muted(void) { return g_muted; }

// ---- chimes: a soft bell, one note or two, made here

#define RATE 44100

static SDL_AudioStream *chime_stream(void) {
  static SDL_AudioStream *s;
  static bool tried;
  if (s || tried) return s;
  tried = true;
  OpenFn open = (OpenFn)(uintptr_t)plat_sdl_sym("SDL_OpenAudioDeviceStream");
  ResumeFn resume = (ResumeFn)(uintptr_t)plat_sdl_sym("SDL_ResumeAudioStreamDevice");
  if (!open || !resume) return NULL;
  SDL_AudioSpec spec = {SDL_AUDIO_F32, 1, RATE};
  g_opening_own = true;
  s = open(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
  g_opening_own = false;
  if (s) resume(s);
  else hmp_log("sound: no stream for the chimes");
  return s;
}

// One bell note into buf from sample `at`: a quick rise, a long fade, a little of the
// octave above.
static void bell(float *buf, int n, int at, float hz, float len_s, float amp) {
  int len = (int)(len_s * RATE);
  for (int i = 0; i < len && at + i < n; i++) {
    float t = (float)i / RATE;
    float env = (t < 0.006f ? t / 0.006f : 1.0f) * expf(-t * 7.0f);
    float v = sinf(2.0f * 3.14159265f * hz * t) + 0.25f * sinf(2.0f * 3.14159265f * hz * 2.0f * t);
    buf[at + i] += amp * env * v;
  }
}

void sound_chime(int kind) {
  if (g_muted || !g_chimes) return;
  SDL_AudioStream *s = chime_stream();
  PutFn put = (PutFn)(uintptr_t)plat_sdl_sym("SDL_PutAudioStreamData");
  QueuedFn queued = (QueuedFn)(uintptr_t)plat_sdl_sym("SDL_GetAudioStreamQueued");
  if (!s || !put) return;
  if (queued && queued(s) > RATE * (int)sizeof(float)) return; // a second waiting already
  static float buf[RATE * 3 / 4];
  int n = (int)(sizeof buf / sizeof buf[0]);
  for (int i = 0; i < n; i++) buf[i] = 0;
  switch (kind) {
  case CHIME_READY: bell(buf, n, 0, 659.3f, 0.5f, 0.12f); break;                   // E5
  case CHIME_GO: bell(buf, n, 0, 880.0f, 0.4f, 0.12f); bell(buf, n, RATE / 8, 1318.5f, 0.6f, 0.12f); break;
  case CHIME_TRADE: bell(buf, n, 0, 523.3f, 0.4f, 0.12f); bell(buf, n, RATE / 7, 784.0f, 0.6f, 0.12f); break;
  default: bell(buf, n, 0, 1046.5f, 0.3f, 0.07f); break;                           // chat: one quiet C6
  }
  put(s, buf, (int)sizeof buf);
}
