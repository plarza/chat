#!/bin/sh
# Debug build for a simulator, installed there. SIM is the simulator's UDID (default: booted).
set -eu
set -o pipefail
cd "$(dirname "$0")/.."
SIM="${SIM:-booted}"
# The engine, then the project around it.
(cd ../sdk && cargo xtask ios --dev)
xcodebuild -project Chat.xcodeproj -scheme Chat -configuration Debug -destination "platform=iOS Simulator,id=$SIM" ARCHS=arm64 \
  -derivedDataPath build/dd build 2>&1 | grep -E 'error:|\*\* BUILD'
xcrun simctl install "$SIM" build/dd/Build/Products/Debug-iphonesimulator/Chat.app
