#!/bin/bash
# End-to-end test of a shared race on this Mac, with three copies of the game:
#   r1  Alice  hosts and races the horse in lane 1 of her race
#   r2  Bob    joins and races the horse in lane 3 of his race
#   r3  Carol  joins, watches and bets $10 on Bob; Alice bets $6 on herself
# (The test copies race the game's own horses in those lanes: a fresh save has no
# horse of its own.) Screenshots land in build/run/r*/shots/.
#
#   tools/race_test.sh            # start the copies, run one race, leave them open
#   tools/race_test.sh again      # run another race with the copies already open
#   tools/race_test.sh quit       # close them
#
# Copies are seeded from build/run/dev (SEED) so they start beside the race track.
set -euo pipefail
cd "$(dirname "$0")/.."
export HMP_BIND=127.0.0.1 MUTE=1 SEED="${SEED:-dev}"

if [[ "${1:-}" == quit ]]; then
  for n in r1 r2 r3; do TIMEOUT=60 tools/cmd.sh "$n" quit || true; done
  exit 0
fi

if [[ "${1:-}" != again ]]; then
  HMP_HOST=47800 HMP_NAME=Alice HMP_RACE=1 WIN=0,40,960,540 tools/launch.sh r1
  sleep 2
  HMP_JOIN=127.0.0.1:47800 HMP_NAME=Bob HMP_RACE=3 WIN=960,40,960,540 tools/launch.sh r2
  sleep 2
  HMP_JOIN=127.0.0.1:47800 HMP_NAME=Carol WIN=480,580,960,540 tools/launch.sh r3
  sleep 5
  # drive into the race track (the building beside the truck)
  TIMEOUT=400 tools/cmd.sh r1 "overlay 0; click 460 213; wait 150"
  TIMEOUT=400 tools/cmd.sh r2 "overlay 0; click 460 213; wait 150"
  TIMEOUT=200 tools/cmd.sh r3 "overlay 0"
fi

TIMEOUT=200 tools/cmd.sh r3 "mp bet Bob 10; wait 20; shot lobby3"
TIMEOUT=200 tools/cmd.sh r1 "mp bet Alice 6; wait 20; shot lobby1"
shots() { # NAME SUFFIX
  echo "wait 150; shot cd$2; wait 400; shot run$2a; wait 600; shot run$2b; wait 600; shot run$2c; wait 900; shot run$2d; wait 1500; shot res$2; wait 900; shot next$2"
}
TIMEOUT=7000 tools/cmd.sh r1 "mp start; $(shots r1 1)" &
TIMEOUT=7000 tools/cmd.sh r2 "$(shots r2 2)" &
TIMEOUT=7000 tools/cmd.sh r3 "$(shots r3 3)" &
wait
for n in r1 r2 r3; do
  echo "== $n"
  grep -E 'mp:|race:|click at' "build/run/$n/hook.log" | tail -12
done
