#!/bin/sh
# The engine as the iPhone has it: ios/build/ChatEngine.xcframework, one dynamic framework for the app and its notification extension, on a phone and in the
# simulator; and ios/build/mac/libchat_engine.dylib for the tests. sdk/include/chat_engine.h is all there is to import. core/apple.sh [phone|sim|mac]…
set -eu
cd "$(dirname "$0")"; ../deps.sh; P=../.deps/protocol/c CIPHER=../.deps/sqlcipher/sqlcipher ZSTD=../.deps/zstd/zstd/lib IOS="$PWD/../ios/build" HEADER=../sdk/include/chat_engine.h
export CIPHER ZSTD; . ./outer.sh
ID=network.aza.chat.engine OS=27.0
slice() { # name, SDK, target
  O=build/apple/$1; export O; mkdir -p "$O"
  export AS="-target $3 -isysroot $(xcrun --sdk "$2" --show-sdk-path) -flto=thin -ffile-prefix-map=$HOME=~"
  export FLAGS="-std=gnu23 -O2 -g -Wall -Wextra -Wno-missing-field-initializers -I$CIPHER -I$ZSTD"
  [ "$O/outer/libouter.a" -nt ../.deps/sqlcipher/.rev ] && [ "$O/outer/libouter.a" -nt ../.deps/zstd/.rev ] && [ "$O/outer/libouter.a" -nt outer.sh ] || outer_built "$O/outer" "$AS"
  newest=$(ls -t *.h *.inc apple.sh "$P"/*/*.h "$P"/base/*.inc | head -1); export newest
  ours | xargs -P 8 -n 1 sh -c 'o=$O/$(echo "$1" | sed "s|.*/protocol/c/||; s|/|-|g").o; [ "$o" -nt "$1" ] && [ "$o" -nt "$newest" ] || xcrun clang $AS $FLAGS -c "$1" -o "$o"' _
  name="@rpath/ChatEngine.framework/ChatEngine"; [ "$1" != mac ] || name=@rpath/libchat_engine.dylib
  xcrun clang $AS -O2 -dynamiclib -install_name "$name" -Wl,-exported_symbol,'_chat_*' -Wl,-dead_strip -Wl,-object_path_lto,"$O/lto.o" \
    $(ours | sed "s|.*/protocol/c/||; s|/|-|g; s|.*|$O/&.o|") "$O/outer/libouter.a" -licucore -lz -framework Foundation -framework Network -framework Security -o "$O/ChatEngine"
  # Whatever the header declares is in it.
  nm -gU "$O/ChatEngine" | sed 's/.* _//' | sort > "$O/has"
  sed 's|//.*||' $HEADER | grep -o 'chat_[a-z_]*(' | tr -d '(' | sort -u | comm -23 - "$O/has" > "$O/lacks"
  [ ! -s "$O/lacks" ] || { echo "$HEADER declares what core/capi.c hasn't got:" $(cat "$O/lacks") >&2; exit 1; }
  if [ "$1" = mac ]; then                                      # not stripped: whoever tests wants to read where it stood
    codesign --force --sign - --identifier $ID "$O/ChatEngine" 2>/dev/null; mkdir -p "$IOS/mac"; cp -c "$O/ChatEngine" "$IOS/mac/libchat_engine.new"; mv "$IOS/mac/libchat_engine.new" "$IOS/mac/libchat_engine.dylib"
    return
  fi
  F=$O/ChatEngine.framework; rm -rf "$F" "$F.dSYM"; mkdir -p "$F/Headers" "$F/Modules"
  dsymutil "$O/ChatEngine" -o "$F.dSYM" 2>/dev/null           # the functions' names, for reports of crashes
  cp "$O/ChatEngine" "$F/"; strip -x -S -D "$F/ChatEngine" 2>/dev/null; cp $HEADER "$F/Headers/"
  printf 'framework module ChatEngine {\n  header "chat_engine.h"\n  export *\n}\n' > "$F/Modules/module.modulemap"
  platform=iPhoneOS; [ "$1" = phone ] || platform=iPhoneSimulator
  plutil -create xml1 "$F/Info.plist"
  for pair in CFBundleIdentifier=$ID CFBundleName=ChatEngine CFBundleExecutable=ChatEngine CFBundlePackageType=FMWK CFBundleShortVersionString=1.0 CFBundleVersion=1 MinimumOSVersion=$OS; do
    plutil -insert "${pair%%=*}" -string "${pair#*=}" "$F/Info.plist"; done
  plutil -insert CFBundleSupportedPlatforms -json "[\"$platform\"]" "$F/Info.plist"
  codesign --force --sign - --identifier $ID "$F" 2>/dev/null  # the app's build signs it once more
  echo "$1: $(($(stat -f %z "$F/ChatEngine") / 1024)) KB"
}
[ $# -gt 0 ] || set -- phone sim mac
for s in "$@"; do case $s in
  phone) slice phone iphoneos arm64-apple-ios$OS;; sim) slice sim iphonesimulator arm64-apple-ios$OS-simulator;; mac) slice mac macosx arm64-apple-macos$OS;;
  *) echo "usage: core/apple.sh [phone|sim|mac]…" >&2; exit 2;; esac; done
[ "$*" != mac ] || exit 0
set --; for s in phone sim; do f=$PWD/build/apple/$s/ChatEngine.framework; [ ! -d "$f" ] || set -- "$@" -framework "$f" -debug-symbols "$f.dSYM"; done   # one built alone joins the other
new=$IOS/ChatEngine.new.xcframework; rm -rf "$new"; mkdir -p "$IOS"
xcodebuild -create-xcframework "$@" -output "$new" >/dev/null
rm -rf "$IOS/ChatEngine.xcframework"; mv "$new" "$IOS/ChatEngine.xcframework"
