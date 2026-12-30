#!/bin/bash
# snapshot.sh: today's C app, uncommitted changes too, copied beside the Swift one with an id, a group and a keychain service of its own, to be built by build.sh. Nothing in the tree is written to but ios/build/cmp, which git ignores.
set -eu
cd "$(dirname "$0")/../.."; N=$PWD/ios/build/cmp/new
mkdir -p "$N/ios/build" "$N/sdk/include" "$N/.deps/ui/engine" "$N/.deps/protocol/c/base"
rsync -a docs static "$N/"
rsync -a --delete --exclude build --exclude '*.xcodeproj' --exclude tests ios/ "$N/ios/"
rsync -a --delete --exclude '*.a' sdk/include/ "$N/sdk/include/"
rsync -a --delete --exclude .git --exclude node_modules --exclude .build .deps/ui/engine/ "$N/.deps/ui/engine/"
rsync -a --delete .deps/protocol/c/base/ "$N/.deps/protocol/c/base/"
rsync -a --delete ios/build/ChatEngine.xcframework ios/build/SvtAv1Enc.xcframework "$N/ios/build/"
cd "$N/ios"
sed -i '' -e 's/network\.aza\.chat\([^a-z]\)/network.aza.chatnew\1/g' -e 's/network-aza-chat\([^a-z]\)/network-aza-chatnew\1/g' project.yml host/inbox.m host/keychain.m [Nn]otifications/Info.plist
sed -i '' -e 's/CFBundleDisplayName: Chat/CFBundleDisplayName: New/' project.yml
grep -rn 'network\.aza\.chat[^a-zn]' --include=*.m --include=*.yml project.yml host share notifications && { echo "an id was left"; exit 1; }
(cd ../../../../..; git rev-parse --short HEAD; git diff HEAD --stat -- ios/core ios/ui ios/host sdk/src | tail -1; cd .deps/ui; git rev-parse --short HEAD; git diff HEAD --stat -- engine | tail -1) > ../REV
cat ../REV
