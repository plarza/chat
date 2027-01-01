#!/bin/sh
# Chat for Chrome: every file of the iPhone app's C, as it is, with what the phone does by itself done by the page (host.c, host.js, page.ts, cf.c, system.c, shim/). Prints the folder to serve.
#   web/make.sh          with the engine (engine.c, engine.ts, src/lib/worker, and in there core/ as core.ts and worker/ have it)
#   web/make.sh fake     with the tests' made-up account
set -eu; export LC_ALL=C                                      # files in one order wherever it is built: the same bytes come out
cd "$(dirname "$0")/.."; ./deps.sh; export CC="$(.deps/std/engine/ftlc/get.sh)"; cd ios; E=../.deps/std/engine B=../.deps/std/c/base K=${1:-page}
F=; ours=../web/engine.c; [ "$K" = fake ] && F=-DWEB_FAKE ours=tests/fake.c
../web/film/make.sh & film=$!
[ "$K" = fake ] || ../web/worker/make.sh & 
"$E/ftlc/all.sh" "../web/build/$K" "-Os -std=gnu23 $F -I../web/shim -include ../web/shim/web.h -Icore -Iui -Ihost -Itests -I../core/include -I$B -I$E/src -I$E/hosts" \
  $(ls ui/*.c core/*.c host/opens.c host/qr_read.c "$B"/*.c "$E"/src/*.c "$E"/hosts/web.c "$E"/hosts/letters.c ../web/*.c | grep -v -e /task.c -e /http.c -e web/engine.c) "$ours"
wait $!; wait $film
[ -n "${ONLY_C:-}" ] || ../web/build.sh "$K"                  # ONLY_C=1: only web/build/page.wasm, core.wasm and film.wasm
