#!/bin/bash
# Double-click this file to play Horsey MP.
#
# The first time it makes your private copy of the game (from your Steam install,
# which it never changes) and builds the mod; after that it just starts the game.
# Each time it first takes the newest version of the mod from GitHub (see update).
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

# Updates: a copy cloned with git takes the newest version from GitHub before it
# starts, when nothing here was changed by hand. HMP_UPDATE=0 skips it.
update() {
  [[ "${HMP_UPDATE:-1}" != 0 && -d .git ]] || return 0
  git rev-parse --abbrev-ref --symbolic-full-name "@{u}" >/dev/null 2>&1 || return 0
  echo "Looking for a newer version..."
  GIT_TERMINAL_PROMPT=0 git fetch --quiet 2>/dev/null &
  local pid=$! waited=0
  while kill -0 "$pid" 2>/dev/null && ((waited < 150)); do
    sleep 0.1
    waited=$((waited + 1))
  done
  if kill -0 "$pid" 2>/dev/null; then
    kill "$pid" 2>/dev/null
    echo "  GitHub did not answer; playing this version."
    return 0
  fi
  if ! wait "$pid"; then
    echo "  Could not reach GitHub; playing this version."
    return 0
  fi
  local behind old
  behind="$(git rev-list --count "HEAD..@{u}" 2>/dev/null || echo 0)"
  if ((behind == 0)); then
    echo "  This is the newest version."
    return 0
  fi
  if ! git diff --quiet || ! git diff --cached --quiet; then
    echo "  A newer version is out, but files here were changed by hand, so it was left alone."
    return 0
  fi
  old="$(git rev-parse HEAD)"
  if ! git merge --ff-only --quiet "@{u}" 2>/dev/null; then
    echo "  A newer version is out, but it could not be taken here (\"git pull\" says why)."
    return 0
  fi
  echo "  Updated: $behind new change(s)."
  if ! git diff --quiet "$old" HEAD -- "$(basename "$0")"; then
    HMP_UPDATE=0 exec "$0" "$@" # this file changed: start the new one
  fi
}
update "$@"

if [[ ! -x build/HorseyMP-dev.app/Contents/MacOS/Crispr ]]; then
  echo "Making your private copy of Horsey Game (once)..."
  tools/make_dev_copy.sh || fail "Could not find or copy the game. See the README, \"Run it\"."
fi

if [[ ! -e build/libhorseymp.dylib ]] ||
  [[ -n "$(find src Makefile build.sh -newer build/libhorseymp.dylib \( -name '*.c' -o -name '*.h' -o -name Makefile -o -name build.sh \) | head -1)" ]]; then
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
