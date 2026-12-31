#!/bin/sh
# What talk_test.m holds a conversation to, on the objects build.sh made: tests/build.sh with tests/talk_test.sh; SAN as there.
set -e
cd "$(dirname "$0")/../.."
S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O=ios/build/mac/objects$S; T=ios/build/mac/talk_test$S
E=.deps/ui/engine; B=.deps/protocol/c/base
clang -std=gnu23 -g -O1 ${SAN:+-fsanitize=$SAN} -fobjc-arc -DTEST_TALK -Wall -Wextra -Wno-unused-parameter -Iios/core -Iios/ui -Iios/host -Iios/tests -Icore/include -I$B -I$E/src -I$E/hosts \
  ios/tests/talk_test.m $(ls $O/*.o | grep -v 'tests-main.m.o') -o "$T" -Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)
"$T" &
for how in bubbles rows bubbles-320; do GUESSES=$how "$T" & all="${all:-} $!"; done
bad=0; wait $(jobs -p | head -1) || bad=1; for p in $all; do wait $p || bad=1; done; exit $bad
