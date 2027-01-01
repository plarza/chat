#!/bin/sh
# web/build/film.wasm: our AV1 encoder for the page's workers. web/film/make.sh
set -eu; export LC_ALL=C
cd "$(dirname "$0")/../.."; export CC="${CC:-$(.deps/std/engine/ftlc/get.sh)}"; P=${PROTOCOL:-.deps/protocol}/c
.deps/std/engine/ftlc/all.sh web/build/film "-O3 -std=gnu23 -I$P" "$P"/av1/*.c $(ls "$P"/film/*.c | grep -v -e /flow.c -e /pace.c) web/film/film.c
