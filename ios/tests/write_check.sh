#!/bin/sh
# Writing, through the whole app on the made-up account (tests/build.sh first): what went wrong once and no picture shows.
cd "$(dirname "$0")/../.."
R='!paradoxes:example.org'; bad=0
does() { ios/build/mac/chat run "${TMPDIR:-/tmp}/write_check" "go $R; keys 336; tap Message paradoxes; wait .1; did; $1; wait .2; did" 2>&1; }
is() { case "$2" in *"$3"*) ;; *) echo "wrong: $1"; bad=1;; esac; }
isnt() { case "$2" in *"$3"*) echo "wrong: $1"; bad=1;; esac; }
ios/build/mac/chat > /dev/null 2>&1 || { echo "ios/build/mac/chat doesn't start: something in it isn't written yet"; exit 2; }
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
P=$PWD/src/lib/demo/img/mandelbrot.png                        # 1200 × 800
A=$(does "gives $P; info !paradoxes:example.org; tap paradoxes; tap Change picture; asked m.room.avatar")
is "a chat's picture says how large it is" "$A" '"info":{"w":800,"h":533,"mimetype":"image/avif","size":'
isnt "and how many bytes" "$A" '"size":0'
T='keys 0; wait .5; tap 4 replies; rest; tap Reply in thread; hold so you might .8; tap Reply; rest'
A=$(does "$T; tap Replying to; wait .5; type about that; tap Send")
isnt "in a thread the message that is answered can be touched" "$A" 'nothing here is called'
is "and one is still in the thread" "$A" '"threadRoot":"'
[ $bad = 0 ] && echo "all right"; exit $bad
