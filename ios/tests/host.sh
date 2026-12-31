#!/bin/sh
# What of the host can be tried without a phone, under address,undefined: tests/host.sh
set -eu
cd "$(dirname "$0")/.."
B=../.deps/protocol/c/base; O=build/mac/host; mkdir -p "$O"
C="clang -std=gnu23 -Wall -Wextra -Wno-unused-parameter -g -fsanitize=address,undefined -Icore -Ihost -I../core/include -I$B -I../.deps/ui/engine/src"
$C -DTEST_OPENS host/opens.c -o "$O/opens" & e=$!
$C -DTEST_QR_READ host/qr_read.c -o "$O/qr" & a=$!
$C -DTEST_WORDS notifications/words.c $B/base.c $B/json.c -o "$O/words" & b=$!
$C -fobjc-arc -DTEST_KEEP core/keep.m $B/base.c $B/json.c -framework Foundation -o "$O/keep" & c=$!
$C -fobjc-arc -DTEST_INBOX tests/inbox_test.m host/inbox.m host/qr_read.c -framework Foundation -framework CoreImage -framework CoreGraphics -o "$O/inbox" & d=$!
for j in $a $b $c $d $e; do wait $j; done
"$O/opens"; "$O/qr"; "$O/words"; "$O/keep"; "$O/inbox"
