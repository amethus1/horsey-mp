#!/bin/bash
# Keeps a copy of a Horsey MP copy's save: build/run/NAME/backups/save1-DATE.dat, the
# newest BACKUPS_KEEP (default 5) kept. Nothing is copied when the save is the same as
# the newest backup. tools/launch.sh runs it at each launch.
#
#   tools/backup_save.sh NAME
#
# To go back to one: with that copy's game closed, copy the backup over
# build/run/NAME/save/save1.dat.
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
NAME="${1:?usage: tools/backup_save.sh NAME}"
[[ "$NAME" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "Bad name: $NAME" >&2; exit 1; }
KEEP="${BACKUPS_KEEP:-5}"
[[ "$KEEP" =~ ^[1-9][0-9]*$ ]] || { echo "Bad BACKUPS_KEEP: $KEEP" >&2; exit 1; }
SAVE="$HERE/build/run/$NAME/save/save1.dat"
BK="$HERE/build/run/$NAME/backups"
[[ -e "$SAVE" ]] || exit 0
mkdir -p "$BK"
shopt -s nullglob
old=("$BK"/save1-*.dat) # by name, so oldest first
if ((${#old[@]} == 0)) || ! cmp -s "${old[${#old[@]} - 1]}" "$SAVE"; then
  cp -p "$SAVE" "$BK/save1-$(date +%Y%m%d-%H%M%S).dat"
fi
old=("$BK"/save1-*.dat)
for ((i = 0; i < ${#old[@]} - KEEP; i++)); do
  rm -f -- "${old[$i]}"
done
