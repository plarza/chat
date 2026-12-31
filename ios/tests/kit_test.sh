#!/bin/bash
# The parts alone, without the rest of Chat, on the objects tests/build.sh made: checks them, and draws them all into $1 if that is said. SAN=address,undefined: under that.
set -eu
cd "$(dirname "$0")/.."
export ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; BASE="$PWD/../.deps/protocol/c/base"; O="build/mac/objects${SAN:+-$(echo "$SAN" | tr , -)}"; P="$O/kit_test"; [ -z "${1:-}" ] || mkdir -p "$1"
clang -std=gnu23 -fobjc-arc -g -O1 ${SAN:+-fsanitize=$SAN} -DTEST_KIT -Wall -Wextra -Wno-unused-parameter -Icore -Iui -Ihost -I../core/include -I"$BASE" -I"$ENGINE/src" -I"$ENGINE/hosts" -o "$P" tests/kit_test.m \
  "$O"/ui-{kit,theme}.c.o "$O"/core-format.c.o "$O"/base-base.c.o $(ls "$O"/engine-*.o | grep -v robot) -Wl,-undefined,dynamic_lookup \
  $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate CoreImage; do printf ' -framework %s' $f; done) -lz
"$P" ${1:+"$1"}
