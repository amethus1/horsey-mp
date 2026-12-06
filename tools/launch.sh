#!/bin/bash
# Starts the dev copy with the mod loaded, using its own save folder.
#
#   tools/launch.sh [NAME]          # NAME defaults to "p1"
#
# Each NAME gets build/run/NAME/ with its own save (save/), log (hook.log),
# screenshots (shots/) and draw dumps (dumps/). The first launch seeds save/
# with a copy of your real save, so your real ranch is never written to. Each launch
# backs the save up first (backups/, the last five, see tools/backup_save.sh).
# Optional environment:
#   SEED=OTHER       seed a new copy's save from build/run/OTHER instead of your save
#   MUTE=1           seed the copy's settings with sound off
#   WIN=X,Y,W,H      seed the window position and size (default 80,80,1440,810)
#   HMP_SCRIPT=...   commands to run at start (see src/hook.c)
#   FOREGROUND=1     stay attached to the terminal instead of running in the background
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
NAME="${1:-p1}"
[[ "$NAME" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "Bad name: $NAME" >&2; exit 1; }
APP="$HERE/build/HorseyMP-dev.app"
LIB="$HERE/build/libhorseymp.dylib"
RUN="$HERE/build/run/$NAME"
SAVE="$RUN/save"
REAL="$HOME/Library/Application Support/CaptainGames/Horse"
[[ -x "$APP/Contents/MacOS/Crispr" ]] || { echo "Run tools/make_dev_copy.sh first." >&2; exit 1; }
[[ -e "$LIB" ]] || { echo "Run ./build.sh first." >&2; exit 1; }

# The mod knows one build of the game, on Apple silicon. Say so when it cannot work.
if [[ "$(uname -m)" != arm64 ]]; then
  echo "Note: this is an Intel Mac. The mod's addresses are for the Apple-silicon game, so" >&2
  echo "racing, the map, trading and money are switched off here (the game itself runs)." >&2
fi
GAME="${HORSEY_GAME_APP:-$HOME/Library/Application Support/Steam/steamapps/common/Horsey Game/Crispr.app}"
if [[ -e "$GAME/Contents/MacOS/Crispr" && "$GAME/Contents/MacOS/Crispr" -nt "$APP/Contents/MacOS/Crispr" ]]; then
  echo "Note: Steam has updated the game since the dev copy was made. Run" >&2
  echo "tools/make_dev_copy.sh again; the mod may then report the build as unknown." >&2
fi

mkdir -p "$SAVE"
if [[ -n "${SEED:-}" ]]; then
  [[ "$SEED" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "Bad SEED: $SEED" >&2; exit 1; }
  FROM="$HERE/build/run/$SEED/save/save1.dat"
  if [[ ! -e "$SAVE/save1.dat" && -e "$FROM" ]]; then
    cp -p "$FROM" "$SAVE/save1.dat"
    echo "Seeded $SAVE from $SEED's save."
  fi
fi
if [[ ! -e "$SAVE/save1.dat" && -e "$REAL/save1.dat" ]]; then
  cp -p "$REAL/save1.dat" "$SAVE/save1.dat"
  echo "Seeded $SAVE with a copy of your save."
fi
# a copy of the save at each launch, the last five kept (build/run/NAME/backups/)
"$HERE/tools/backup_save.sh" "$NAME" || echo "Note: could not back up the save." >&2
if [[ ! -e "$SAVE/settings.xml" ]]; then
  IFS=, read -r WX WY WW WH <<<"${WIN:-80,80,1440,810}"
  VOL=100; MUS=100
  if [[ "${MUTE:-0}" == 1 ]]; then VOL=0; MUS=0; fi
  printf '<settings lang="en" sound="1" volume="%s" music="%s" fullscreen="0" winx="%s" winy="%s" winw="%s" winh="%s" vsync="1" background_draw="1" background_sim="1" />\n' \
    "$VOL" "$MUS" "$WX" "$WY" "$WW" "$WH" > "$SAVE/settings.xml"
fi
echo 3602570 > "$RUN/steam_appid.txt"

cd "$RUN"
export DYLD_INSERT_LIBRARIES="$LIB"
export HMP_HOME="$RUN" HMP_PROFILE="$SAVE/"
export SteamAppId=3602570 SteamGameId=3602570
# -ApplePersistenceIgnoreState: never stop at "reopen windows?" (this process only)
ARGS=(-ApplePersistenceIgnoreState YES)
if [[ "${FOREGROUND:-0}" == 1 ]]; then
  exec "$APP/Contents/MacOS/Crispr" "${ARGS[@]}"
fi
"$APP/Contents/MacOS/Crispr" "${ARGS[@]}" > "$RUN/stdout.log" 2>&1 &
echo $! > "$RUN/pid"
echo "Started $NAME (pid $!). Log: $RUN/hook.log"
