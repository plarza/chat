#!/bin/sh
# Builds tests/media_test.m against the objects tests/build.sh made, and runs it: see there. In its turn: tests/build.sh with tests/media_test.sh [SAN=…, SVT=… before it]
set -e
cd "$(dirname "$0")/.."
S="${SAN:+-$(echo "$SAN" | tr , -)}"; OBJECTS="build/mac/objects$S"; O="build/mac/media_test$S"; mkdir -p "$O"; rm -f "$O/failed"
F="-std=gnu23 -g -O1 -DTEST_MEDIA -Wall -Wextra -Wno-unused-parameter -fobjc-arc -Icore -I../core/include -I../.deps/protocol/c/base -I../.deps/ui/engine/src ${SVT:+-I$SVT/include/svt-av1} ${SAN:+-fsanitize=$SAN}"
clang $F -c tests/media_test.m -o "$O/test.o"
FILM="$OBJECTS/core-film.m.o"
[ -z "${SVT:-}" ] || { FILM="$O/film.o"; clang $F -c core/film.m -o "$FILM"; }
clang ${SAN:+-fsanitize=$SAN} -o "$O/media_test" "$O/test.o" "$FILM" $(for p in media attach avif voice; do echo "$OBJECTS/core-$p.m.o"; done) "$OBJECTS/core-attach_says.c.o" "$OBJECTS/engine-stranger.m.o" "$OBJECTS"/base-*.o ${SVT:+$SVT/lib/libSvtAv1Enc.a} -licucore -lz \
  $(for f in Foundation AppKit CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreLocation; do printf ' -framework %s' $f; done)
[ $# -gt 0 ] && exec "$O/media_test" "$@"
for p in pictures attachments names films voices silence; do "$O/media_test" $p >"$O/$p.log" 2>&1 || echo "$p" >>"$O/failed" & done
wait
cat "$O"/*.log
[ ! -f "$O/failed" ] || { rm "$O/failed"; exit 1; }
