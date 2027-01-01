#!/bin/sh
# tests/write_test.c on everybody's objects: what is worked out while one writes. SAN=address,undefined: under that. tests/build.sh first, with the same SAN.
case "$0" in /*) me=$0;; *) me=$PWD/$0;; esac
if [ "${1:-}" != inside ]; then exec "$(dirname "$0")/build.sh" with "$me" inside; fi
cd "$(dirname "$0")/.." || exit 1
ENGINE="${ENGINE:-$PWD/../.deps/std/engine}"; BASE="${BASE:-$PWD/../.deps/std/c/base}"; O="build/mac/objects${SAN:+-$(echo "$SAN" | tr , -)}"; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
for f in draw font path scene touch astc skin letters books; do all="$all $O/engine-$f.c.o"; done
for f in base json unicode snap; do all="$all $O/base-$f.c.o"; done
clang -std=gnu23 -g -O1 ${SAN:+-fsanitize=$SAN} -DTEST_WRITE -Icore -Iui -Ihost -I../core/include -I"$BASE" -I"$ENGINE/src" -Wl,-undefined,dynamic_lookup -o "$T/test" tests/write_test.c $all && FONT="$ENGINE/assets/SF.ttf" "$T/test"
