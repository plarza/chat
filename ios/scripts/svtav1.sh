#!/usr/bin/env bash
# Builds SVT-AV1's encoder for the iPhone and its simulator, as ios/build/SvtAv1Enc.xcframework:
# Apple's chips decode AV1 but none encodes it, so videos are made AV1 in software (VideoEncoding).
#
# Resumable: the checkout and each platform's build are kept in ios/build/svtav1; a re-run only
# rebuilds what changed. Pass --clean to start over.
set -euo pipefail

REF="v4.3.0"   # SVT-AV1's latest release
IOS="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$IOS/build/svtav1"
OUT="$IOS/build/SvtAv1Enc.xcframework"

[[ "${1:-}" == "--clean" ]] && rm -rf "$WORK" "$OUT"
mkdir -p "$WORK"

if [[ ! -d "$WORK/src/.git" ]]; then
  git clone --quiet --depth 1 --branch "$REF" https://gitlab.com/AOMediaCodec/SVT-AV1.git "$WORK/src"
fi

build() { # sdk
  local sdk="$1" dir="$WORK/$1"
  cmake -S "$WORK/src" -B "$dir" -G "Unix Makefiles" \
    -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT="$sdk" -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=18.0 -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_APPS=OFF -DBUILD_DEC=OFF -DBUILD_TESTING=OFF \
    -DENABLE_NASM=OFF -DCOMPILE_C_ONLY=OFF -DSVT_AV1_LTO=OFF \
    -DCMAKE_INSTALL_PREFIX="$dir/install" >/dev/null
  cmake --build "$dir" --config Release -j "$(sysctl -n hw.ncpu)" >/dev/null
  cmake --install "$dir" >/dev/null
  # Swift imports it as a module.
  local inc="$dir/install/include/svt-av1"
  cat > "$inc/module.modulemap" <<'EOF'
module SvtAv1Enc {
    header "EbSvtAv1Enc.h"
    link "SvtAv1Enc"
    export *
}
EOF
}

build iphoneos
build iphonesimulator

rm -rf "$OUT"
xcodebuild -create-xcframework \
  -library "$WORK/iphoneos/install/lib/libSvtAv1Enc.a" -headers "$WORK/iphoneos/install/include/svt-av1" \
  -library "$WORK/iphonesimulator/install/lib/libSvtAv1Enc.a" -headers "$WORK/iphonesimulator/install/include/svt-av1" \
  -output "$OUT" >/dev/null
echo "built $OUT"
