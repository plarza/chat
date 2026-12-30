#!/bin/sh
# Chat for Chrome: every file of the iPhone app's C, as it is, with what the phone does by itself done by the page (host.c, host.js, cf.c, system.c, shim/). Prints the folder to serve.
#   web/make.sh          with the tests' made-up account, until the engine is here
set -eu
cd "$(dirname "$0")/../ios"; E=../.deps/ui/engine B=../.deps/protocol/c/base O=../web/build/objects; mkdir -p "$O"
command -v zig >/dev/null || { echo "mise install zig" >&2; exit 1; }
export O FLAGS="-target wasm32-wasi -std=gnu23 -O2 -msimd128 -fblocks -DWEB_FAKE -Wno-everything -I../web/shim -include ../web/shim/web.h -Icore -Iui -Ihost -Itests -I../sdk/include -I$B -I$E/src -I$E/hosts"
ls ui/*.c core/*.c tests/fake.c host/opens.c host/qr_read.c "$B"/*.c "$E"/src/*.c "$E"/hosts/web.c "$E"/hosts/letters.c ../web/*.c | grep -v /task.c | xargs -P 8 -I{} sh -c '
  o="$O/$(basename "$(dirname "{}")")-$(basename "{}").o"; zig cc $FLAGS -c "{}" -o "$o" 2>"$o.log" || { grep -m3 error: "$o.log" >&2; exit 1; }'
zig cc -target wasm32-wasi -mexec-model=reactor -O2 -s "$O"/*.o -o ../web/build/app.wasm
../web/build.sh
