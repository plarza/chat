#!/bin/sh
# The push gateway: push/make.sh OUT. For the machine it is made on: this Mac, or Linux. SAN=address,undefined: under that; CC: another compiler than the system's.
set -eu; cd "$(dirname "$0")/.."; [ -e .deps ] || ./deps.sh; P=.deps/std/c
files="push/gateway.c $P/tls/*.c $P/crypto/chacha.c $P/crypto/curve25519.c $P/crypto/mlkem.c $P/crypto/sha3.c $P/crypto/sha2.c $P/crypto/big.c $P/base/base.c $P/base/json.c $P/base/unicode.c"
case $(uname -s) in
  Darwin) set -- "$1" -framework CoreFoundation -framework Security -framework Foundation -licucore;;
  *) set -- "$1" -w -include $P/linux/linux.h -I$P/linux -lm;;
esac
out=$1; shift
${CC:-cc} -std=gnu23 -O3 -flto ${SAN:+-g -fsanitize=$SAN -fno-sanitize-recover=all} -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter $files "$@" -o "$out"
