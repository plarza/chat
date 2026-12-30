#!/bin/sh
# Puts the page together in web/build/page from web/build/app.wasm.
set -e
cd "$(dirname "$0")/.."; E=.deps/ui/engine; P=web/build/page; mkdir -p $P/files/ios/tests $P/files/src/lib/demo/img
cp web/build/app.wasm web/host.js $E/hosts/web.js $E/hosts/letters.js $E/hosts/index.html $E/assets/SF.ttf $P/; cp ios/tests/world.json $P/files/ios/tests/; cp src/lib/demo/img/*.png $P/files/src/lib/demo/img/
cat $E/shaders/common.wgsl $E/shaders/photos_few.wgsl $E/shaders/ui.wgsl > $P/ui.wgsl; cat $E/shaders/common.wgsl $E/shaders/scene.wgsl > $P/scene.wgsl
(cd $P/files && find . -type f | sed 's|^\./||' | jq -R . | jq -s . > ../files.json); echo "$P"
