#!/bin/sh
# Build it for release, install it on the iPhone and open it.
set -eu
cd "$(dirname "$0")/.."
[ ! -e build/ChatEngine.xcframework/STAND-IN ] || { echo "ios/build/ChatEngine.xcframework is the made-up account of tests/sim_fake.sh. Delete it, and this builds the real one." >&2; exit 1; }
# The AV1 encoder the app links, built once.
[ -d build/SvtAv1Enc.xcframework ] || scripts/svtav1.sh
# The engine, then the project around it.
# Invoke Cargo's run command directly so Forge selects its compiler for xtask and the engine.
(cd ../sdk && cargo run --quiet --target-dir target/tools --package xtask -- apple --only phone)
xcodegen generate --quiet
exec "${UI:-$HOME/aza/ui}/scripts/phone.sh" Chat.xcodeproj Chat
