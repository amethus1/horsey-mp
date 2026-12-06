// The small part of the SDL3 (3.4) public API that the mod uses, declared by hand
// because the game ships SDL3.framework without its headers. Layouts follow the
// SDL3 headers exactly; only what we touch is declared.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int32_t Sint32;
typedef uint64_t Uint64;

typedef struct SDL_Window SDL_Window;
typedef struct SDL_Renderer SDL_Renderer;

// SDL3 makes these texture fields public (read-only).
typedef struct SDL_Texture {
  Uint32 format;
  int w;
  int h;
  int refcount;
} SDL_Texture;

typedef struct SDL_Surface {
  Uint32 flags;
  Uint32 format;
  int w, h;
  int pitch;
  void *pixels;
  int refcount;
  void *reserved;
} SDL_Surface;

typedef struct SDL_Rect { int x, y, w, h; } SDL_Rect;
typedef struct SDL_FRect { float x, y, w, h; } SDL_FRect;
typedef struct SDL_FColor { float r, g, b, a; } SDL_FColor;

typedef Uint32 SDL_BlendMode;
#define SDL_BLENDMODE_BLEND 0x00000001u
#define SDL_SCALEMODE_LINEAR 1
#define SDL_BYTESPERPIXEL_OF(format) ((int)((format) & 0xFF))

// ---- events ----
#define SDL_EVENT_QUIT 0x100
#define SDL_EVENT_KEY_DOWN 0x300
#define SDL_EVENT_KEY_UP 0x301
#define SDL_EVENT_TEXT_INPUT 0x303
#define SDL_EVENT_MOUSE_MOTION 0x400
#define SDL_EVENT_MOUSE_BUTTON_DOWN 0x401
#define SDL_EVENT_MOUSE_BUTTON_UP 0x402
#define SDL_EVENT_MOUSE_WHEEL 0x403

#define SDL_BUTTON_LEFT 1
#define SDL_BUTTON_MIDDLE 2
#define SDL_BUTTON_RIGHT 3
#define SDL_KEYCODE_FROM_SCANCODE(sc) ((Uint32)(sc) | (1u << 30))

typedef struct SDL_CommonEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
} SDL_CommonEvent;

typedef struct SDL_KeyboardEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
  Uint32 windowID;
  Uint32 which;
  Uint32 scancode;
  Uint32 key;
  Uint16 mod;
  Uint16 raw;
  bool down;
  bool repeat;
} SDL_KeyboardEvent;

typedef struct SDL_TextInputEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
  Uint32 windowID;
  const char *text;
} SDL_TextInputEvent;

typedef struct SDL_MouseMotionEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
  Uint32 windowID;
  Uint32 which;
  Uint32 state;
  float x, y;
  float xrel, yrel;
} SDL_MouseMotionEvent;

typedef struct SDL_MouseButtonEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
  Uint32 windowID;
  Uint32 which;
  Uint8 button;
  bool down;
  Uint8 clicks;
  Uint8 padding;
  float x, y;
} SDL_MouseButtonEvent;

typedef struct SDL_MouseWheelEvent {
  Uint32 type;
  Uint32 reserved;
  Uint64 timestamp;
  Uint32 windowID;
  Uint32 which;
  float x, y;
  Uint32 direction;
  float mouse_x, mouse_y;
} SDL_MouseWheelEvent;

typedef union SDL_Event {
  Uint32 type;
  SDL_CommonEvent common;
  SDL_KeyboardEvent key;
  SDL_TextInputEvent text;
  SDL_MouseMotionEvent motion;
  SDL_MouseButtonEvent button;
  SDL_MouseWheelEvent wheel;
  Uint8 padding[128];
} SDL_Event;

_Static_assert(sizeof(SDL_Event) == 128, "SDL_Event must be 128 bytes");

// ---- functions (all exported by SDL3.framework) ----
void *SDL_malloc(size_t size);
void SDL_free(void *mem);
const char *SDL_GetError(void);
Uint64 SDL_GetTicksNS(void);

char *SDL_GetPrefPath(const char *org, const char *app);

