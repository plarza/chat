#!/usr/bin/env bash
# Builds SVT-AV1's encoder as WebAssembly for the web app, as static/svtav1/svtav1.{js,wasm}:
# browsers' own AV1 encoders work at 8 bits, at which a dark, smooth gradient breaks into blocks,
# so videos are made 10-bit AV1 by this, as the iPhone's are (ios/scripts/svtav1.sh).
#
# Threaded, so it only runs where SharedArrayBuffer does: in static/encode.html, which is served
# with Document-Isolation-Policy (src/lib/client/video.ts).
#
# Resumable: emsdk, the checkout and the build are kept in .wasm; a re-run only rebuilds what
# changed. Pass --clean to start over. The output is committed, so builds don't need this.
set -euo pipefail

REF="v4.3.0"   # as the iPhone's
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
WORK="$ROOT/.wasm"
OUT="$ROOT/static/svtav1"

[[ "${1:-}" == "--clean" ]] && rm -rf "$WORK/svtav1" "$WORK/svtav1-build"
mkdir -p "$WORK" "$OUT"

if [[ ! -d "$WORK/emsdk" ]]; then
  git clone --quiet --depth 1 https://github.com/emscripten-core/emsdk.git "$WORK/emsdk"
fi
if [[ ! -x "$WORK/emsdk/upstream/emscripten/emcc" ]]; then
  "$WORK/emsdk/emsdk" install latest
  "$WORK/emsdk/emsdk" activate latest
fi
# shellcheck disable=SC1091
source "$WORK/emsdk/emsdk_env.sh" >/dev/null 2>&1

if [[ ! -d "$WORK/svtav1/.git" ]]; then
  git clone --quiet --depth 1 --branch "$REF" https://gitlab.com/AOMediaCodec/SVT-AV1.git "$WORK/svtav1"
fi

FLAGS="-O3 -pthread -msimd128"
emcmake cmake -S "$WORK/svtav1" -B "$WORK/svtav1-build" -G "Unix Makefiles" \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="$FLAGS" -DCMAKE_CXX_FLAGS="$FLAGS" \
  -DBUILD_SHARED_LIBS=OFF -DBUILD_APPS=OFF -DBUILD_DEC=OFF -DBUILD_TESTING=OFF \
  -DCOMPILE_C_ONLY=ON -DENABLE_NASM=OFF -DSVT_AV1_LTO=OFF >/dev/null
cmake --build "$WORK/svtav1-build" -j "$(sysctl -n hw.ncpu 2>/dev/null || nproc)" >/dev/null

LIB="$(find "$WORK/svtav1" "$WORK/svtav1-build" -name 'libSvtAv1Enc.a' | head -1)"
emcc $FLAGS "$ROOT/scripts/svtav1/svtav1.c" "$LIB" \
  -I "$WORK/svtav1/Source/API" -o "$OUT/svtav1.js" \
  -sMODULARIZE -sEXPORT_ES6 -sEXPORT_NAME=SvtAv1 -sENVIRONMENT=worker \
  -sALLOW_MEMORY_GROWTH -sINITIAL_MEMORY=256MB -sMAXIMUM_MEMORY=4GB \
  -sPTHREAD_POOL_SIZE=64 -sPTHREAD_POOL_SIZE_STRICT=2 -sDEFAULT_PTHREAD_STACK_SIZE=1MB -sSTACK_SIZE=1MB \
  -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAPU16,HEAP32 \
  -sIMPORTED_MEMORY -sINCOMING_MODULE_JS_API=locateFile,print,printErr,wasmMemory
echo "built $OUT"
