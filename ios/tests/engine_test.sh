#!/bin/sh
# Runs engine_test.c: tests/engine_test.sh [fake|built|SERVER USER PASSWORD [TURNS]] (built: only builds the real one); SAN=thread (as it is) or address,undefined. For a homeserver of its own: engine_real.ts.
set -eu
cd "$(dirname "$0")/.."
SAN="${SAN:-thread}"; B=../.deps/protocol/c/base; U=../.deps/ui/engine/src; O=build/mac/engine; mkdir -p "$O"
F="-std=gnu23 -g -O1 -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter -fsanitize=$SAN -DTEST_ENGINE -Icore -Iui -Itests -I../core/include -I$B -I$U"
run="$O/engine_test-$(echo "$SAN" | tr , -)"
turn() { tests/build.sh with "$@"; }                         # compiling waits its turn on this Mac; the test itself is light
if [ "${1:-fake}" = fake ]; then
  shift $(($# ? 1 : 0))
  turn clang $F -DFAKE tests/engine_test.c core/engine.c core/rows.c tests/fake.c "$B"/base.c "$B"/json.c "$B"/snap.c "$B"/task.c -o "$run-fake"
  cd tests && exec "../$run-fake" "$@"
fi
turn clang $F tests/engine_test.c core/engine.c core/rows.c "$B"/base.c "$B"/json.c "$B"/snap.c "$B"/task.c build/mac/libchat_engine.dylib -Wl,-rpath,"$PWD/build/mac" -o "$run"
[ "$1" = built ] || exec "./$run" "$@"
