#!/bin/sh
# The push gateway: push/make.sh OUT. For the machine it is made on: this Mac, or Linux. SAN=address,undefined: under that; CC: another compiler than the system's.
set -eu; cd "$(dirname "$0")/.."; [ -e .deps ] || ./deps.sh; P=.deps/protocol/c
files="push/gateway.c $P/tls/tls.c $P/tls/x509.c $P/tls/h2.c $P/crypto/chacha.c $P/crypto/curve25519.c $P/crypto/sha2.c $P/crypto/big.c $P/base/base.c $P/base/json.c $P/base/unicode.c"
case $(uname -s) in
  Darwin) set -- "$1" -framework CoreFoundation -framework Security -framework Foundation -licucore;;
  *) set -- "$1" -include $P/linux/linux.h -I$P/linux -lm;;
esac
out=$1; shift
${CC:-cc} -std=gnu23 -O2 ${SAN:+-g -fsanitize=$SAN -fno-sanitize-recover=all} -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-format -Wno-unused-result $files "$@" -o "$out"
