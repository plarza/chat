#!/bin/sh
# The core in C, and its tests against the Rust engine. core/make.sh [TEST…] [-- ARGUMENTS]; SAN=address,undefined.
set -eu
cd "$(dirname "$0")"; ../deps.sh; P=../.deps/protocol/c O=build/${SAN:-release}; mkdir -p "$O" build/lib
# SQLCipher and zstd, as the Rust engine has them.
crates=$(ls -d "${CARGO_HOME:-$HOME/.cargo}"/registry/src/*/ | head -1); CIPHER=$(ls -d "$crates"sqlcipher-src-*/sqlcipher | tail -1) ZSTD=$(ls -d "$crates"zstd-sys-*/zstd/lib | tail -1)
export O CIPHER ZSTD FLAGS="-std=gnu23 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -I$CIPHER -I$ZSTD"
[ -z "${SAN:-}" ] || FLAGS="$FLAGS -O1 -fsanitize=$SAN -fno-sanitize-recover=all"
export SQL="-O2 -w -DSQLITE_HAS_CODEC -DSQLITE_TEMP_STORE=2 -DSQLITE_EXTRA_INIT=sqlcipher_extra_init -DSQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown -DHAVE_STDINT_H=1 -DSQLCIPHER_CRYPTO_CC
  -DSQLITE_CORE -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_STAT4 -DSQLITE_THREADSAFE=2 -DHAVE_USLEEP=1 -DHAVE_ISNAN -DHAVE_LOCALTIME_R"
[ -e build/lib/libouter.a ] || {
  { echo "$CIPHER/sqlcipher.c"; ls "$ZSTD"/common/*.c "$ZSTD"/compress/*.c "$ZSTD"/decompress/*.c "$ZSTD"/dictBuilder/*.c; } | xargs -P 8 -n 1 sh -c 'xcrun clang $SQL -DZSTD_DISABLE_ASM -I"$CIPHER" -c "$1" -o "build/lib/$(basename "$1").o"' _
  ar rcs build/lib/libouter.a build/lib/*.o; }
all=$(ls *.c "$P"/base/*.c "$P"/base/*.m "$P"/store/*.c "$P"/crypto/sha2.c "$P"/crypto/aes.c "$P"/crypto/curve25519.c)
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
