#!/bin/sh
# Debug builds: run JavaScript in the app on the booted simulator and print the result.
# Usage: scripts/eval.sh 'return document.title'   (an async function body)
set -eu
dir="$(xcrun simctl get_app_container ${SIM:-booted} network.aza.chat data)/Documents"
rm -f "$dir/eval.out"
printf '%s' "$1" > "$dir/eval.js"
for _ in $(seq 1 ${EVAL_WAIT:-120}); do
  [ -f "$dir/eval.out" ] && { cat "$dir/eval.out"; echo; exit 0; }
  sleep 0.5
done
echo "timed out" >&2; exit 1
