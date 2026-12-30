#!/bin/sh
# iOS takes back the time the app had in the background while its store is still open: it has to close it, and only then may be put to sleep, or it is killed (0xdead10cc).
# The app believes that it has endless time, and a message never gets through (sim_fake.m).   SIM=<udid> AGENT="<agent-device command>" tests/out_of_time.sh
set -eu
ID=network.aza.chat
began=$(date '+%Y-%m-%d %H:%M:%S')
$AGENT open $ID --relaunch --launch-args -stuck --launch-args -proof.timeless --launch-args YES >/dev/null 2>&1 || true
sleep 5; $AGENT home >/dev/null
sleep 45                                                      # iOS gives thirty seconds
xcrun simctl spawn "$SIM" log show --start "$began" --style compact --predicate 'process == "Chat" AND eventMessage CONTAINS "time "' 2>/dev/null | grep -oE '[0-9:.]+ .*(is up|was up).*' | sed 's/Df Chat[^ ]* ([^)]*) //'
xcrun simctl spawn "$SIM" launchctl list | grep "UIKitApplication:$ID" || { echo "it was ended"; exit 1; }
