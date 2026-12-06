#!/bin/bash
# Double-click this file to start your Horsey MP ranch over from your real save (say,
# after you caught a new champion playing on your own). Your Horsey MP ranch is backed
# up first (build/run/play/backups/), and your real save is only read, never changed.
# PLAY_AS=NAME refreshes another copy.
set -uo pipefail
cd "$(dirname "$0")" || exit 1
NAME="${PLAY_AS:-play}"
RUN="build/run/$NAME"
REAL="$HOME/Library/Application Support/CaptainGames/Horse/save1.dat"

done_msg() {
  echo
  echo "$1"
  echo "Press any key to close."
  read -r -n 1
  exit "${2:-0}"
}

[[ "$NAME" =~ ^[A-Za-z0-9_-]+$ ]] || done_msg "Bad name: $NAME" 1
[[ -e "$REAL" ]] || done_msg "Could not find your real save ($REAL)." 1
if [[ -e "$RUN/pid" ]] && kill -0 "$(cat "$RUN/pid")" 2>/dev/null; then
  done_msg "Horsey MP is running: close it first, then double-click this again." 1
fi
echo "This replaces your Horsey MP ranch with a copy of your real save:"
echo "  from: $REAL ($(date -r "$REAL" '+%d %b %Y %H:%M'))"
echo "  to:   $RUN/save/save1.dat"
echo "Your Horsey MP ranch is backed up first, in $RUN/backups/."
read -r -p "Go ahead? [y/N] " answer
[[ "$answer" == [yY]* ]] || done_msg "Nothing changed."
mkdir -p "$RUN/save"
tools/backup_save.sh "$NAME" || done_msg "Could not back up your Horsey MP ranch, so nothing changed." 1
cp -p "$REAL" "$RUN/save/save1.dat" || done_msg "Could not copy your save." 1
done_msg "Done: your Horsey MP ranch is now a copy of your real save."
