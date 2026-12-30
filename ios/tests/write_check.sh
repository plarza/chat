#!/bin/sh
# Writing, through the whole app on the made-up account (tests/build.sh first): what went wrong once and no picture shows.
cd "$(dirname "$0")/../.."
R='!paradoxes:example.org'; bad=0
does() { ios/build/mac/chat run "${TMPDIR:-/tmp}/write_check" "go $R; keys 336; tap Message paradoxes; wait .1; did; $1; wait .2; did" 2>&1; }
is() { case "$2" in *"$3"*) ;; *) echo "wrong: $1"; bad=1;; esac; }
isnt() { case "$2" in *"$3"*) echo "wrong: $1"; bad=1;; esac; }
A=$(does 'type first; tap Send; type second; tap Send') &&
is "a message goes" "$A" '"body":"first"'
is "the keyboard stays after one was sent, and the next is written at once" "$A" '"body":"second"'
A=$(does 'hold You: Fine .8; tap Edit; rest; type corrected; tap Save; type and on; tap Send')
is "what is corrected can be written in at once" "$A" 'corrected'
is "and after it a new one" "$A" '"body":"and on"'
A=$(does 'type hello @mi; tap mira; tap Send')
is "a name that was picked says who is meant" "$A" '@mira:example.org'
is "in the mentions too" "$A" '"userIds":["@mira:example.org"]'
A=$(does 'type half; back; go !reading:example.org; list; go !paradoxes:example.org; tap Message paradoxes; list')
isnt "what is half written stays in its chat" "${A%%paradoxes, encrypted*}" 'nothing here is called'
A=$(does 'type half; go !reading:example.org; go !paradoxes:example.org; tap Send')
is "and is there when one comes back" "$A" '"body":"half"'
A=$(does 'fail setRoomName No; info !paradoxes:example.org; tap paradoxes; tap Name; type Another; tap Save; rest; tap Another')
is "a chat's name is asked for" "$A" 'setRoomName'
[ $bad = 0 ] && echo "all right"; exit $bad
