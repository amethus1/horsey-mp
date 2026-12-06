// Live horse races between players (src/mp.c).
#pragma once
#include "sdl_min.h"

#include <stdbool.h>

// Reads HMP_NAME, HMP_HOST (port to host on), HMP_JOIN (host:port), HMP_RACE (lane).
void mp_init(void);
// "mp ..." commands from the command file or HMP_SCRIPT. Returns false if not ours.
bool mp_command(const char *cmd, const char *rest);
// Once per frame, after the game drew it: network, race logic, and the mod's screens.
void mp_frame(SDL_Renderer *r, int out_w, int out_h, int win_w, int win_h);
// Real input before the game sees it. Returns true when the mod used it.
bool mp_event(const SDL_Event *e);
void mp_shutdown(void);
