#!/bin/sh
# The engine for this Mac, for the tests: core/build/release/driver, which has it with JSON on stdin and stdout (tests/engine-driver.ts), and libchat_engine.dylib.
# SAN=address,undefined: under that, in core/build/address,undefined.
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
