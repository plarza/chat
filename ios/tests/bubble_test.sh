#!/bin/sh
# bubble_test.m with bubble.c and html.c as they are now, on the rest as build.sh has made it, in one turn: made and run; and html_test.c.
# SAN=address,undefined: these files are watched, the rest isn't.
#   tests/bubble_test.sh OUT [LOOK…]   draws those looks (0 to 10, see shots) into OUT, and leaves `check` and `bench` there as text
set -eu
cd "$(dirname "$0")/.."
E=../.deps/ui/engine; B=../.deps/protocol/c/base
if [ "${1:-}" != inside ]; then exec tests/build.sh with "$PWD/tests/bubble_test.sh" inside "$@"; fi
OUT="$2"; shift 2; mkdir -p "$OUT"
clang -Qunused-arguments -std=gnu23 -g -O2 ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer} -Wall -Wextra -Wno-unused-parameter -DTEST_BUBBLE -fobjc-arc -Icore -Iui -Ihost -I../core/include -I$B -I$E/src -I$E/hosts tests/bubble_test.m ui/bubble.c ui/html.c \
  $(ls build/mac/objects/*.o | grep -v -e tests-main -e core-voice -e ui-bubble -e ui-html) -o "$OUT/bubble_test" -Wl,-undefined,dynamic_lookup -Wl,-w -lsqlite3 -lz -licucore \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)
clang -std=gnu23 -g -O2 ${SAN:+-fsanitize=$SAN} -DTEST_HTML -Icore -Iui -Ihost -I../core/include -I$B -I$E/src tests/html_test.c $B/base.c $B/unicode.c -licucore -o "$OUT/html_test"
"$OUT/html_test" 4 > "$OUT/html" 2>&1 &
for l; do "$OUT/bubble_test" shots "$OUT" $l > "$OUT/log$l" 2>&1 & done
"$OUT/bubble_test" check > "$OUT/check" 2>&1 & "$OUT/bubble_test" bench > "$OUT/bench" 2>&1 &
wait
