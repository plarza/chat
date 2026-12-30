#!/bin/bash
# sizes.sh APP…: a phone's .app in parts, in bytes of the files; and as the App Store thins it, the pictures only for a phone's three-times screen
for A; do echo "$A"; (cd "$A"; t=0
  while read -r z f; do t=$((t+z)); case $f in ./Frameworks/*) k="engine (Rust)";; ./PlugIns/*) k=extensions;; ./Chat) k="the app's own code";; ./Assets.car|*.png) k="icons and pictures";; *.ttf) k=font;; *.metallib) k=shaders;; ./_CodeSignature/*) k=signature;; *) k=other;; esac; echo "$z $k"; done < <(find . -type f -print0 | xargs -0 stat -f '%z %N') | awk '{z=$1;$1="";s[$0]+=z;t+=z} END{for(k in s) printf "  %8.2f MB %s\n", s[k]/1048576, k; printf "  %8.2f MB in all\n", t/1048576}' | sort -rn); done
