#!/bin/sh
# web/build/film.wasm: our AV1 encoder for the page's workers. web/film/make.sh
set -eu; export LC_ALL=C
cd "$(dirname "$0")/../.."; export CC="${CC:-$(.deps/ui/engine/ftlc/get.sh)}"; P=${PROTOCOL:-.deps/protocol}/c
.deps/ui/engine/ftlc/all.sh web/build/film "-O3 -std=gnu23 -I$P" "$P"/av1/*.c $P/film/look.c $P/film/motion.c $P/film/crew.c $P/film/plan.c $P/film/mp4.c web/film/film.c
