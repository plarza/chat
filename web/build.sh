#!/bin/sh
# Puts the page together in web/build/NAME from web/build/NAME.wasm.
set -e
cd "$(dirname "$0")/.."; E=.deps/ui/engine; K=$1 P=web/build/$1; mkdir -p "$P"
cp "web/build/$K.wasm" "$P/app.wasm"; cp $E/hosts/web.js $E/hosts/letters.js $E/hosts/index.html $E/assets/SF.ttf "$P/"
cat $E/shaders/common.wgsl $E/shaders/photos_few.wgsl $E/shaders/ui.wgsl > "$P/ui.wgsl"; cat $E/shaders/common.wgsl $E/shaders/scene.wgsl > "$P/scene.wgsl"
cp ios/Chat/Resources/Pictures/*.png "$P/"
bun web/bundle.ts "$P" "$K"
if [ "$K" = fake ]; then
  mkdir -p "$P/files/ios/tests" "$P/files/src/lib/demo/img"; cp ios/tests/world.json "$P/files/ios/tests/"; cp src/lib/demo/img/*.png "$P/files/src/lib/demo/img/"
  (cd "$P/files" && find . -type f | sed 's|^\./||' | jq -R . | jq -s . > ../files.json)
fi
echo "$P"
