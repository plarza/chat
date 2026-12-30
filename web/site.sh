#!/bin/sh
# Lays the C app into a built site: web/site.sh DIR, after web/make.sh. It is at /new.html, and all it needs in a folder named by what is in it, which the server lets browsers keep.
set -e
cd "$(dirname "$0")/.."; out=$1; web/build.sh page >/dev/null
P=web/build/page; rm -rf $P/files $P/files.json
name=c-$(cat $P/* | sha256sum | cut -c1-12); to=$out/_app/immutable/$name; mkdir -p "$to"; cp $P/* "$to/"; rm "$to/index.html"
sed "s|<meta charset=utf-8>|<meta charset=utf-8><base href=/_app/immutable/$name/>|; s|<title>aza</title>|<title>Chat</title><link rel=icon href=/favicon.svg>|" $P/index.html > "$out/new.html"
echo "$to"
