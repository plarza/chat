#!/bin/sh
# The engine (core/) as the worker's module: web/build/core.wasm. web/worker/make.sh
set -eu; export LC_ALL=C
cd "$(dirname "$0")/../.."; ./deps.sh; export CC="${CC:-$(.deps/ui/engine/ftlc/get.sh)}"; P=.deps/protocol/c C=.deps/sqlcipher/sqlcipher Z=.deps/zstd/zstd/lib
# SQLite and its cipher, by our own AES and SHA-2 (cipher.c). Its files are files.c's.
sql="-DSQLITE_HAS_CODEC -DSQLITE_EXTRA_INIT=sqlcipher_extra_init -DSQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown -DHAVE_STDINT_H=1 -DSQLCIPHER_CRYPTO_CC -DSQLITE_CORE -DSQLITE_OS_OTHER=1 -DSQLITE_THREADSAFE=2 -include sys/time.h -DSQLITE_TEMP_STORE=3 -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_STAT4 -DSQLITE_OMIT_LOAD_EXTENSION
  -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_SHARED_CACHE -DSQLITE_USE_ALLOCA"
# Only what level 3 needs of zstd (core/archive.c): it is ZSTD_dfast whatever the size, and the other ways to compress are 0.2 MB.
zstd=-DZSTD_DISABLE_ASM; for way in GREEDY LAZY LAZY2 BTLAZY2 BTOPT BTULTRA; do zstd="$zstd -DZSTD_EXCLUDE_${way}_BLOCK_COMPRESSOR"; done
.deps/ui/engine/ftlc/all.sh web/build/core "-Os -std=gnu23 -DWEB_ENGINE -Iweb/shim -include web/shim/web.h -I$P/base -I$C -I$Z" \
  core/*.c $P/base/base.c $P/base/json.c $P/base/snap.c $P/base/unicode.c $P/store/*.c $P/crypto/sha2.c $P/crypto/aes.c $P/crypto/curve25519.c web/system.c web/cf.c web/worker/*.c \
  -- "-Os -Iweb/shim $sql" $C/sqlcipher.c -- "-Os $zstd" $(ls $Z/common/*.c $Z/compress/*.c $Z/decompress/*.c $Z/dictBuilder/*.c | grep -v mt_compress)
