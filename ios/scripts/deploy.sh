#!/bin/sh
# Build it for release, install it on the iPhone and open it.
set -eu
cd "$(dirname "$0")/.."
[ ! -e build/ChatEngine.xcframework/STAND-IN ] || { echo "ios/build/ChatEngine.xcframework is the made-up account of tests/sim_fake.sh. Delete it, and this builds the real one." >&2; exit 1; }
# The engine, then the project around it.
../core/apple.sh phone
xcodegen generate --quiet
exec "${STD:-$HOME/aza/std}/scripts/phone.sh" Chat.xcodeproj Chat
