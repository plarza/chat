#!/bin/sh
# The whole site in DIR, for any server of files: web/site.sh DIR, after web/make.sh. All the page needs is in a folder named by what is in it, which browsers may
# keep for good. Any address leads to index.html.
set -eu; export LC_ALL=C
cd "$(dirname "$0")/.."; out=$1; web/build.sh page >/dev/null
P=web/build/page; rm -rf "$out"; mkdir -p "$out"
name=c-$(cat $P/* | sha256sum | cut -c1-12); to=$out/_app/immutable/$name; mkdir -p "$to"; cp $P/* "$to/"; rm "$to/index.html"
cp static/* "$out/"
# Element Call, in a frame on our own address (web/call.ts), without its source maps.
mkdir -p "$out/element-call"; (cd node_modules/@element-hq/element-call-embedded/dist && find . -type f ! -name '*.map' | tar cf - -T -) | tar xf - -C "$out/element-call"
# Signing in comes back in a window of its own: it tells the page that opened it, and goes.
back="<script>if(location.pathname==='/oauth/callback'){new BroadcastChannel('chat-oauth').postMessage({url:location.href});setTimeout(close,64)}</script>"
sed "s|<meta charset=utf-8>|<meta charset=utf-8><base href=/_app/immutable/$name/>$back|; s|<title>aza</title>|<title>Chat</title><link rel=icon href=/favicon.svg><link rel=apple-touch-icon href=/apple-touch-icon.png>|; s|<script type=module src=web.js></script>|<script type=module>location.pathname==='/oauth/callback'\|\|import('/_app/immutable/$name/web.js')</script>|" $P/index.html > "$out/index.html"
echo "$to"
