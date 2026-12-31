#!/bin/sh
# core/tests/tools/store_bench.sh [EVENTS]: after core/make.sh
set -eu; cd "$(dirname "$0")/../.."; O=build/release P=../.deps/protocol/c; . ./ours.sh; T=$(mktemp -d)
xcrun clang -std=gnu23 -O2 -g -Wall -Wno-missing-field-initializers -include math.h -include libproc.h tests/tools/store_bench.c $(ours | sed "s|.*/protocol/c/||; s|/|-|g; s|.*|$O/&.o|") -licucore -lz -framework Foundation -framework Security -framework CoreFoundation -o "$O/store_bench"
"$O/store_bench" "$T" "${1:-}"; rm -r "$T"
