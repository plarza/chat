#!/bin/sh
# What it costs Swift to read a chat: version 2's JSON against today's rows, the same messages.
# Needs sdk/.old (version 2's engine: `git archive 3fd3927 sdk | tar -x -C sdk/.old`).
set -eu
cd "$(dirname "$0")"
root=../..; out=$PWD/data; bench=Sources/Bench
mkdir -p data $bench/made
if [ ! -f data/one.swift ] || [ ! -f data/one.json ]; then
  (cd $root/sdk && CHAT_PAYLOADS=$out cargo test --release --lib perf::payloads -- --ignored)
  (cd $root/sdk/.old/sdk && CHAT_PAYLOADS=$out CARGO_TARGET_DIR=../../target/old cargo test --release --lib perf::payloads -- --ignored)
fi
git show 3fd3927:ios/Chat/Matrix/Wire.swift > $bench/made/Wire.swift
sed '/^\/\/\/ The list observes only/,$d' $root/ios/Chat/Matrix/Mailbox.swift > $bench/made/Rooms.swift
sed '/^nonisolated extension EngineClient/,$d; /^\/\/\/ A change to the chat list/,/^nonisolated struct RoomMember/d' $root/ios/Chat/Matrix/Lists.swift |
  sed '/^    var id: String { userId }/,/^}/d' > $bench/made/Lists.swift
swift build -c release
.build/release/Bench data
