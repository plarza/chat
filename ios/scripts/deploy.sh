#!/bin/sh
# Build it for release, install it on the iPhone and open it.
set -eu
cd "$(dirname "$0")/.."
# The AV1 encoder the app links, built once.
[ -d build/SvtAv1Enc.xcframework ] || scripts/svtav1.sh
# The engine, then the project around it.
# Invoke Cargo's run command directly so Forge selects its compiler for xtask and the engine.
(cd ../sdk && cargo run --quiet --target-dir target/tools --package xtask -- apple --only phone)
xcodegen generate --quiet
exec "${UI:-$HOME/aza/ui}/scripts/phone.sh" Chat.xcodeproj Chat
