#!/bin/sh
# The engine (core/) as the worker's module: web/build/core.wasm. web/worker/make.sh
#   OUTER_ONLY=1: only what isn't ours of it, SQLCipher and zstd, compiled into web/build/core: it hardly ever changes, and takes the longest
set -eu
export LC_ALL=C                                              # files in one order wherever it is built: the same bytes come out
cd "$(dirname "$0")/../.."; ./deps.sh; P=.deps/protocol/c O=web/build/core; mkdir -p "$O"
CIPHER=.deps/sqlcipher/sqlcipher ZSTD=.deps/zstd/zstd/lib
export O FLAGS="-target wasm32-wasi -std=gnu23 -O3 -msimd128 -mbulk-memory -fblocks -DWEB_ENGINE -Wno-everything -Iweb/shim -include web/shim/web.h -I$P/base -I$CIPHER -I$ZSTD"
# SQLite and its cipher, by our own AES and SHA-2 (cipher.c). Its files are files.c's.
export OUTER="-target wasm32-wasi -O3 -msimd128 -mbulk-memory -w -Iweb/shim -DSQLITE_HAS_CODEC -DSQLITE_EXTRA_INIT=sqlcipher_extra_init -DSQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown -DHAVE_STDINT_H=1 -DSQLCIPHER_CRYPTO_CC -DSQLITE_CORE -DSQLITE_OS_OTHER=1 -DSQLITE_THREADSAFE=2 -include sys/time.h -DSQLITE_TEMP_STORE=3 -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_STAT4 -DSQLITE_OMIT_LOAD_EXTENSION
  -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_USE_ALLOCA -DZSTD_DISABLE_ASM"
# Only what level 3 needs of zstd (core/archive.c): it is ZSTD_dfast whatever the size, and the other ways to compress are 0.2 MB.
export LESS=; for way in GREEDY LAZY LAZY2 BTLAZY2 BTOPT BTULTRA; do LESS="$LESS -DZSTD_EXCLUDE_${way}_BLOCK_COMPRESSOR"; done
[ -n "${OUTER_ONLY:-}" ] || all=$(ls core/*.c $P/base/base.c $P/base/json.c $P/base/snap.c $P/base/unicode.c $P/store/*.c $P/crypto/sha2.c $P/crypto/aes.c $P/crypto/curve25519.c web/system.c web/cf.c web/worker/*.c)
newest=$(ls -t core/*.h core/*.inc web/shim/*.h web/shim/*/*.h $P/*/*.h web/worker/make.sh 2>/dev/null | head -1); export newest
one='o="$O/$(echo "$1" | tr / -).o"; [ "$o" -nt "$1" ] && [ "$o" -nt "$newest" ] || zig cc $HOW $([ "${1#*zstd/lib}" = "$1" ] || echo $LESS) -c "$1" -o "$o" 2>"$o.log" || { rm -f "$o"; grep -m6 error: "$o.log" >&2; exit 255; }'
{ echo "$CIPHER/sqlcipher.c"; ls "$ZSTD"/common/*.c "$ZSTD"/compress/*.c "$ZSTD"/decompress/*.c "$ZSTD"/dictBuilder/*.c | grep -v mt_compress; } > "$O/outer.txt"
newest=web/worker/make.sh HOW="$OUTER" xargs -P 8 -n 1 sh -c "$one" _ < "$O/outer.txt"
[ -z "${OUTER_ONLY:-}" ] || exit 0
echo "$all" | HOW="$FLAGS" xargs -P 8 -n 1 sh -c "$one" _
zig cc -target wasm32-wasi -mexec-model=reactor -O3 -s -Wl,--export=__stack_pointer $( { echo "$all"; cat "$O/outer.txt"; } | tr / - | sed "s|^|$O/|; s|$|.o|") -o web/build/core.wasm
ls -l web/build/core.wasm | awk '{print $5, $9}'
