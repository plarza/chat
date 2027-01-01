#!/bin/sh
# core/tests/tools/pictures.sh: the pictures' store once it is full. After core/make.sh
set -eu; cd "$(dirname "$0")/../.."; O=build/release P=../.deps/std/c; . ./ours.sh
xcrun clang -std=gnu23 -O2 -g -Wall -Wno-missing-field-initializers tests/tools/pictures.c $(ours | sed "s|.*/std/c/||; s|/|-|g; s|.*|$O/&.o|") -licucore -lz -framework Foundation -framework Security -framework CoreFoundation -o "$O/pictures"
exec "$O/pictures"
