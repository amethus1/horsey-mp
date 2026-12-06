// The world map, a wider map view, and the wild animals (src/worldmap.c).
//
//   M            the whole world on one screen: the land, every place, your truck and
//                the other players'. Click a place to go in (from the map), right-click
//                to pin a waypoint: an arrow at the edge of the map view points to it
//                until the truck gets there. The wheel zooms the world map.
//   the wheel    over the map view: up to 2x wider (Options: Map view).
//   wild animals the mouse over one on the map shows its card (genes, as for the
//                ranch's horses); rare ones (not a horse, or a horse with an unusual
//                gene) get a ring and a word, and an arrow when they are near but off
//                screen (Options: Wild radar).
//
// What the game keeps, read from memory (Apple-silicon build 27098912, and Horsey.exe of
// the same build with the offsets in worldmap.c; each address is
// checked against the game's own instructions first, and everything is off on other
// builds):
//   game +0xa8    vector<MapThing*>: +8 kind (0 a wild animal, 1 the truck, 2 a
//                 building, its +0xc the place's index), +0x28 x, y (world px);
//                 a wild animal's +0x80 -> its Animal (as the trailer's)
//   game +0x268   the tile grid: 0x28 bytes a tile, +0 the kind, +8 the sprite;
//                 +0x270 its width, +0x274 its height, in 32 px tiles
//   game +0x104   the map's zoom: the game sets it each update (1 on the ground, 0.5 from
//                 the balloon) and its map drawing (+44d24) works out the camera from it.
//                 The wider view writes it as the map is drawn and puts the game's own
//                 back once the frame is drawn: the balloon goes up or down only when
//                 the zoom is exactly the game's (+4433c, +444ec).
#pragma once
#include "sdl_min.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Each frame, over the game and under the mod's panel: the radar, the waypoint, and the
// world map when open.
void wm_draw(SDL_Renderer *r);
bool wm_open(void);
bool wm_available(void);
void wm_toggle(void);
// Input (output px for the mouse). Each returns true when it took the event.
bool wm_key(const SDL_Event *e);        // M (and Escape while the world map is open)
bool wm_mouse(const SDL_Event *e, float px, float py);
bool wm_wheel(float dy);
// From the draw hook, as the game clears the screen: the wider map view.
void wm_on_clear(void);
// After the frame is drawn (and the mod's boxes with it): the game's zoom back.
void wm_frame_end(void);
// The game has read its events (SDL_PollEvent has no more), its update is next: the
// mouse it reads, for the wider view.
void wm_events_done(void);
// The zoom the game's map is drawn at now (1: the game's normal view; less: wider).
float wm_zoom_now(void);
// The wild animal drawn under (px, py), output px: its Animal (0: none) and its box.
uint64_t wm_wild_at(float px, float py, float box[4]);

void wm_debug(void); // mp wild: the wild animals on screen, in the log

// Options.
extern bool g_wild_radar;
int wm_wider(void); // 0 normal, 1: 1.5x wider, 2: 2x wider
void wm_set_wider(int k);

// ---- pure parts (unit tests)
// The colour of a tile on the world map (0xRRGGBB).
uint32_t wm_tile_rgb(int kind, int sprite);
// Runs of one colour along each row of a w x h grid of colours: x0, x1 (end, not in
// it), y and colour for each. Returns how many (at most max).
typedef struct {
  uint16_t x0, x1, y;
  uint32_t rgb;
} WmRun;
int wm_runs(const uint32_t *rgb, int w, int h, WmRun *out, int max);
// Is an animal rare (not a horse, or a horse with an unusual gene)? tag: a word or two
// for it ("Giraffe", "Two legs", "Speed x1.25").
bool wm_rare(const char *kind, const char traits[][24], int ntraits, char *tag, size_t n);
// Where to put a marker for a point off screen: on a w x h screen's edge (inset by
// mx, my), in the point's direction from the centre. Returns false if the point is on
// screen (then ex, ey are the point).
bool wm_edge(float sx, float sy, float w, float h, float mx, float my, float *ex, float *ey);
