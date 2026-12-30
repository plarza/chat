#!/bin/sh
# The update, as it happens on a phone: the SwiftUI app is opened, ours is installed over it and opened. iOS keeps the scene of the app before, with SwiftUI's delegate; if
# nobody takes it over the screen stays black (host/main.m, take_over). And the account goes on: the same Keychain item, store and settings.
#   SIM=<udid> AGENT="<agent-device command>" tests/over_old.sh OLD.app OURS.app OUT_DIR
# Look at OUT_DIR/old.png and new.png: the same chats. It fails when the scene wasn't taken over, or the app ended.
set -eu
OLD=$1; OURS=$2; OUT=$3; ID=network.aza.chat; mkdir -p "$OUT"
xcrun simctl install "$SIM" "$OLD"
$AGENT open $ID --relaunch >/dev/null 2>&1 || true
sleep 4; $AGENT screenshot "$OUT/old.png" --pixel-density 1 >/dev/null
xcrun simctl install "$SIM" "$OURS"
began=$(date '+%Y-%m-%d %H:%M:%S')
$AGENT open $ID --relaunch >/dev/null 2>&1 || true
sleep 4; $AGENT screenshot "$OUT/new.png" --pixel-density 1 >/dev/null
xcrun simctl spawn "$SIM" launchctl list | grep -q "UIKitApplication:$ID" || { echo "it isn't running"; exit 1; }
xcrun simctl spawn "$SIM" log show --start "$began" --style compact --predicate 'process == "Chat" AND eventMessage CONTAINS "is taken over"' 2>/dev/null | grep -q "SwiftUI.AppSceneDelegate is taken over" || { echo "no scene of SwiftUI's was taken over"; exit 1; }
echo "the scene was taken over, and it runs"
