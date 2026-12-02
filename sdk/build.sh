#!/usr/bin/env bash
# Builds matrix-rust-sdk's FFI bindings (bindings/matrix-sdk-ffi) for the browser:
# wasm32-unknown-unknown, features js + indexeddb, through uniffi-bindgen-react-native's
# `web` flavour. Output lands in src/lib/sdk/generated (gitignored).
#
# Resumable: checkouts are kept in sdk/.build and cargo's target dir is reused,
# so a re-run only rebuilds what changed. Pass --clean to start over.
set -euo pipefail

SDK_REF="matrix-sdk-ffi-0.20.0"   # latest stable matrix-rust-sdk release
UBRN_REF="0.31.0-8"               # latest uniffi-bindgen-react-native release

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="$ROOT/sdk/.build"
SDK="$WORK/matrix-rust-sdk"
UBRN="$WORK/ubrn"
OUT="$ROOT/src/lib/sdk/generated"
WASM_BINDGEN_ROOT="$WORK/wasm-bindgen"

log() { printf '\n==> %s\n' "$*"; }

[[ "${1:-}" == "--clean" ]] && rm -rf "$WORK" "$OUT"
mkdir -p "$WORK"

# ---------------------------------------------------------------------------
# 1. uniffi-bindgen-react-native, ported to uniffi 0.32.
#    The SDK moved to uniffi 0.32 (and ruma 0.17 needs it), but ubrn's releases still
#    pin uniffi 0.31. The patch is upstream PR #468 merged onto the release tag.
# ---------------------------------------------------------------------------
if [[ ! -d "$UBRN/.git" ]]; then
  log "Cloning uniffi-bindgen-react-native $UBRN_REF"
  git clone --quiet --depth 1 --branch "$UBRN_REF" https://github.com/jhugman/uniffi-bindgen-react-native.git "$UBRN"
fi
if git -C "$UBRN" diff --quiet HEAD; then
  log "Applying the uniffi 0.32 port to ubrn"
  git -C "$UBRN" apply "$ROOT/sdk/patches/ubrn-uniffi-0.32.patch"
fi
log "Building the ubrn CLI"
cargo build --quiet --release --manifest-path "$UBRN/crates/ubrn_cli/Cargo.toml"
UBRN_BIN="$UBRN/target/release/uniffi-bindgen-react-native"

if [[ ! -f "$UBRN/typescript/dist/esm/index.js" ]]; then
  log "Building @ubjs/core (the TypeScript runtime the bindings import)"
  (cd "$UBRN/typescript" && npm install --silent --no-audit --no-fund && npm run --silent build)
fi

# ---------------------------------------------------------------------------
# 2. matrix-rust-sdk at the release tag, with the workarounds that wasm32 needs
#    (from element-hq/aurora's build-wasm-bindings.sh, re-checked against this tag).
# ---------------------------------------------------------------------------
if [[ ! -d "$SDK/.git" ]]; then
  log "Cloning matrix-rust-sdk $SDK_REF"
  git clone --quiet --depth 1 --branch "$SDK_REF" https://github.com/matrix-org/matrix-rust-sdk.git "$SDK"
fi
log "Resetting the SDK checkout"
git -C "$SDK" reset --quiet --hard HEAD
git -C "$SDK" clean --quiet -fd -e bindings/wasm -e target

# Our own SDK changes (e.g. QR code device verification in the FFI).
for p in "$ROOT"/sdk/patches/sdk-*.patch; do
  [[ -e "$p" ]] || continue
  log "Applying $(basename "$p")"
  git -C "$SDK" apply "$p"
done

log "Applying wasm32 workarounds"
# matrix-sdk-ffi enables matrix-sdk/experimental-search unconditionally. That pulls in
# tantivy (rustix, errno), which can't build for wasm32-unknown-unknown. The ffi's own
# experimental-search feature still gates it, and it stays off here.
sed -i.bak -E '/^matrix-sdk = /,/^\] \}/{/^    "experimental-search",?$/d;}' "$SDK/bindings/matrix-sdk-ffi/Cargo.toml"
# tracing-appender 0.2.5 depends on `symlink`, which doesn't build for wasm32. The ffi
# only uses rolling::Rotation, which 0.2.4 has.
sed -i.bak -E 's/^tracing-appender = \{ version = "[^"]+"/tracing-appender = { version = "=0.2.4"/' "$SDK/Cargo.toml"
# The generated wasm crate depends on uniffi-runtime-javascript from crates.io, which
# links uniffi 0.31. Point it at the ported crate.
cat >> "$SDK/Cargo.toml" <<EOF

