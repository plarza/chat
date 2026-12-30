#!/bin/sh
# Chat's C on this Mac, without a phone or Xcode: ios/build/mac/$WHO/chat, everything but what only iOS has, on a made-up account (fake.c).
#   tests/build.sh           builds what changed; SAN=address,undefined or thread: under that
#   tests/build.sh try F…    only compiles these files, with every warning
# WHO: a folder of its own for whoever builds, so that several can at once. A file that doesn't compile leaves its last good object where it was, and what nobody has
# written yet is only missed when it is called.
set -u
cd "$(dirname "$0")/.."
ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; BASE="${BASE:-$PWD/../.deps/protocol/c/base}"
O=build/mac/${WHO:-all}${SAN:+-$(echo "$SAN" | tr , -)}; mkdir -p "$O"
F="-std=gnu23 -g -O${SAN:+1}${SAN:-2} -Wall -Wextra -Wno-unused-parameter -Icore -Iui -Ihost -Itests -I../sdk/include -I$BASE -I$ENGINE/src -I$ENGINE/hosts -I$ENGINE/tests"
[ -n "${SAN:-}" ] && F="$(echo "$F" | sed "s/-O1$SAN/-O1/") -fsanitize=$SAN -fno-omit-frame-pointer"
one() { case "$1" in *.m) clang $F -fobjc-arc -c "$1" -o "$2";; *) clang $F -c "$1" -o "$2";; esac; }
if [ "${1:-}" = try ]; then shift; bad=0; for f; do one "$f" "$O/try.o" || bad=1; done; exit $bad; fi
[ -x "$ENGINE/build/ui.metallib" ] || [ -f "$ENGINE/build/ui.metallib" ] || "$ENGINE/build.sh"
all=; run=0
for f in core/*.c core/*.m ui/*.c tests/*.c tests/*.m "$ENGINE"/src/*.c "$ENGINE"/hosts/metal.m "$ENGINE"/hosts/view.m "$ENGINE"/hosts/pictures.m "$ENGINE"/hosts/photo.m "$ENGINE"/hosts/film.m "$ENGINE"/hosts/editor.m "$ENGINE"/tests/robot.c "$BASE"/*.c "$BASE"/*.m; do
  [ -f "$f" ] || continue
  case "$f" in "$ENGINE"/*) n=engine;; "$BASE"/*) n=base;; *) n=$(dirname "$f");; esac
  o="$O/$(echo "$n-$(basename "$f")" | tr / -).o"; all="$all $o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ -n "$(find core ui host tests ../sdk/include "$ENGINE/src" "$ENGINE/hosts" "$BASE" -maxdepth 1 \( -name '*.h' -o -name '*.inc' \) -newer "$o" -print -quit)" ]; then
    { one "$f" "$o.new" 2>"$o.log" && mv "$o.new" "$o" || { echo "doesn't compile: $f"; grep -m3 error: "$o.log"; }; } &
    run=$((run + 1)); [ $((run % 6)) = 0 ] && wait
  fi
done
wait
ready=; for o in $all; do [ -f "$o" ] && ready="$ready $o"; done
clang ${SAN:+-fsanitize=$SAN} -o "$O/chat" $ready -Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage; do printf ' -framework %s' $f; done) 2>&1 | grep -v 'ld: warning' | head -20
[ -x "$O/chat" ] && echo "$PWD/$O/chat"
