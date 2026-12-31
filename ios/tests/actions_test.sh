#!/bin/bash
# What VoiceOver offers, on the objects tests/build.sh made. SAN=address,undefined: under that.
set -eu
cd "$(dirname "$0")/.."
export ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; O="build/mac/objects${SAN:+-$(echo "$SAN" | tr , -)}"; P="$O/actions_test"
clang -std=gnu23 -fobjc-arc -g -O1 ${SAN:+-fsanitize=$SAN} -DTEST_ACTIONS -Wall -Wextra -Wno-unused-parameter -Wno-gnu-conditional-omitted-operand -Icore -Iui -Ihost -Itests -I../core/include -I../.deps/protocol/c/base -I"$ENGINE/src" -I"$ENGINE/hosts" -o "$P" tests/actions_test.m \
  $(ls "$O"/*.o | grep -v tests-main) -Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)
"$P"