[patch.crates-io.uniffi-runtime-javascript]
path = "$UBRN/crates/uniffi-runtime-javascript"
EOF

# ---------------------------------------------------------------------------
# 3. wasm-bindgen-cli must match the wasm-bindgen crate in the SDK's lockfile.
# ---------------------------------------------------------------------------
WB_VERSION="$(awk '/^name = "wasm-bindgen"$/{getline; gsub(/version = |"/,""); print; exit}' "$SDK/Cargo.lock")"
if [[ ! -x "$WASM_BINDGEN_ROOT/bin/wasm-bindgen" ]] || [[ "$("$WASM_BINDGEN_ROOT/bin/wasm-bindgen" --version | awk '{print $2}')" != "$WB_VERSION" ]]; then
  log "Installing wasm-bindgen-cli $WB_VERSION"
  cargo install --quiet --locked --root "$WASM_BINDGEN_ROOT" wasm-bindgen-cli --version "$WB_VERSION"
fi
export PATH="$WASM_BINDGEN_ROOT/bin:$PATH"
export UBRN_WASM_BINDGEN="$WASM_BINDGEN_ROOT/bin/wasm-bindgen"

# ---------------------------------------------------------------------------
# 4. Generate and build. The generated crate (bindings/wasm) is a workspace member, so it
#    shares the SDK's lockfile and [patch]es. It doesn't exist on the first pass, so the
#    workspace can't list it yet: build once without it to generate it, then again with it.
# ---------------------------------------------------------------------------
cd "$ROOT"
if [[ ! -f "$SDK/bindings/wasm/Cargo.toml" ]]; then
  log "First pass: generating the wasm crate"
  sed -i.bak '/bindings\/wasm/d' "$SDK/Cargo.toml"
  "$UBRN_BIN" build web --config sdk/ubrn.config.yaml --release || echo "    (the first pass is expected to fail after generating the crate)"
fi
log "Adding bindings/wasm to the workspace"
grep -q '"bindings/wasm"' "$SDK/Cargo.toml" || sed -i.bak '/"xtask",/a\
    "bindings/wasm",
' "$SDK/Cargo.toml"

# Size over speed: the SDK's workspace leaves the release profile at cargo's defaults (opt-level
# 3, no LTO, 16 codegen units), the largest binary there is, and every visitor downloads it
# before the app can start. Whole-program LTO with one codegen unit and size optimisation
# shrinks it a lot; the final link is single-threaded and slow, which is the trade.
export CARGO_PROFILE_RELEASE_OPT_LEVEL=s
export CARGO_PROFILE_RELEASE_LTO=fat
export CARGO_PROFILE_RELEASE_CODEGEN_UNITS=1

log "Building matrix-sdk-ffi for wasm32 (release)"
"$UBRN_BIN" build web --config sdk/ubrn.config.yaml --release

# ---------------------------------------------------------------------------
# 5. Post-process.
# ---------------------------------------------------------------------------
ENTRY="$ROOT/src/lib/sdk/index.web.ts"
log "Fixing the entrypoint's wasm import for Vite"
sed -i.bak -E "s/index_bg\.wasm(['\"])/index_bg.wasm?url\1/" "$ENTRY" && rm -f "$ENTRY.bak"

log "Vendoring @ubjs/core"
rm -rf "$OUT/ubjs-core" && cp -R "$UBRN/typescript/dist/esm" "$OUT/ubjs-core"

WASM="$OUT/wasm-bindgen/index_bg.wasm"
if command -v wasm-opt >/dev/null; then
  log "Optimizing $(du -h "$WASM" | cut -f1) of wasm with wasm-opt -Os"
  wasm-opt -Os --enable-bulk-memory --enable-nontrapping-float-to-int --enable-sign-ext --enable-mutable-globals --enable-reference-types "$WASM" -o "$WASM.tmp"
  mv "$WASM.tmp" "$WASM"
else
  echo "    wasm-opt not found (mise use -g conda:binaryen); skipping"
fi

log "Done: $(du -h "$WASM" | cut -f1) wasm, bindings in src/lib/sdk/generated"
