// The game's own UI font ("capy_bold"), used two ways (src/font.c):
//  - to draw the mod's text in the game's style, with the game's own glyph texture;
//  - to read text the game draws, such as a horse's name label, from its glyphs.
// The glyph table is read at run time from the installed game (Resources/capy_bold.crf),
// so the mod ships none of the game's files.
#pragma once
#include "sdl_min.h"

#include <stdbool.h>
#include <stdint.h>

#define FONT_TEX_HASH 0xdf9220a50c04a83aull // capy_bold.png, 128x128
#define FONT_CAP 8.0f                       // font px from the top of a capital to the baseline

// The table is loaded and the game has the font's texture.
bool font_ready(void);
// Draws s with its top-left at (x, y), output px; k = output px per font px. Returns
// the width drawn. col: r, g, b, a in 0..255.
float font_draw(SDL_Renderer *r, float x, float y, float k, const uint8_t col[4], const char *s);
float font_width(float k, const char *s);
// The character whose glyph sits at (x, y), w x h in the font texture (px), or 0.
int font_char_at(int x, int y, int w, int h);
