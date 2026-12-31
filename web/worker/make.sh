#!/bin/sh
# The engine (core/) as the worker's module: web/build/core.wasm. web/worker/make.sh
set -eu; export LC_ALL=C
cd "$(dirname "$0")/../.."; ./deps.sh; export CC="${CC:-$(.deps/ui/engine/ftlc/get.sh)}"; P=.deps/protocol/c
.deps/ui/engine/ftlc/all.sh web/build/core "-Os -std=gnu23 -DWEB_ENGINE -Iweb/shim -include web/shim/web.h -I$P/base" \
  core/*.c $P/base/base.c $P/base/fold.c $P/base/json.c $P/base/snap.c $P/base/unicode.c $P/keep/keep.c $P/press/press.c $P/film/flow.c $P/crypto/sha2.c $P/crypto/aes.c $P/crypto/chacha.c $P/crypto/curve25519.c web/system.c web/cf.c web/worker/*.c
