#!/bin/sh
# The account, the chats and the people on an engine of their own (session_test.c): tests/build.sh with tests/session.sh [storms]
# SAN=address,undefined or thread: under that. What everybody's build has made already is linked as it is.
set -eu
cd "$(dirname "$0")/.."
BASE="${BASE:-$PWD/../.deps/std/c/base}"; ENGINE="${ENGINE:-$PWD/../.deps/std/engine}"
S="${SAN:+-$(echo "$SAN" | tr , -)}"; O=build/mac/session$S; mkdir -p "$O"
F="-std=gnu23 -g -O1 -DTEST_SESSION -Wall -Wextra -Wno-unused-parameter -Icore -Ihost -I../core/include -I$BASE -I$ENGINE/src ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer}"
fresh() { [ -f "$1" ] && [ -z "$(find "$2" core/*.h host/*.h ../core/include/*.h -newer "$1" -print -quit)" ]; }
all=
for f in tests/session_test.c core/session.c core/rooms.c core/people.c core/engine.c core/rows.c "$BASE"/*.c; do
  [ "$f" != "$BASE/http.c" ] || continue                       # it asks the system's, which isn't here
  case "$f" in "$BASE"/*) n=base;; *) n=$(dirname "$f");; esac
  o="build/mac/objects$S/$n-$(basename "$f").o"
  fresh "$o" "$f" || { o="$O/$(basename "$f").o"; fresh "$o" "$f" || clang $F -c "$f" -o "$o"; }
  all="$all $o"
done
clang ${SAN:+-fsanitize=$SAN} -o "$O/session" $all -framework CoreFoundation -licucore
exec "$O/session" "$@"
