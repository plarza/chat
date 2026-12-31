#!/bin/sh
# The core in C, and its tests against the Rust engine. core/make.sh [TEST…] [-- ARGUMENTS]; SAN=address,undefined.
set -eu
cd "$(dirname "$0")"; ../deps.sh; P=../.deps/protocol/c O=build/${SAN:-release}; mkdir -p "$O" build/lib
CIPHER=../.deps/sqlcipher/sqlcipher ZSTD=../.deps/zstd/zstd/lib
export O CIPHER ZSTD FLAGS="-std=gnu23 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -I$CIPHER -I$ZSTD"
[ -z "${SAN:-}" ] || FLAGS="$FLAGS -O1 -fsanitize=$SAN -fno-sanitize-recover=all"
. ./outer.sh
[ build/lib/libouter.a -nt ../.deps/sqlcipher/.rev ] && [ build/lib/libouter.a -nt ../.deps/zstd/.rev ] || {
  outer_built build/lib; }
all=$(ours)
newest=$(ls -t *.h *.inc "$P"/*/*.h "$P"/base/*.inc | head -1); export newest
echo "$all" | xargs -P 8 -n 1 sh -c 'o=$O/$(echo "$1" | sed "s|.*/protocol/c/||; s|/|-|g").o; [ "$o" -nt "$1" ] && [ "$o" -nt "$newest" ] || xcrun clang $FLAGS -c "$1" -o "$o"' _
objects=$(for f in $all; do echo "$O/$(echo "$f" | sed 's|.*/protocol/c/||; s|/|-|g').o"; done)
link="-licucore -lz -framework Foundation -framework Security -framework CoreFoundation"
xcrun clang $FLAGS tests/tools/driver.c $objects build/lib/libouter.a $link -o "$O/driver" &
xcrun clang $FLAGS -dynamiclib -install_name @rpath/libchat_engine.dylib -Wl,-exported_symbol,'_chat_*' $objects build/lib/libouter.a $link -o "$O/libchat_engine.dylib" & wait
[ "${1:-}" != built ] || exit 0
(cd ../sdk/core && cargo build -q --profile oracle --features oracle)
install_name_tool -id "$PWD/../sdk/target/oracle/libchat_core.dylib" ../sdk/target/oracle/libchat_core.dylib 2>/dev/null
tests=; while [ $# -gt 0 ] && [ "$1" != -- ]; do tests="$tests $1"; shift; done; [ $# -gt 0 ] && shift
tests=${tests:-$(ls tests/*.c | sed 's|.*/||; s|\.c$||')}
for t in $tests; do  # all at once, each heard out by itself
  { xcrun clang $FLAGS "tests/$t.c" $objects build/lib/libouter.a ../sdk/target/oracle/libchat_core.dylib -licucore -lz -framework Foundation -framework Security -framework CoreFoundation -o "$O/$t" &&
    "$O/$t" "$@"; } > "$O/$t.log" 2>&1 && touch "$O/$t.ok" || rm -f "$O/$t.ok" &
done
wait; bad=0; for t in $tests; do cat "$O/$t.log"; [ -e "$O/$t.ok" ] || bad=1; done; exit $bad
