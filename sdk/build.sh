#!/usr/bin/env bash
# Builds the engine (this crate) for the browser: wasm32, then wasm-bindgen's JS glue, then
# wasm-opt. Output: src/lib/engine/ (committed, so building the site needs no Rust).
#
#   bash sdk/build.sh            release (what ships)
#   bash sdk/build.sh --dev      a quicker build, for working on the engine
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/src/lib/engine"
cd "$ROOT/sdk"

PROFILE=release
[[ "${1:-}" == "--dev" ]] && PROFILE=dev
DIR=$([[ $PROFILE == dev ]] && echo debug || echo release)

# wasm-bindgen's CLI must match the crate in Cargo.lock.
WB="$(awk '/^name = "wasm-bindgen"$/{getline; gsub(/version = |"/,""); print; exit}' Cargo.lock)"
if [[ "$(wasm-bindgen --version 2>/dev/null | awk '{print $2}')" != "$WB" ]]; then
  echo "==> Installing wasm-bindgen-cli $WB"
  cargo install --quiet --locked wasm-bindgen-cli --version "$WB"
fi

echo "==> cargo build ($PROFILE)"
cargo build --profile "$PROFILE" --target wasm32-unknown-unknown

rm -rf "$OUT" && mkdir -p "$OUT"
echo "==> wasm-bindgen"
wasm-bindgen --target web --remove-name-section --remove-producers-section --out-dir "$OUT" --out-name engine \
  "target/wasm32-unknown-unknown/$DIR/chat_sdk.wasm"

if [[ $PROFILE == release ]] && command -v wasm-opt >/dev/null; then
  echo "==> wasm-opt"
  wasm-opt -O3 --enable-simd --enable-bulk-memory --enable-nontrapping-float-to-int --enable-sign-ext \
    --enable-mutable-globals --enable-reference-types --enable-multivalue \
    "$OUT/engine_bg.wasm" -o "$OUT/engine_bg.wasm.tmp"
  mv "$OUT/engine_bg.wasm.tmp" "$OUT/engine_bg.wasm"
fi
# Generated code: not type-checked as the app's own.
find "$OUT" -name '*.js' -exec sed -i.bak '1s|^|// @ts-nocheck\n|' {} \; -exec rm -f {}.bak \;
# Vite: the wasm as a URL to fetch, not inlined.
sed -i.bak -E "s#new URL\('engine_bg\.wasm', import\.meta\.url\)#new URL('./engine_bg.wasm', import.meta.url)#" "$OUT/engine.js" && rm -f "$OUT/engine.js.bak"
bun -e "const z=require('node:zlib'),b=require('node:fs').readFileSync('$OUT/engine_bg.wasm');console.log('==> '+(b.length/1048576).toFixed(1)+' MB of wasm, '+(z.brotliCompressSync(b,{params:{[z.constants.BROTLI_PARAM_QUALITY]:11}}).length/1048576).toFixed(2)+' MB brotli')"
