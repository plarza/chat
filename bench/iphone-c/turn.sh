#!/bin/bash
# turn.sh SEGMENT…: measures in a turn on Aza B (in-turn.sh).
cd "$(dirname "$0")"; U=511CE140-E3C8-4F28-96C4-2898C9B8D012
exec ./in-turn.sh bash -c 'U=$1; shift; bun measure.ts $U "$@" 2>&1; c=$?; for a in old new; do xcrun simctl terminate $U network.aza.chat$a 2>/dev/null; done; pkill -f "ios/build/cmp/probe "; exit $c' - $U "$@"
