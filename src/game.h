// Where Horsey Game keeps the things the mod reads, for each build it knows (Steam
// build 27098912). Offsets are from the game image's header, as in scan.c; paths are
// scan.c pointer paths.
//
//   GAME_G      -> the game object
//   +CAM        the camera's top-left corner (x, y), world px
//   +TRUCK      -> the player's truck; its +0x28 is the truck's centre (x, y)
//   +MONEY      the money (i32)
//   +SLOTS      the item slots (see cargo.c)
//   MAP_TRUCK   a return address inside the map's drawing, right after the call that
//               draws the player's truck (body and wheels)
//
// Mac (Crispr, arm64) and Windows (Horsey.exe, x64) are compiled separately: the
// Windows object has 16 more bytes before these fields.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#if defined(_WIN32)
#define GAME_IMAGE "Horsey"
#define GAME_G 0x467a98
#define GAME_G_STR "467a98"
#define GAME_CAM_STR "10c"
#define GAME_TRUCK_STR "308"
#define GAME_MONEY_STR "324"
#define GAME_SLOTS 0x338
#define MAP_TRUCK 0x14f601
#else
#define GAME_IMAGE "Crispr"
#define GAME_G 0x1202e8
#define GAME_G_STR "1202e8"
#define GAME_CAM_STR "fc"
#define GAME_TRUCK_STR "2f8"
#define GAME_MONEY_STR "314"
#define GAME_SLOTS 0x328
#define MAP_TRUCK 0x450c8
#endif

#define GAME_PATH GAME_IMAGE "+" GAME_G_STR
#define PATH_CAMERA GAME_PATH "," GAME_CAM_STR
#define PATH_TRUCK_XY GAME_PATH "," GAME_TRUCK_STR ",28"
#define PATH_MONEY GAME_PATH "," GAME_MONEY_STR

// Windows: is the running Horsey.exe the build the offsets above are for (checked by
// its link time stamp and size)? Elsewhere true: each part checks the code it uses.
bool game_build_known(void);
