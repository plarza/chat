#!/bin/sh
# Puts the page together in web/build/NAME from web/build/NAME.wasm.
set -e; export LC_ALL=C
cd "$(dirname "$0")/.."; E=.deps/std/engine; K=$1 P=web/build/$1; rm -rf "$P"; mkdir -p "$P"
cp "web/build/$K.wasm" "$P/app.wasm"; cp $E/hosts/web.js $E/hosts/letters.js $E/hosts/index.html $E/assets/SF.ttf "$P/"
cat $E/shaders/common.wgsl $E/shaders/photos_few.wgsl $E/shaders/ui.wgsl > "$P/ui.wgsl"; cat $E/shaders/common.wgsl $E/shaders/scene.wgsl > "$P/scene.wgsl"
cp ios/Chat/Resources/Pictures/*.png "$P/"
bun web/bundle.ts "$P" "$K"
if [ "$K" = fake ]; then
  mkdir -p "$P/files/ios/tests" "$P/files/web/lib/demo/img"; cp ios/tests/world.json "$P/files/ios/tests/"; cp web/lib/demo/img/*.png "$P/files/web/lib/demo/img/"
  (cd "$P/files" && find . -type f | sed 's|^\./||' | jq -R . | jq -s . > ../files.json)
fi
echo "$P"
