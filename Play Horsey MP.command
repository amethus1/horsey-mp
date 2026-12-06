#!/bin/bash
# Double-click this file to play Horsey MP.
#
# The first time it makes your private copy of the game (from your Steam install,
# which it never changes) and builds the mod; after that it just starts the game.
# Your ranch in the copy starts as a copy of your real save. In the game press Tab
# (or click "MP") to host a game or join one with its code.
set -uo pipefail
cd "$(dirname "$0")" || exit 1
NAME="${PLAY_AS:-play}"

fail() {
  echo
  echo "$1"
  echo "Press any key to close."
  read -r -n 1
  exit 1
}

if ! xcode-select -p >/dev/null 2>&1; then
  echo "The mod is built with Apple's command line tools, which are not installed yet."
  xcode-select --install 2>/dev/null
  fail "Install them in the window that opened, then double-click this file again."
fi

if [[ ! -x build/HorseyMP-dev.app/Contents/MacOS/Crispr ]]; then
  echo "Making your private copy of Horsey Game (once)..."
  tools/make_dev_copy.sh || fail "Could not find or copy the game. See the README, \"Run it\"."
fi

if [[ ! -e build/libhorseymp.dylib ]] || [[ -n "$(find src -newer build/libhorseymp.dylib \( -name '*.c' -o -name '*.h' \) | head -1)" ]]; then
  echo "Building the mod..."
  ./build.sh || fail "The build failed (see above)."
fi

RUN="build/run/$NAME"
if [[ -e "$RUN/pid" ]] && kill -0 "$(cat "$RUN/pid")" 2>/dev/null; then
  fail "Horsey MP is already running."
fi

# The relay to meet friends through: tools/relay/default.txt (HOST:PORT), unless set.
if [[ -z "${HMP_RELAY:-}" && -s tools/relay/default.txt ]]; then
  HMP_RELAY="$(head -1 tools/relay/default.txt | tr -d '[:space:]')"
  export HMP_RELAY
fi

tools/launch.sh "$NAME" || fail "The game did not start."
echo "Have fun! You can close this window."
