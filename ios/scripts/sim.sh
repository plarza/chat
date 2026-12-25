#!/bin/sh
# Debug build for a simulator, installed there. SIM is the simulator's UDID (default: booted).
set -eu
set -o pipefail
cd "$(dirname "$0")/.."
SIM="${SIM:-booted}"
# The engine and the AV1 encoder, then the project around them.
# Invoke Cargo's run command directly so Forge selects its compiler for xtask and the engine.
(cd ../sdk && cargo run --quiet --target-dir target/tools --package xtask -- apple --dev --only sim)
xcodegen generate --quiet
[ -d build/SvtAv1Enc.xcframework ] || scripts/svtav1.sh
xcodebuild -project Chat.xcodeproj -scheme Chat -configuration Debug -destination "platform=iOS Simulator,id=$SIM" ARCHS=arm64 \
  -derivedDataPath build/dd build 2>&1 | grep -E 'error:|\*\* BUILD'
xcrun simctl install "$SIM" build/dd/Build/Products/Debug-iphonesimulator/Chat.app
