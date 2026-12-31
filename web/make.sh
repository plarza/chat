#!/bin/sh
# Chat for Chrome: every file of the iPhone app's C, as it is, with what the phone does by itself done by the page (host.c, host.js, page.ts, cf.c, system.c, shim/). Prints the folder to serve.
#   web/make.sh          with the engine (engine.c, engine.ts, web/lib/worker, and in there core/ as core.ts and worker/ have it)
#   web/make.sh fake     with the tests' made-up account
set -eu
export LC_ALL=C                                              # files in one order wherever it is built: the same bytes come out
cd "$(dirname "$0")/../ios"; E=../.deps/ui/engine B=../.deps/protocol/c/base K=${1:-page} O=../web/build/objects-${1:-page}; mkdir -p "$O"
command -v zig >/dev/null || { echo "mise install zig" >&2; exit 1; }
F=; ours=../web/engine.c; [ "$K" = fake ] && F=-DWEB_FAKE ours=tests/fake.c
export O FLAGS="-target wasm32-wasi -std=gnu23 -O2 -msimd128 -fblocks $F -Wno-everything -I../web/shim -include ../web/shim/web.h -Icore -Iui -Ihost -Itests -I../core/include -I$B -I$E/src -I$E/hosts"
all=$(ls ui/*.c core/*.c host/opens.c host/qr_read.c "$B"/*.c "$E"/src/*.c "$E"/hosts/web.c "$E"/hosts/letters.c ../web/*.c | grep -v -e /task.c -e /http.c -e web/engine.c; echo "$ours")
echo "$all" | xargs -P 8 -I{} sh -c '
  o="$O/$(basename "$(dirname "{}")")-$(basename "{}").o"; zig cc $FLAGS -c "{}" -o "$o" 2>"$o.log" || { grep -m3 error: "$o.log" >&2; exit 255; }'
zig cc -target wasm32-wasi -mexec-model=reactor -O2 -s -Wl,--export=__stack_pointer $(echo "$all" | while read -r f; do echo "$O/$(basename "$(dirname "$f")")-$(basename "$f").o"; done) -o "../web/build/$K.wasm"
[ "$K" = fake ] || ../web/worker/make.sh >&2
[ -n "${ONLY_C:-}" ] || ../web/build.sh "$K"                 # ONLY_C=1: only web/build/page.wasm
