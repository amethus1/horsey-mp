// The game's race screen, read from its own draw calls (src/race.c).
//
// Every draw call is tagged with the game code that made it (hmp_game_callers), so
// the mod knows which calls are the lane lines, the finish post, each lane's horse,
// the place labels and so on, without reading the game's memory. Positions are in
// world units: the game draws a 320x180 view scaled to the window.
#pragma once
#include "sdl_min.h"

#include <stdbool.h>
#include <stdint.h>

#define RACE_LANES 8      // lanes in the shared race
#define MY_MAX_HORSES 4   // horses one player can race at once (the Old Abandoned Track
                          // takes several)
#define LOCAL_MAX_LANES 8 // a race in the game has 4 or more lanes (5 in some)
#define POSE_MAX_CALLS 320
#define POSE_MAX_VERTS 3200

// Course layout in "track" coordinates: x in world units from the left end of the
// lane lines, the same for every race seen so far (8 furlongs). The lanes share
// world y 32..152; each lane's ground is the lane line under it.
#define TRACK_START_X 192.0f
#define TRACK_FINISH_X 592.0f
// The shared race's lanes: 30 world units apart for up to 4 horses (the game's own
// race track, ground lines at y 62..152), closer for more, over the same ground lines
// (a horse is about 40 units tall, so the top lane cannot start any higher).
static inline float track_lane_pitch(int lanes) {
  return lanes <= 4 ? 30.0f : 90.0f / (float)(lanes - 1);
}
static inline float track_lane_ground(int lane, int lanes) {
  return 62.0f + track_lane_pitch(lanes) * (float)lane;
}

typedef struct {
  uint8_t r, g, b, a;
} Rgba;

enum { POSE_PLAIN = 0, POSE_COAT = 1, POSE_DIGIT = 2 };

typedef struct {
  uint16_t first, nv; // vertices [first, first + nv)
  Rgba col;
  uint8_t kind; // POSE_*
} PoseCall;

// One horse as the game drew it in one frame. x is relative to the horse's anchor
// (the middle of its coat), y to its lane's ground line, both in world units.
typedef struct {
  bool valid;
  float progress; // the anchor: 0 on the start line, 1 on the finish post
  Rgba cloth;     // the horse's colour (its saddle cloth and name label)
  int ncalls, nverts;
  PoseCall call[POSE_MAX_CALLS];
  float xy[POSE_MAX_VERTS][2];
  float uv[POSE_MAX_VERTS][2]; // POSE_DIGIT calls only
} HorsePose;

typedef struct {
  bool on_track;  // the race screen was drawn in the last frame
  bool running;   // a race is under way
  int frames;     // frames since this race started
  int lanes;      // lanes in this race
  float ground[LOCAL_MAX_LANES]; // world y of each lane's ground line
  int finish_frame[LOCAL_MAX_LANES]; // frames after the start when the lane's place
                                     // label appeared, -1 while it has not
  int bet_lane;   // pre-race: the lane whose Win? button is selected, or -1
  float win_y[LOCAL_MAX_LANES]; // pre-race: world y of each lane's Win? button, 0 = unseen
  bool race_button; // pre-race: the Race! button is on screen (the game hides it until a
                    // bet is chosen and while the bookie has more to say)
  int own_lane;     // the lane of the player's own horse (entered in the Paddock), or -1
                    // in a race of the game's horses only (the first, when several)
  int own_n;        // how many of the lanes hold the player's own horses (the old track
  int own_lanes[LOCAL_MAX_LANES]; // can take several), and which, top to bottom
  int course;       // COURSE_MAIN (the race track) or COURSE_OLD (the Old Abandoned Track)
  float course_w;   // world units from the start line to the finish post (400 = 8 furlongs)
  float race_wx, race_wy; // where Race! is (world)
  bool trailer_horse;     // old track or Paddock: a horse of the player's is in the trailer
  float trailer_wx, trailer_wy; // ... and where it is (world)
  float restart_wx, restart_wy; // old track: where Restart is while a race runs (world)
  bool on_map;      // the map (driving the truck) is on screen
  bool in_paddock;  // the Paddock (beside the race track) is on screen
  bool paddock_entered; // ... with a horse in its corral (entered for the next race)
  int trailer_n;        // ... and the horses standing in the trailer (up to 4), world
  float trailer_x[4], trailer_y[4];
  // each lane's horse, as far as known: its name (read off its label), its age in days
  // and the age it is too old to race at (-1 unknown)
  char lane_name[LOCAL_MAX_LANES][16];
  int lane_age[LOCAL_MAX_LANES], lane_max_age[LOCAL_MAX_LANES];
  uint8_t lane_genes[LOCAL_MAX_LANES][16]; // racing genes (genes.h CARD_GENES), 0 not known
} LocalRace;

enum { COURSE_MAIN = 0, COURSE_OLD = 1 };
// Old track: where to drop the first horse to put it on the start (the outline), world
// units. The game leaves each horse where it is dropped, so others go further down.
#define OLD_DROP_X 112.0f
#define OLD_DROP_Y 62.0f
// The Paddock's corral (world units): a horse dropped inside is entered for $25. The
// signs: Paddock (on the race screen, bottom left) and Track (in the Paddock, top right).
#define PADDOCK_X0 16.0f
#define PADDOCK_X1 116.0f
#define PADDOCK_Y0 32.0f
#define PADDOCK_Y1 104.0f
#define PADDOCK_SIGN_X 35.5f
#define PADDOCK_SIGN_Y 165.5f
#define TRACK_SIGN_X 282.0f
#define TRACK_SIGN_Y 49.0f

// Called from the draw hooks. Returns true when the game's draw should be skipped.
bool race_on_geometry(SDL_Texture *t, const float *xy, int xy_stride, const SDL_FColor *color,
                      int color_stride, const float *uv, int uv_stride, int nv);
bool race_on_texture(void);
// Called once per frame before it is presented; scale = output px per world unit.
void race_end_frame(float scale);

const LocalRace *race_local(void);
const HorsePose *race_pose(int lane); // the horse in lane 0.. in the last frame
// While on, the game's drawing is hidden (the mod draws the shared race instead).
void race_set_hidden(bool hidden);
// Test aid: the centre of the horse drawn last frame nearest to (px, py), output px.
bool race_nearest_horse(float px, float py, float *cx, float *cy);
// The horse drawn under the point (output px), on any screen: its game object (the
// animal, as in the trailer), and its box. 0 none.
uint64_t race_horse_at(float px, float py, float box[4]);
// Test aid: log the game objects of the horses drawn last frame, with their boxes.
void race_log_horses(void);

// Horse care, an option: every horse the game draws (in the Paddock, at the track, on
// the ranch) is kept fed, rested and/or young, so it can always be entered in a race.
enum { CARE_FOOD = 1, CARE_REST = 2, CARE_AGE = 4 };
// Care once, now (the Feed & rest now button): returns how many horses it changed.
int race_care_now(int mask);
void race_set_care(int mask);
int race_care(void);
// "all", "none", or any of "food", "rest" (or "sleep"), "age", separated by , or space.
int race_care_parse(const char *s);
// The game's cursor from the last frame, drawn again on top of the mod's screens.
void race_draw_cursor(SDL_Renderer *r);

// Network form of a pose (about 1.3 KB). Returns the length, or -1 if cap is too small.
int pose_encode(const HorsePose *h, uint8_t *buf, int cap);
bool pose_decode(const uint8_t *buf, int len, HorsePose *h);
