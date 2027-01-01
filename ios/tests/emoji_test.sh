#!/bin/sh
# emoji_test.c with the objects build.sh made (run that first): what it is about and nothing else. SAN=address,undefined; `net`: asks the GIF search too.
set -eu
cd "$(dirname "$0")/.."
S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O=build/mac/objects$S; T=build/mac/emoji_test$S; B="$PWD/../.deps/std/c/base"
F="-std=gnu23 -g -O1 -Wall -Wextra -Wno-unused-parameter -DTEST_EMOJI -Icore -Iui -Ihost -I../core/include -I$B -I$PWD/../.deps/std/engine/src ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer}"
tests/build.sh with clang $F -o "$T" "$PWD/tests/emoji_test.c" $(for o in core-meaning.c core-emotes.c base-base.c base-json.c base-snap.c base-task.c base-unicode.c base-http.c base-http.m; do echo "$O/$o.o"; done) -framework Foundation -licucore -lz
"$T" "$@"
