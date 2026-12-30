#!/bin/bash
# build.sh old|new sim|phone: one of the two copies in ios/build/cmp, in Release. Through ios/tests/build.sh with, not while anything is measured.
set -u; R=$(cd "$(dirname "$0")/../../ios/build/cmp" && pwd); cd "$R/$1/ios"; xcodegen generate --quiet
[ "$2" = sim ] && D="generic/platform=iOS Simulator" || D="generic/platform=iOS"
S=; [ "$2" = phone ] && S="CODE_SIGNING_ALLOWED=NO"
nice xcodebuild -jobs 4 -project Chat.xcodeproj -scheme Chat -configuration Release -destination "$D" ARCHS=arm64 $S -derivedDataPath "$R/$1/dd" build > "$R/$1-$2.log" 2>&1
echo "$1 $2: $(grep -E 'BUILD (S|F)' "$R/$1-$2.log")"; grep "error:" "$R/$1-$2.log" | sort -u | head -5 | cut -c1-220
