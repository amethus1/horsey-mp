// A stand-in for Horsey Game, for testing the Windows loader without the game: a
// small SDL3 program that does what the mod hooks (asks for its save folder, makes
// a renderer, draws, polls events, quits). tools/win/test/run_test.ps1 starts it
// through hmp_launch.exe and checks what the mod did. CI runs it on Windows.
#include "../../../src/sdl_min.h"

#include <stdio.h>
#include <string.h>

// the rest of what this program needs from SDL3 (src/sdl_min.h has the mod's part)
bool SDL_Init(Uint32 flags);
SDL_Window *SDL_CreateWindow(const char *title, int w, int h, Uint64 flags);
void SDL_DestroyRenderer(SDL_Renderer *r);
void SDL_DestroyWindow(SDL_Window *w);
void SDL_free(void *p);
void SDL_Delay(Uint32 ms);
#define SDL_INIT_VIDEO 0x20u

int main(void) {
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    printf("fake game: SDL_Init failed: %s\n", SDL_GetError());
    return 2;
  }
  char *pref = SDL_GetPrefPath("CaptainGames", "Horse");
  printf("fake game: save folder %s\n", pref ? pref : "(none)");
  if (pref) { // a "save", to show where the game writes
    char path[1024];
    snprintf(path, sizeof path, "%ssave1.dat", pref);
    FILE *f = fopen(path, "ab");
    if (f) fclose(f);
    SDL_free(pref);
  }
  SDL_Window *w = SDL_CreateWindow("Fake Horsey", 640, 360, 0);
  SDL_Renderer *r = w ? SDL_CreateRenderer(w, NULL) : NULL;
  if (!r && w) r = SDL_CreateRenderer(w, "software");
  if (!r) {
    printf("fake game: no renderer: %s\n", SDL_GetError());
    return 3;
  }
  int frames = 0;
  for (bool quit = false; !quit && frames < 3600; frames++) {
    SDL_Event e;
    while (SDL_PollEvent(&e))
      if (e.type == SDL_EVENT_QUIT) quit = true;
    SDL_SetRenderDrawColor(r, 60, 120, 60, 255);
    SDL_RenderClear(r);
    SDL_SetRenderDrawColor(r, 200, 160, 90, 255);
    SDL_FRect box = {(float)(frames % 600), 150, 40, 30};
    SDL_RenderFillRect(r, &box);
    SDL_RenderPresent(r);
    SDL_Delay(16);
  }
  printf("fake game: %d frames\n", frames);
  SDL_DestroyRenderer(r);
  SDL_DestroyWindow(w);
  SDL_Quit();
  return 0;
}
