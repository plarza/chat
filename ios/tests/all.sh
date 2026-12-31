#!/bin/sh
# Every test that needs no phone, no server and no simulator, side by side: tests/all.sh [NAME…]
# SAN=address,undefined or thread: under that. SIDE=8: so many at once. What fails is said with the end of what it printed; all of it is in build/mac/all.
# And what needs the audio service of this Mac: tests/all.sh sound viewer photo-films photo-tracks photo-sounds photo-silence
# Left out, for they need more: engine_real.ts, real.sh, two_real.ts (a homeserver), over_old.sh, out_of_time.sh (a simulator), bench (a quiet Mac).
set -u; me="$(cd "$(dirname "$0")" && pwd)/all.sh"
cd "$(dirname "$0")/.."
export ENGINE="${ENGINE:-$PWD/../.deps/ui/engine}" HERE="$PWD"
S="${SAN:+-$(echo "${SAN:-}" | tr , -)}"; O="$PWD/build/mac/objects$S"; L="$PWD/build/mac/all$S"; export O L S
if [ "${1:-}" = one ]; then
  B=../.deps/protocol/c/base E="$ENGINE"; T="$L/$2.d"; rm -rf "$T"; mkdir -p "$T"; export TMPDIR="$T"
  F="-std=gnu23 -g -O1 ${SAN:+-fsanitize=$SAN} -Wall -Wextra -Wno-unused-parameter -Icore -Iui -Ihost -Itests -I../core/include -I$B -I$E/src -I$E/hosts"
  K="-Wl,-undefined,dynamic_lookup -Wl,-no_warn_duplicate_libraries -lsqlite3 -lz -licucore $(for f in Foundation AppKit Metal QuartzCore CoreText CoreGraphics ImageIO UniformTypeIdentifiers AVFoundation CoreMedia CoreVideo VideoToolbox Accelerate Security CoreImage AudioToolbox MapKit CoreLocation; do printf ' -framework %s' $f; done)"
  app() { ls "$O"/*.o | grep -v tests-main; }
  engine() { ls "$O"/engine-*.o; }
  case "$2" in
    actions | ui | kit | talk | write) exec tests/"$2"_test.sh;;
    check) exec tests/write_check.sh;;
    host) exec tests/host.sh;;
    notify) exec tests/notify.sh;;
    emoji) exec tests/emoji_test.sh;;
    engine) exec tests/engine_test.sh fake;;
    core) exec tests/talk_core_test.sh side 2048;;
    session) exec tests/session.sh 8;;
    order-talk) SIDE=4 exec tests/order.sh talk 1 16 $([ "${SAN:-}" = thread ] && echo pause 128 || echo sim 256);;
    order-session) SIDE=4 exec tests/order.sh session 1 16 $([ "${SAN:-}" = thread ] && echo pause || echo sim);;
    settings) exec tests/settings_test.sh;;
    bubble) tests/bubble_test.sh "$T" || exit 1; cat "$T/check" "$T/html"; [ -s "$T/check" ] && ! grep -qiE 'wrong:|assert|sanitizer|runtime error|[1-9][0-9]* wrong' "$T/check" "$T/html";;
    chats) clang $F -DTEST_CHATS tests/chats_test.c $(app) $K -o "$T/t" && "$T/t";;
    format) clang $F -fobjc-arc -DTEST_FORMAT tests/format_test.m "$O"/core-format.c.o "$O"/base-*.o $K -o "$T/t" && "$T/t";;
    search) clang $F -DTEST_SEARCH tests/search_test.c $B/base.c $B/json.c $B/snap.c $B/unicode.c -licucore -framework CoreFoundation -framework Security -o "$T/t" && "$T/t";;
    rows) clang $F -DTEST_ROWS tests/rows_test.c core/rows.c $B/base.c -o "$T/t" && "$T/t" 8;;
    media) tests/media_test.sh nothing >/dev/null 2>&1; for p in pictures attachments names; do build/mac/media_test"$S"/media_test $p || exit 1; done;;
    sound) tests/media_test.sh nothing >/dev/null 2>&1; for p in films voices silence; do build/mac/media_test"$S"/media_test $p || exit 1; done;;   # needs the Mac's audio service
    robot-0 | robot-1 | robot-2) cd .. && exec "ios/build/mac/chat$S" robot 64 "${2#robot-}";;
    play-*) cd .. && exec "ios/build/mac/chat$S" play 256 "${2#play-}";;
    viewer) cd .. && cp web/lib/demo/img/* "$E"/tests/words.mp4 "$T" && FAKE_IMAGES="$T" exec "ios/build/mac/chat$S" check viewer;;
    shots) cd .. && "ios/build/mac/chat$S" shots "$T" && n=$(ls "$T"/*.png | wc -l) && echo "$n pictures" && [ "$n" -ge "$(grep -o "shot [a-z]" ios/tests/shots.txt | wc -l)" ];;
    letters) clang $F -fobjc-arc -Wno-missing-field-initializers "$E"/tests/rich.m $(engine | grep -v robot) $K -o "$T/t" && cd "$E" && "$T/t" check;;
    once) clang $F -fobjc-arc -Wno-missing-field-initializers "$E"/tests/rich.m $(engine | grep -v robot) $K -o "$T/t" && cd "$E" && "$T/t" once;;
    fields) exec "$E"/tests/editor.sh "$O" ${SAN:+-fsanitize=$SAN};;
    long) OBJECTS="$O" exec "$E"/tests/lying.sh long ${SAN:+20000};;
    pages) OBJECTS="$O" exec "$E"/tests/lying.sh pages ${SAN:+64};;
    photo-build) OBJECTS="$O" exec "$E"/tests/photo.sh build;;
    photo-*) cd "$E" && exec env ${SAN:+SANITIZED=1} build/photo"$S"/photo check "${2#photo-}";;
    *) echo "no such test: $2"; exit 2;;
  esac
  exit
fi
if [ "${1:-}" = timed ]; then
  t=$(date +%s); perl -e 'alarm shift; exec @ARGV' "${MOST:-240}" "$me" one "$2" >"$L/$2.log" 2>&1; how=$?; t=$(($(date +%s) - t))
  if [ $how = 0 ]; then touch "$L/$2.good"; echo "good  $2 ${t}s"; else echo "BAD   $2 ${t}s, exit $how"; tail -"${LINES_SAID:-12}" "$L/$2.log" | sed 's/^/      /'; fi
  exit 0
fi
mkdir -p "$L"
tests/build.sh >/dev/null && [ -x "build/mac/chat$S" ] || { echo "it doesn't build"; exit 1; }
[ $# = 0 ] && set -- order-talk order-session talk core settings letters long pages robot-0 robot-1 robot-2 play-1 play-2 play-3 rows session engine bubble media check actions ui kit write host notify emoji chats format search shots once fields \
  photo-hands photo-moving photo-bombs photo-kept photo-ways photo-places photo-sixty photo-comes photo-asks photo-strangers
case " $* " in *" photo-"*) "$me" one photo-build >"$L/photo-build.log" 2>&1 || { tail -5 "$L/photo-build.log"; exit 1; };; esac
rm -f "$L"/*.good
from=$(date +%s)
case " $* " in *" letters "*) "$me" timed letters;; esac        # it says how long things may take, and so has the Mac to itself
printf '%s\n' "$@" | grep -vx letters | xargs -P "${SIDE:-8}" -n 1 "$me" timed
n=$(ls "$L"/*.good 2>/dev/null | wc -l | tr -d ' ')           # only what said so itself
echo "$#: $n good, $(($# - n)) not, in $(($(date +%s) - from)) s"
[ "$n" = $# ]
