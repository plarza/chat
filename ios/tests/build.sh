#!/bin/sh
# Chat's C on this Mac, without a phone or Xcode: everything but what only iOS has, on a made-up account (fake.c).
#   tests/build.sh           builds what changed; SAN=address,undefined or thread: under that. Prints the program's path
#   tests/build.sh try F…    only compiles these files, with every warning
#   tests/build.sh with CMD… runs anything else that is heavy, in its turn: a compile or a test of your own
# One set of objects for everybody, and one build at a time on this Mac, six files side by side, with three other things beside it: whoever comes second finds most of it done. What a file includes
# is known, so a changed header compiles only what reads it. A file that doesn't compile leaves its last good object, and what nobody has written yet is only
# missed when it is called.
set -u
from=$PWD; case "$0" in /*) ;; *) exec "$PWD/$0" "$@";; esac
cd "$(dirname "$0")/.."
ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; BASE="${BASE:-$PWD/../.deps/protocol/c/base}"
mkdir -p build/mac
if [ "${1:-}" != inside ]; then turn=turn; if [ "${1:-}" = with ]; then
    # The first of three lanes that is free; where none is, the one that is next. What was asked for says itself how it ended, so whether it began is noted.
    began=$(mktemp -t chat-turn); trap 'rm -f "$began"' EXIT
    for lane in 0 1 2; do
      FROM=$from BEGAN=$began /usr/bin/lockf -k -s -t 0 build/mac/turn-with-$lane "$0" inside "$@"; how=$?
      [ -s "$began" ] && exit $how
    done
    rm -f "$began"; turn=turn-with-$(($$ % 3))
  fi; FROM=$from exec /usr/bin/lockf -k build/mac/$turn "$0" inside "$@"; fi
shift
S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O=build/mac/objects$S; mkdir -p "$O"
F="-std=gnu23 -g $([ "$S" ] && echo "-O1 -fsanitize=$SAN -fno-omit-frame-pointer" || echo -O1) -Wall -Wextra -Wno-unused-parameter -Icore -Iui -Ihost -Itests -I../core/include -I$BASE -I$ENGINE/src -I$ENGINE/hosts -I$ENGINE/tests"
[ "${1:-}" = with ] && { shift; [ -z "${BEGAN:-}" ] || echo 1 > "$BEGAN"; unset BEGAN; cd "$FROM"; exec nice "$@"; }   # where it was asked for
if [ "${1:-}" = try ]; then shift; bad=0; for f; do case "$f" in *.m) A=-fobjc-arc;; *) A=;; esac; clang $F $A -fsyntax-only "$f" || bad=1; done; exit $bad; fi
[ -f "$ENGINE/build/ui.metallib" ] && [ -z "$(find "$ENGINE/shaders" -newer "$ENGINE/build/ui.metallib" -name '*.wgsl' | head -1)" ] || "$ENGINE/build.sh" >/dev/null 2>&1
M="$O/Makefile"; : > "$M.new"; all=
for f in core/*.c core/*.m ui/*.c tests/main.m tests/fake.c tests/host.m "$ENGINE"/src/*.c "$ENGINE"/hosts/*.m "$ENGINE"/tests/robot.c "$BASE"/*.c "$BASE"/*.m "$BASE"/../film/*.c "$BASE"/../av1/*.c; do
  [ -f "$f" ] || continue
  case "$f" in "$ENGINE"/*) n=engine;; "$BASE"/*) n=base;; *) n=$(dirname "$f");; esac
  case "$f" in *.m) A=-fobjc-arc;; *) A=;; esac
  o="$O/$n-$(basename "$f").o"; all="$all $o"
  printf '%s: %s\n\t@touch %s.at; clang %s %s -MMD -MP -MT %s -MF %s.d -c %s -o %s.new 2>%s.log && touch -r %s.at %s.new && mv %s.new %s || { echo "doesn'"'"'t compile: %s"; grep -m3 error: %s.log; touch %s.bad; }\n' "$o" "$f" "$o" "$F" "$A" "$o" "$o" "$f" "$o" "$o" "$o" "$o" "$o" "$o" "$f" "$o" "$o" >> "$M.new"
done   # an object is as old as when its compile began: what was saved meanwhile is compiled again
printf 'all: %s\n-include %s/*.d\n' "$all" "$O" >> "$M.new"; mv "$M.new" "$M"
nice make -k -s -j6 -f "$M" all
L=build/mac/libchat_engine.dylib; K="$O/declared"           # the engine's functions are all there, made up and real: looked at when one of them is another
if [ ! -f "$K" ] || [ -n "$(find ../core/include/chat_engine.h "$O/tests-fake.c.o" $L -newer "$K" 2>/dev/null | head -1)" ]; then tests/declared.sh "$O/tests-fake.c.o" && touch "$K"; fi
ready=; for o in $all; do [ -f "$o" ] && ready="$ready $o"; done
P="build/mac/chat$S"
if [ ! -x "$P" ] || [ -n "$(find $ready -newer "$P" | head -1)" ]; then
  clang ${SAN:+-fsanitize=$SAN} -o "$P.$$" $ready -Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lz -licucore \
    $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done) 2>&1 | grep -v 'ld: warning' | head -20
  [ -x "$P.$$" ] && mv "$P.$$" "$P"
fi
[ -x "$P" ] && echo "$PWD/$P"
