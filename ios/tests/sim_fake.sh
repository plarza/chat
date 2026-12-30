#!/bin/sh
# The app in a simulator on the made-up account (fake.c), without the Rust: tests/sim_fake.sh [build]. SIM is the simulator's UDID.
#   build: builds the app first. Else what sim.sh or this built last is taken, with the engine inside it changed for the made-up one.
# Where the real engine was never built, an empty stand-in of its framework is made to link against; `cargo xtask apple` writes over it.
set -eu
set -o pipefail
cd "$(dirname "$0")/.."
O=build/fake; B=../.deps/protocol/c/base; APP=build/dd/Build/Products/Debug-iphonesimulator/Chat.app
F=$O/ChatEngine.framework; mkdir -p "$F"
xcrun -sdk iphonesimulator clang -target arm64-apple-ios27.0-simulator -std=gnu23 -O1 -g -w -fobjc-arc -dynamiclib -install_name @rpath/ChatEngine.framework/ChatEngine \
  -DFAKE_HERE="\"$PWD\"" -Icore -Itests -I../sdk/include -I$B tests/fake.c tests/sim_fake.m core/rows.c $B/base.c $B/json.c -framework Foundation -framework Security -o "$F/ChatEngine"
if [ ! -d build/ChatEngine.xcframework ]; then
  cat > "$F/Info.plist" <<'P'
<?xml version="1.0" encoding="UTF-8"?><!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>CFBundleIdentifier</key><string>network.aza.chat.engine</string><key>CFBundleExecutable</key><string>ChatEngine</string><key>CFBundlePackageType</key><string>FMWK</string>
<key>CFBundleVersion</key><string>1</string><key>CFBundleShortVersionString</key><string>1.0</string><key>MinimumOSVersion</key><string>27.0</string></dict></plist>
P
  xcodebuild -create-xcframework -framework "$F" -output build/ChatEngine.xcframework >/dev/null
  echo "tests/sim_fake.sh made this out of the made-up account. It must never be on a phone." > build/ChatEngine.xcframework/STAND-IN
fi
if [ "${1:-}" = build ]; then
  xcodegen generate --quiet
  # `rest`: what others haven't written yet is only missed when it is called.
  nice xcodebuild -jobs 2 -project Chat.xcodeproj -scheme Chat -configuration Debug -destination "generic/platform=iOS Simulator" ARCHS=arm64 ${REST:+OTHER_LDFLAGS="-undefined dynamic_lookup"} \
    -derivedDataPath build/dd build > "$O/build.log" 2>&1 || true
  grep -E 'error:|duplicate symbol|^  "_|\*\* BUILD' "$O/build.log" | cut -c1-240 | sort -u | head -40
fi
cp "$F/ChatEngine" "$APP/Frameworks/ChatEngine.framework/ChatEngine"
codesign --force --sign - "$APP/Frameworks/ChatEngine.framework" 2>/dev/null
# What the app is entitled to stays: it was signed for the simulator with it.
codesign --force --sign - --preserve-metadata=entitlements,identifier "$APP" 2>/dev/null
[ -n "${SIM:-}" ] || exit 0
xcrun simctl install "$SIM" "$APP"
