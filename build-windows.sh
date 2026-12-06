#!/bin/bash
# Builds the Windows mod with MinGW-w64, from Linux, macOS or MSYS2 on Windows:
#
#   ./build-windows.sh        # -> build/windows/HorseyMP/ and build/windows/HorseyMP-windows.zip
#
# Needs x86_64-w64-mingw32-gcc and dlltool (Ubuntu: apt install mingw-w64; macOS:
# brew install mingw-w64; MSYS2: pacman -S mingw-w64-x86_64-gcc). The game is not
# needed: the mod links against SDL3.dll through an import library made from
# tools/win/SDL3.def, and finds the real SDL3.dll in the game's folder at run time.
#
# What it makes (copy the HorseyMP folder anywhere on the Windows PC):
#   hmp.dll              the mod, loaded into the game by the launcher
#   hmp_launch.exe       starts the game from your Steam install with the mod
#   Play Horsey MP.bat   double-click to play (updates first: update.ps1, version.txt)
#   relay.exe            the relay server (tools/relay/relay.c), for Windows hosts
#   SDL3.dll             SDL 3.4.4 or newer: the game's SDL is handed over to it
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
CC="${CC:-x86_64-w64-mingw32-gcc}"
DLLTOOL="${DLLTOOL:-x86_64-w64-mingw32-dlltool}"
command -v "$CC" >/dev/null || { echo "No $CC: install MinGW-w64 (see the top of this file)." >&2; exit 1; }
command -v "$DLLTOOL" >/dev/null || DLLTOOL=dlltool

OUT="$HERE/build/windows"
PKG="$OUT/HorseyMP"
mkdir -p "$OUT/obj" "$PKG"
CFLAGS=(-std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter -D__USE_MINGW_ANSI_STDIO=1
        -D_WIN32_WINNT=0x0601)

"$DLLTOOL" -d "$HERE/tools/win/SDL3.def" -l "$OUT/obj/libSDL3.a" -D SDL3.dll

"$CC" "${CFLAGS[@]}" -shared -o "$PKG/hmp.dll" "$HERE"/src/*.c \
  "$OUT/obj/libSDL3.a" -lws2_32 -lm -static-libgcc \
  -Wl,--out-implib,"$OUT/obj/libhmp.dll.a"
"$CC" "${CFLAGS[@]}" -municode -o "$PKG/hmp_launch.exe" "$HERE/tools/win/hmp_launch.c" -static-libgcc
"$CC" "${CFLAGS[@]}" -o "$PKG/relay.exe" "$HERE/tools/relay/relay.c" -lws2_32 -static-libgcc

# Windows line endings, whatever the checkout has
sed 's/\r*$/\r/' "$HERE/tools/win/Play Horsey MP.bat" > "$PKG/Play Horsey MP.bat"
sed 's/\r*$/\r/' "$HERE/tools/win/README-windows.txt" > "$PKG/README.txt"
sed 's/\r*$/\r/' "$HERE/tools/win/update.ps1" > "$PKG/update.ps1"
# The commit it was built from (HMP_VERSION, else git): update.ps1 compares it with the newest release
echo "${HMP_VERSION:-$(git -C "$HERE" rev-parse HEAD 2>/dev/null || echo unknown)}" > "$PKG/version.txt"
# SDL3.dll (3.4.4 or newer) and what it needs: the Steam build of the game has SDL
# built in, and the mod hands the game over to this one (see src/hook.c). From
# SDL3_DLL, else the MinGW install (MSYS2: pacman -S mingw-w64-x86_64-sdl3).
SDL3_DLL="${SDL3_DLL:-$(dirname "$(command -v "$CC")")/SDL3.dll}"
if [[ -f "$SDL3_DLL" ]]; then
  cp "$SDL3_DLL" "$PKG/"
  for dep in libiconv-2.dll; do
    [[ -f "$(dirname "$SDL3_DLL")/$dep" ]] && cp "$(dirname "$SDL3_DLL")/$dep" "$PKG/"
  done
else
  echo "Note: no SDL3.dll found (set SDL3_DLL=path): the package needs one to run the Steam game." >&2
fi

mkdir -p "$PKG/relay"
[[ -s "$HERE/tools/relay/default.txt" ]] && cp "$HERE/tools/relay/default.txt" "$PKG/relay/default.txt"

rm -f "$OUT/HorseyMP-windows.zip"
if command -v zip >/dev/null; then
  (cd "$OUT" && zip -qr HorseyMP-windows.zip HorseyMP -x "HorseyMP/run/*")
  echo "Built $PKG and $OUT/HorseyMP-windows.zip"
else
  echo "Built $PKG (no zip tool to pack it)"
fi
