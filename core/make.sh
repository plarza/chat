#!/bin/sh
# The core in C, and its tests against the Rust engine. core/make.sh [TEST…] [-- ARGUMENTS]; SAN=address,undefined.
set -eu
cd "$(dirname "$0")"; ../deps.sh; B=../.deps/protocol/c/base O=build/${SAN:-release}; mkdir -p "$O"
export O FLAGS="-std=gnu23 -O2 -g -Wall -Wextra -Wno-missing-field-initializers"
[ -z "${SAN:-}" ] || FLAGS="$FLAGS -O1 -fsanitize=$SAN -fno-sanitize-recover=all"
all=$(ls *.c "$B"/*.c "$B"/*.m)
newest=$(ls -t *.h *.inc "$B"/*.h "$B"/*.inc | head -1); export newest
echo "$all" | xargs -P 8 -n 1 sh -c 'o=$O/$(basename "$1").o; [ "$o" -nt "$1" ] && [ "$o" -nt "$newest" ] || xcrun clang $FLAGS -c "$1" -o "$o"' _
objects=$(for f in $all; do echo "$O/$(basename "$f").o"; done)
(cd ../sdk/core && cargo build -q --profile oracle --features oracle)
install_name_tool -id "$PWD/../sdk/target/oracle/libchat_core.dylib" ../sdk/target/oracle/libchat_core.dylib 2>/dev/null
tests=; while [ $# -gt 0 ] && [ "$1" != -- ]; do tests="$tests $1"; shift; done; [ $# -gt 0 ] && shift
tests=${tests:-$(ls tests/*.c | sed 's|.*/||; s|\.c$||')}
for t in $tests; do  # all at once, each heard out by itself
  { xcrun clang $FLAGS "tests/$t.c" $objects ../sdk/target/oracle/libchat_core.dylib -lsqlite3 -licucore -lz -framework Foundation -framework Security -framework CoreFoundation -o "$O/$t" &&
    "$O/$t" "$@"; } > "$O/$t.log" 2>&1 && touch "$O/$t.ok" || rm -f "$O/$t.ok" &
done
wait; bad=0; for t in $tests; do cat "$O/$t.log"; [ -e "$O/$t.ok" ] || bad=1; done; exit $bad
