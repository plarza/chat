#!/bin/sh
# Chat whole on this Mac, without a window, on a real homeserver with real encryption: build/mac/chat-real is everything tests/build.sh makes, but with the engine itself
# (build/mac/libchat_engine.dylib, from `cargo xtask apple --only mac` in sdk/) where fake.c is otherwise. real.ts plays it: a homeserver of its own, and several of these.
#   tests/real.sh built          only builds it. Prints its path. SAN=address,undefined: under that, here and below; the engine itself isn't
#   tests/real.sh [STEP…]        goes through real.ts's steps, or those: talks verifying recovery identity leaving softly network search days voice web names long. KEEP=folder: its pictures stay there. ONLY=words: just the parts of a step with those in their name
# Never a real account: each has a store, a Keychain and preferences of its own in a temporary folder.
set -eu
cd "$(dirname "$0")/.."
ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}"; BASE="${BASE:-$PWD/../.deps/protocol/c/base}"; S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O="$PWD/build/mac/objects$S"; export CHAT_REAL="$PWD/build/mac/chat-real$S"; P="$CHAT_REAL"
if [ "${1:-}" = link ]; then
  clang -std=gnu23 -g -O1 ${SAN:+-fsanitize=$SAN} -fobjc-arc -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -DCHAT_REAL -Icore -Iui -Ihost -Itests -I../sdk/include -I"$BASE" -I"$ENGINE/src" -I"$ENGINE/hosts" -I"$ENGINE/tests" -c tests/main.m -o "$P.o"
  exec clang ${SAN:+-fsanitize=$SAN} -o "$P" "$P.o" $(ls "$O"/*.o | grep -v -e '/tests-main\.m\.o$' -e '/tests-fake\.c\.o$') build/mac/libchat_engine.dylib -Wl,-rpath,"$PWD/build/mac" -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore \
    $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)
fi
[ -f build/mac/libchat_engine.dylib ] || { echo "first: cd sdk && cargo xtask apple --only mac"; exit 1; }
[ "${1:-}" = as-it-is ] && shift || { tests/build.sh >/dev/null; tests/build.sh with "$PWD/tests/real.sh" link; }
[ "${1:-}" = built ] && { echo "$P"; exit; }
if [ $# = 0 ]; then                                          # all of them, each with a homeserver of its own: SIDE=4, so many at once
  export me="$PWD/tests/real.sh" out="$PWD/build/mac/real"; mkdir -p "$out"
  printf '%s\n' talks verifying recovery identity leaving softly network search days voice web names long | xargs -P "${SIDE:-4}" -I{} sh -c '"$me" as-it-is {} >"$out/{}.log" 2>&1; how=$?; if [ $how = 0 ]; then grep "^✓" "$out/{}.log"; else grep "✗" "$out/{}.log" || echo "✗ {}, exit $how"; exit 1; fi'
  exit
fi
exec bun tests/real.ts "$@"
