#!/bin/bash
# Sends commands to a running copy and waits until they have all run.
#   tools/cmd.sh NAME "key space; wait 30; shot after"
set -euo pipefail
HERE="$(cd "$(dirname "$0")/.." && pwd)"
NAME="$1"; shift
RUN="$HERE/build/run/$NAME"
[[ -d "$RUN" ]] || { echo "No such copy: $NAME" >&2; exit 1; }
TOKEN="m$$-$RANDOM"
for _ in $(seq 100); do [[ -e "$RUN/cmd" ]] || break; sleep 0.1; done
printf '%s\nmark %s\n' "$*" "$TOKEN" > "$RUN/cmd.tmp"
mv "$RUN/cmd.tmp" "$RUN/cmd"
for _ in $(seq "${TIMEOUT:-600}"); do
  if [[ "$(cat "$RUN/mark" 2>/dev/null)" == "$TOKEN" ]]; then exit 0; fi
  sleep 0.1
done
echo "Timed out waiting for the game to run the commands (is it running?)" >&2
exit 1
