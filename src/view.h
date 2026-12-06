// What the mod draws itself (src/view.c): the shared race, and a small UI toolkit
// for the multiplayer panel.
#pragma once
#include "hmp.h"
#include "race.h"
#include "sdl_min.h"

typedef struct {
  bool used;
  const HorsePose *pose; // NULL or invalid: nothing to draw yet
  char name[40];
  Rgba col;
  bool mine;  // the player's own horse: its tag is tinted
  bool backed; // the player bet on it: a "$" by its tag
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
//
// The look follows the game's own menus: flat fills, a darker strip along the bottom
// of buttons, the game's blue for what is picked, its green for the main action.
void ui_begin(SDL_Renderer *r, int out_w, int out_h, bool clicked, float click_x, float click_y);
void ui_end(void);
float ui_scale(void);
// The UI's size: 0 by the window's height (1x below 700 px, 2x, 3x from 1400), or 1..3
// output px per UI unit (smaller when the window is too low for it).
void ui_set_size(int k);
int ui_size(void);
float ui_width(void);
float ui_height(void);
// Dry run: nothing is drawn and no click is taken, but text widths and the layout come
// out the same. A box is drawn twice: dry to find its height, then for real.
void ui_set_dry(bool dry);
bool ui_dry(void);
void ui_rect(float x, float y, float w, float h, Rgba c);
// size: glyph height in UI units (8 = the normal size). Returns the text's width.
float ui_text(float x, float y, float size, Rgba c, const char *fmt, ...)
    HMP_PRINTF(5, 6);
// The same with a dark shadow under it (over the bright track).
float ui_text_shadow(float x, float y, float size, Rgba c, const char *fmt, ...)
    HMP_PRINTF(5, 6);
// At most max_w wide: cut short with ".." (the font is proportional).
float ui_text_fit(float x, float y, float size, Rgba c, float max_w, const char *fmt, ...)
    HMP_PRINTF(6, 7);
float ui_text_w(float size, const char *s);
// A small coloured label (size 8 text). Returns its width.
float ui_pill(float x, float y, Rgba bg, Rgba fg, const char *fmt, ...) HMP_PRINTF(5, 6);
enum { BTN_NORMAL, BTN_PRIMARY, BTN_DANGER, BTN_TAB };
bool ui_button(float x, float y, float w, float h, const char *label, bool on, bool enabled);
bool ui_button_style(float x, float y, float w, float h, const char *label, int style, bool on, bool enabled);
// A box: shadow, fill, an edge in `edge`. With a band: a header strip of band_h in
// the edge colour (0: none).
void ui_box(float x, float y, float w, float h, Rgba edge, float band_h);
// The mouse, output px (call before ui_begin): buttons light up under it.
void ui_mouse(float px, float py);
bool ui_hover(float x, float y, float w, float h);
// A click inside the area (taken, like a button's).
bool ui_area(float x, float y, float w, float h);
void ui_frame(float x, float y, float w, float h, float thickness, Rgba c);
// Only this area is drawn (and clicked) until ui_unclip.
void ui_clip(float x, float y, float w, float h);
void ui_unclip(void);
// A tip by the mouse, drawn over everything by ui_tooltip_draw at the end of the frame.
void ui_tooltip(const char *fmt, ...) HMP_PRINTF(1, 2);
void ui_tooltip_draw(SDL_Renderer *r, int out_w, int out_h);
