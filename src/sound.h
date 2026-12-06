// Sound (src/sound.c): muting the game while it runs, and the mod's own chimes.
#pragma once
#include "sdl_min.h"

#include <stdbool.h>

// The hook on SDL_OpenAudioDeviceStream (src/hook.c) hands over each stream the game opens.
void sound_game_stream(SDL_AudioStream *s);
// Mute: the game's sound and the chimes, from now on.
void sound_set_muted(bool muted);
bool sound_muted(void);
// A short chime, unless muted or chimes are off (sound_chimes).
enum { CHIME_READY, CHIME_GO, CHIME_TRADE, CHIME_CHAT };
void sound_chime(int kind);
extern bool g_chimes;
