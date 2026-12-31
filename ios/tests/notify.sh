#!/bin/sh
# notify_run.m: the notification extension by hand. SIM: in that simulator, else on this Mac. ENGINE_LIB: with that engine in place of the made-up account.
set -eu
cd "$(dirname "$0")/.."
B=../.deps/protocol/c/base; O=build/mac/host; mkdir -p "$O"
C="-std=gnu23 -O1 -g -fobjc-arc -Wall -Wextra -Wno-unused-parameter -Icore -Ihost -Itests -Inotifications -I../core/include -I$B"
F="tests/notify_run.m notifications/notify.m notifications/words.c $B/base.c $B/json.c -framework Foundation -framework UserNotifications -framework Intents"
[ -n "${ENGINE_LIB:-}" ] && F="$F $ENGINE_LIB -Wl,-rpath,$(dirname "$ENGINE_LIB")" || F="$F -DLEAVE_S=1 tests/fake.c core/rows.c $B/task.c"
export FAKE_WORLD="$PWD/tests/world.json" FAKE_IMAGES="$PWD/../web/lib/demo/img"
if [ -n "${SIM:-}" ] && [ -n "${REAL:-}" ]; then
  E=build/ChatEngine.xcframework/ios-arm64-simulator
  # What the app may, the simulator reads out of the program itself.
  sed 's/\$(AppIdentifierPrefix)/H5A6B4L9W8./' notifications/Notifications.entitlements > "$O/rights.plist"
  xcrun -sdk iphonesimulator clang -target arm64-apple-ios27.0-simulator -DREAL $C tests/notify_run.m host/keychain.m notifications/notify.m notifications/words.c $B/base.c $B/json.c \
    -framework Foundation -framework UserNotifications -framework Intents -framework Security -F "$E" -framework ChatEngine -Wl,-rpath,"$PWD/$E" -Wl,-sectcreate,__TEXT,__entitlements,"$O/rights.plist" -o "$O/notify-real"
  [ "$SIM" = build ] || SIMCTL_CHILD_NOTIFY="${NOTIFY:-!nowhere:example.org \$nothing}" xcrun simctl spawn "$SIM" "$PWD/$O/notify-real"
elif [ -n "${SIM:-}" ]; then
  xcrun -sdk iphonesimulator clang -target arm64-apple-ios27.0-simulator $C $F -o "$O/notify-sim"
  [ "$SIM" = build ] || SIMCTL_CHILD_FAKE_WORLD="$FAKE_WORLD" SIMCTL_CHILD_FAKE_IMAGES="$FAKE_IMAGES" xcrun simctl spawn "$SIM" "$PWD/$O/notify-sim"
else
  clang $C ${SAN:+-fsanitize=$SAN} $F -o "$O/notify"
  "$O/notify"
fi
