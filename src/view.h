// What the mod draws itself (src/view.c): the shared race, and a small UI toolkit
// for the multiplayer panel.
#pragma once
#include "race.h"
#include "sdl_min.h"

typedef struct {
  bool used;
  const HorsePose *pose; // NULL or invalid: nothing to draw yet
  char name[40];
  Rgba col;
  int place;  // 1 = winner, 0 = none yet
  int frames; // finish time in frames, -1 = did not finish
} ViewLane;

typedef struct {
  ViewLane lane[RACE_LANES];
  int lanes;   // lanes in this race (lane[0 .. lanes-1])
  float cam_x; // track x of the view's left edge
} RaceView;

// The shared race, over the whole window, in the game's own style.
void view_race(SDL_Renderer *r, int out_w, int out_h, const RaceView *v);
// Where a horse in this race view is: its anchor's track x.
float view_track_x(float progress);
// A horse anywhere: anchor at (ax, ground) output px, s output px per world unit, the
// number on its cloth shown as `number` (1..5, else its own).
void view_horse(SDL_Renderer *r, const HorsePose *h, float ax, float ground, float s, int number);
// World y of a lane's band in the race view (its top and its ground line).
void view_lane_band(int lane, int lanes, float *top, float *bottom);

// Immediate-mode UI in UI units (output pixels / ui_scale()).
void ui_begin(SDL_Renderer *r, int out_w, int out_h, bool clicked, float click_x, float click_y);
void ui_end(void);
float ui_scale(void);
float ui_width(void);
float ui_height(void);
void ui_rect(float x, float y, float w, float h, Rgba c);
// size: glyph height in UI units (8 = the normal size). Returns the text's width.
float ui_text(float x, float y, float size, Rgba c, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));
float ui_text_w(float size, const char *s);
bool ui_button(float x, float y, float w, float h, const char *label, bool on, bool enabled);
// The mouse, output px (call before ui_begin): buttons light up under it.
void ui_mouse(float px, float py);
bool ui_hover(float x, float y, float w, float h);
// A click inside the area (taken, like a button's).
bool ui_area(float x, float y, float w, float h);
void ui_frame(float x, float y, float w, float h, float thickness, Rgba c);
