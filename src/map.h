// The other players on the map (src/map.c): each copy sends where its truck is and
// how the game drew it; every copy draws the others' trucks into its own map, with
// their names and what they are doing, or an arrow at the window's edge when they
// are off screen.
#pragma once
#include "race.h"
#include "sdl_min.h"

#include <stdbool.h>
#include <stdint.h>

// Called from the draw hook before each of the game's draws.
void map_on_geometry(SDL_Renderer *r, SDL_Texture *t, const float *xy, int xy_stride,
                     const SDL_FColor *color, int color_stride, const float *uv, int uv_stride,
                     int nv);
// Once per frame after the game drew it: the trucks not drawn yet, and the labels.
void map_end_frame(SDL_Renderer *r);
// Off while the mod's own screens cover the game.
void map_set_enabled(bool on);

// My truck, for the network. Returns the length, or -1 if cap is too small. Sent
// often while on the map, rarely elsewhere (the last place it was seen).
int map_encode(uint8_t *buf, int cap, uint32_t t_ms);
bool map_on_now(void);   // my truck was on the map in the last frame
bool map_moving(void);   // ... and moved in the last second
// Another player's truck from the network.
bool map_decode(uint32_t id, const uint8_t *buf, int len);
// Each frame, before map_end_frame: the players to show (others not named are
// hidden), with a line about what they are doing ("" for none).
void map_begin_players(void);
void map_player(uint32_t id, const char *name, const char *doing, Rgba col);
// The player whose truck is drawn at (px, py), output px, or 0. The truck under the
// mouse gets a "click to trade" line.
uint32_t map_truck_at(float px, float py);
void map_mouse(float px, float py);
// The other players' trucks shown now (world px), for the world map. Returns how many.
typedef struct {
  char name[24];
  Rgba col;
  float x, y;
  bool on_map; // false: parked in a place (where they were last seen on the map)
} MapOther;
int map_others(MapOther *out, int max);
// The panel is open this frame, over x0..x1, y0..y1 (output px): labels at the edge keep clear.
void map_panel_at(float x0, float y0, float x1, float y1);
// Where a box w wide at x goes to keep clear of a panel over px0..px1 (a gap beside it), on a
// screen W wide: beside the panel on the side with more room (the other if that one is too
// narrow), or x if it does not overlap.
float map_dodge(float x, float w, float px0, float px1, float gap, float W);
// Boxes of the map labels drawn this frame (output px), so other edge pills avoid them.
int map_edge_boxes(SDL_FRect *out, int max);
