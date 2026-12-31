#!/bin/sh
# Settings, signing in and verifying gone through as by hand on the made-up account (settings_test.c), and the QR code read again by the system's own reader (qr_test.m).
# After tests/build.sh:   tests/build.sh with tests/settings_test.sh [colors|looks|cost|notifies|sessions|again|voice|keys|verifying|signing|qr]     SAN=address,undefined: under that
set -eu
cd "$(dirname "$0")/.."
ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; BASE="${BASE:-$PWD/../.deps/protocol/c/base}"
S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O="$PWD/build/mac/objects$S"; T="$PWD/build/mac/settings_test$S"
F="-std=gnu23 -g ${SAN:+-fsanitize=$SAN} -Wall -Wextra -Wno-unused-parameter -Icore -Iui -Ihost -Itests -I../core/include -I$BASE -I$ENGINE/src -I$ENGINE/hosts"
if [ "${1:-qr}" = qr ]; then
  clang $F -fobjc-arc -DTEST_QR -o "$T.qr" tests/qr_test.m core/qr.c -framework Foundation -framework CoreImage -framework CoreGraphics
  "$T.qr"
  [ $# = 0 ] || exit 0
fi
clang $F -DTEST_SETTINGS -c tests/settings_test.c -o "$T.o"
clang $F -o "$T" "$T.o" $(ls "$O"/*.o | grep -v '/tests-main\.m\.o$') -Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)
"$T" "$ENGINE/assets/SF.ttf" "$@"
