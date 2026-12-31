#!/bin/sh
# The conversation's core, by itself (talk_core_test.c), against the objects everybody shares: tests/build.sh first, then in its turn
#   tests/build.sh with tests/talk_core_test.sh [bench | UPDATES [CHECK [CHANCE]]]        SAN=address,undefined or thread: under that, both times
set -eu
cd "$(dirname "$0")/.."
BASE=../.deps/protocol/c/base ENGINE=../.deps/ui/engine/src
S=${SAN:+-$(echo "$SAN" | tr , -)}; O=build/mac/objects$S; P=build/mac/talk_core_test$S
of=; for f in items talk pages lines send draft links engine rows format; do of="$of $O/core-$f.c.o"; done
for f in base json snap task unicode; do of="$of $O/base-$f.c.o"; done
[ -f "$O/Makefile" ] && nice make -k -s -j6 -f "$O/Makefile" $of
if [ ! -x "$P" ] || [ -n "$(find $of tests/talk_core_test.c -newer "$P" | head -1)" ]; then
  clang -std=gnu23 -g -O1 -Wall -Wextra -Wno-unused-parameter ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer} -DTEST_TALK -Icore -Iui -Ihost -I../core/include -I$BASE -I$ENGINE -I$ENGINE/../hosts \
    tests/talk_core_test.c $of -framework CoreFoundation -licucore -o "$P"
fi
TALK_TMP=$(mktemp -d); export TALK_TMP
trap 'rm -rf "$TALK_TMP"' EXIT
if [ "${1:-}" = side ]; then                                  # every check, side by side, and the storm of updates with four chances: side UPDATES
  for c in "places 1" "sending 1" "deleting 1" "drafts 1" "people 1" "files 1" "links 1" "more 1" "days 1" "model 1" "model 2" "model 3" "model 4"; do d=$TALK_TMP/$(echo $c | tr " " -); mkdir -p "$d"; TALK_TMP=$d "$P" "$2" $c & all="${all:-} $!"; done
  bad=0; for one in $all; do wait "$one" || bad=1; done; exit $bad
else "$P" "$@"; fi
