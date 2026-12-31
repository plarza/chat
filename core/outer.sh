# For make.sh and apple.sh: what the engine is made of, and how the two libraries that aren't ours are built. Has P, CIPHER and ZSTD from them.
export SQL="-w -DSQLITE_HAS_CODEC -DSQLITE_TEMP_STORE=2 -DSQLITE_EXTRA_INIT=sqlcipher_extra_init -DSQLITE_EXTRA_SHUTDOWN=sqlcipher_extra_shutdown -DHAVE_STDINT_H=1 -DSQLCIPHER_CRYPTO_CC
  -DSQLITE_CORE -DSQLITE_DEFAULT_FOREIGN_KEYS=1 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_STAT4 -DSQLITE_THREADSAFE=2 -DHAVE_USLEEP=1 -DHAVE_ISNAN -DHAVE_LOCALTIME_R"
outer_built() { # folder, and more for the compiler: libouter.a in it
  mkdir -p "$1"; export OUT="$1" MORE="${2:-}"
  { echo "$CIPHER/sqlcipher.c"; ls "$ZSTD"/common/*.c "$ZSTD"/compress/*.c "$ZSTD"/decompress/*.c "$ZSTD"/dictBuilder/*.c; } |
    xargs -P 8 -n 1 sh -c 'xcrun clang -O2 $MORE $SQL -DZSTD_DISABLE_ASM -I"$CIPHER" -c "$1" -o "$OUT/$(basename "$1").o"' _
  rm -f "$OUT/libouter.a"; ar rcs "$OUT/libouter.a" "$OUT"/*.o
}
ours() { ls *.c "$P"/base/*.c "$P"/base/*.m "$P"/store/*.c "$P"/crypto/sha2.c "$P"/crypto/aes.c "$P"/crypto/curve25519.c; }
