#!/bin/bash
# in-turn.sh COMMAND…: runs it in a turn on Aza B, and not at all if there is none. The only way anything here touches the simulator.
for i in $(seq "${TRIES:-48}"); do
  o=$(~/aza/rebuild/sim.sh chat hold 2>&1 | grep -E "has Aza B until" | tail -1)
  if [ -n "$o" ]; then echo "$o"; timeout "${MOST:-285}" "$@"; c=$?; ~/aza/rebuild/sim.sh chat done; exit $c; fi
  sleep 12
done
echo "no turn: nothing was done"; exit 75