// audio (src/sound.c looks these up at run time, but the hook on the game's stream)
typedef Uint32 SDL_AudioDeviceID;
typedef int SDL_AudioFormat; // an enum in SDL3
typedef struct SDL_AudioSpec {
  SDL_AudioFormat format;
  int channels;
  int freq;
} SDL_AudioSpec;
typedef struct SDL_AudioStream SDL_AudioStream;
typedef void (*SDL_AudioStreamCallback)(void *userdata, SDL_AudioStream *stream, int additional_amount,
                                        int total_amount);
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK ((SDL_AudioDeviceID)0xFFFFFFFFu)
#define SDL_AUDIO_F32 0x8120 // 32-bit float, little-endian
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID devid, const SDL_AudioSpec *spec,
                                           SDL_AudioStreamCallback callback, void *userdata);

bool SDL_PollEvent(SDL_Event *event);
void SDL_Quit(void);

SDL_Renderer *SDL_CreateRenderer(SDL_Window *window, const char *name);
const char *SDL_GetRendererName(SDL_Renderer *renderer);
SDL_Window *SDL_GetRenderWindow(SDL_Renderer *renderer);
Uint32 SDL_GetWindowID(SDL_Window *window);
bool SDL_GetWindowSize(SDL_Window *window, int *w, int *h);
bool SDL_GetCurrentRenderOutputSize(SDL_Renderer *renderer, int *w, int *h);
bool SDL_RenderPresent(SDL_Renderer *renderer);
bool SDL_RenderClear(SDL_Renderer *renderer);

SDL_Texture *SDL_CreateTexture(SDL_Renderer *renderer, Uint32 format, int access, int w, int h);
SDL_Texture *SDL_CreateTextureFromSurface(SDL_Renderer *renderer, SDL_Surface *surface);
SDL_Texture *SDL_GetRenderTarget(SDL_Renderer *renderer);
bool SDL_SetRenderTarget(SDL_Renderer *renderer, SDL_Texture *texture);

bool SDL_GetRenderDrawColor(SDL_Renderer *renderer, Uint8 *r, Uint8 *g, Uint8 *b, Uint8 *a);
bool SDL_SetRenderDrawColor(SDL_Renderer *renderer, Uint8 r, Uint8 g, Uint8 b, Uint8 a);
bool SDL_GetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode *mode);
bool SDL_SetRenderDrawBlendMode(SDL_Renderer *renderer, SDL_BlendMode mode);
bool SDL_GetRenderScale(SDL_Renderer *renderer, float *sx, float *sy);
bool SDL_SetRenderScale(SDL_Renderer *renderer, float sx, float sy);

bool SDL_RenderFillRect(SDL_Renderer *renderer, const SDL_FRect *rect);
bool SDL_RenderRect(SDL_Renderer *renderer, const SDL_FRect *rect);
bool SDL_RenderDebugText(SDL_Renderer *renderer, float x, float y, const char *str);
bool SDL_RenderTexture(SDL_Renderer *renderer, SDL_Texture *texture, const SDL_FRect *src,
                       const SDL_FRect *dst);
bool SDL_RenderGeometryRaw(SDL_Renderer *renderer, SDL_Texture *texture, const float *xy,
                           int xy_stride, const SDL_FColor *color, int color_stride,
                           const float *uv, int uv_stride, int num_vertices,
                           const void *indices, int num_indices, int size_indices);

SDL_Surface *SDL_RenderReadPixels(SDL_Renderer *renderer, const SDL_Rect *rect);
SDL_Surface *SDL_ScaleSurface(SDL_Surface *surface, int w, int h, int scale_mode);
bool SDL_SavePNG(SDL_Surface *surface, const char *file);
void SDL_DestroySurface(SDL_Surface *surface);

bool SDL_SetRenderClipRect(SDL_Renderer *renderer, const SDL_Rect *rect);
bool SDL_GetRenderClipRect(SDL_Renderer *renderer, SDL_Rect *rect);
bool SDL_RenderClipEnabled(SDL_Renderer *renderer);

bool SDL_StartTextInput(SDL_Window *window);
bool SDL_StopTextInput(SDL_Window *window);
bool SDL_TextInputActive(SDL_Window *window);
bool SDL_SetClipboardText(const char *text);
char *SDL_GetClipboardText(void);
