#!/bin/sh
# A storm of core/ with the order of threads as part of its seed (order.h): tests/build.sh with tests/order.sh talk|session FROM TO [sim|pause] [UPDATES]
# SAN=address,undefined or thread: under that; thread wants pause. SIDE=2: so many side by side, else four. Prints the seeds that failed, and what they said; the same seed says it again.
set -eu
cd "$(dirname "$0")/.."
which=$1 from=$2 to=$3 how=${4:-sim} updates=${5:-400}
B=../.deps/protocol/c/base E=../.deps/ui/engine
S=${SAN:+-$(echo "$SAN" | tr , -)}; O=build/mac/order-$which$S; mkdir -p "$O"
case $which in
  talk) D=TEST_TALK; files="tests/talk_core_test.c"; for f in items talk pages lines send draft links engine rows format; do files="$files core/$f.c"; done;;
  session) D=TEST_SESSION; files="tests/session_test.c core/session.c core/rooms.c core/people.c core/engine.c core/rows.c";;
esac
for f in base json snap task unicode; do files="$files $B/$f.c"; done
F="-std=gnu23 -g -O1 -Wall -Wextra -Wno-unused-parameter -D$D -Icore -Iui -Ihost -I../core/include -I$B -I$E/src -I$E/hosts ${SAN:+-fsanitize=$SAN -fno-omit-frame-pointer}"
all= new=
for f in $files tests/order.c; do
  o="$O/$(basename "$f").o"; all="$all $o"
  if [ ! -f "$o" ] || [ -n "$(find "$f" tests/order.h core/*.h $B/*.h ../core/include/*.h -newer "$o" -print -quit)" ]; then
    new=1; case $f in tests/order.c) clang $F -c "$f" -o "$o";; *) clang $F -include tests/order.h -c "$f" -o "$o";; esac
  fi
done
[ -x "$O/run" ] && [ -z "$new" ] || clang ${SAN:+-fsanitize=$SAN} $all -framework CoreFoundation -licucore -o "$O/run"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
bad=0
one() {                                                       # each in a folder of its own
  d=$T/$1; mkdir -p "$d"
  if [ $which = talk ]; then set -- "$1" "$updates" model "$1"; else set -- "$1" storm "$1"; fi
  s=$1; shift
  if ORDER=$how:$s TALK_TMP=$d TMPDIR=$d "$O/run" "$@" >"$d/out" 2>&1; then rm -rf "$d"; else echo "seed $s: $(grep -v '^storm' "$d/out" | tail -${LINES_SAID:-6})"; return 1; fi
}
i=$from
side=${SIDE:-4}                                               # so many side by side
while [ "$i" -le "$to" ]; do
  ps=; k=0; while [ $k -lt "$side" ]; do [ $((i + k)) -le "$to" ] && { one $((i + k)) & ps="$ps $!"; }; k=$((k + 1)); done
  for p in $ps; do wait "$p" || bad=$((bad + 1)); done
  i=$((i + side))
done
echo "$which, $how$S: $((to - from + 1)) seeds, $bad failed"
[ $bad = 0 ]
