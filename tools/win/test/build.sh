#!/bin/bash
# Builds what the Windows test needs (CI runs it, after ../../../build-windows.sh):
#   build/windows/test/Crispr.exe     the stand-in game (fake_game.c); SDL3.dll goes next to it
#   build/windows/test/hmp_tests.exe  the unit tests (tests/), built for Windows
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
CC="${CC:-x86_64-w64-mingw32-gcc}"
DLLTOOL="${DLLTOOL:-x86_64-w64-mingw32-dlltool}"
command -v "$DLLTOOL" >/dev/null || DLLTOOL=dlltool
OUT="$ROOT/build/windows/test"
mkdir -p "$OUT"
CFLAGS=(-std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter -D__USE_MINGW_ANSI_STDIO=1)
"$DLLTOOL" -d "$ROOT/tools/win/test/fake_game.def" -l "$OUT/libSDL3_fake_game.a" -D SDL3.dll
"$CC" "${CFLAGS[@]}" -o "$OUT/Crispr.exe" "$ROOT/tools/win/test/fake_game.c" \
  "$OUT/libSDL3_fake_game.a" -static-libgcc
"$CC" "${CFLAGS[@]}" -Wno-format-truncation -I"$ROOT/src" -o "$OUT/hmp_tests.exe" \
  "$ROOT"/tests/*.c "$ROOT"/src/{race,font,cargo,view,scan,plat,proto,session,records,panel,genes,sound,horsecode,profile,worldmap}.c \
  -lm -static-libgcc
echo "Built $OUT"
