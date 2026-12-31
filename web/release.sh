#!/bin/sh
# The site into $OUT, in a folder that is kept between releases: only what changed is compiled and compressed. homelab's mac/release/release.py runs it, in the
# flake's devShells.release; `nix build` makes the same from nothing, for a pin.
set -eu
cd "$(dirname "$0")/.."
export ZIG_LOCAL_CACHE_DIR="$PWD/web/build/zig" ZIG_GLOBAL_CACHE_DIR="$PWD/web/build/zig"
mkdir -p web/build
# What zig keeps only grows: begun anew once it is large.
[ "$(du -sm web/build/zig 2>/dev/null | cut -f1)" -lt 4096 ] 2>/dev/null || rm -rf web/build/zig
bun install --frozen-lockfile >/dev/null & ./deps.sh; wait $!
web/make.sh >/dev/null
web/site.sh build >/dev/null
bun scripts/precompress.mjs build
rm -rf "$OUT"; cp -r build "$OUT"
