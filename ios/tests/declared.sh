#!/bin/sh
# Whatever sdk/include/chat_engine.h declares is there: in the made-up account (tests/fake.c, compiled as OBJECT) and in the engine's library, if it was built here.
# tests/declared.sh OBJECT; tests/build.sh runs it. Says what is missing, and where.
cd "$(dirname "$0")/.."
wants=$(sed 's://.*$::' ../sdk/include/chat_engine.h | tr '\n' ' ' | grep -oE '\bchat_[a-z_]+\(' | tr -d '(' | sort -u)
missing=0
look() {                                                      # a file, and what to say of it
  [ -f "$1" ] || return 0
  has=$(nm -gU "$1" | awk '{print $3}' | sed 's/^_//' | sort -u)
  for f in $wants; do
    echo "$has" | grep -qx "$f" || { echo "chat_engine.h declares $f, which isn't in $2"; missing=1; }
  done
}
look "$1" tests/fake.c
look build/mac/libchat_engine.dylib "the engine's library (cd sdk && cargo xtask apple --only mac)"
exit $missing
