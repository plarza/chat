#!/bin/sh
# The site into $OUT, in a folder that is kept between releases: the compiler is there already (ui's engine/ftlc), and only what changed is compressed. homelab's mac/release/release.py runs it, in the
# flake's devShells.release; `nix build` makes the same from nothing, for a pin.
set -eu
cd "$(dirname "$0")/.."
export FTLC_KEPT="$PWD/web/build/ftlc"; mkdir -p web/build
bun install --frozen-lockfile >/dev/null & ./deps.sh; wait $!
web/make.sh >/dev/null
web/site.sh build >/dev/null
bun scripts/precompress.mjs build
rm -rf "$OUT"; cp -r build "$OUT"
