#!/bin/sh
# Unpacks the app before this one (version 2) into sdk/.old, for tests that update from it.
set -e
cd "$(dirname "$0")/.."
[ -d sdk/.old/web ] && exit
[ -d sdk/.old/sdk ] || { mkdir -p sdk/.old && git archive 3fd3927 sdk | tar x -C sdk/.old; }
mkdir -p sdk/.old/web
git archive 3fd3927 package.json vite.config.ts tsconfig.json src static | tar x -C sdk/.old/web
# Its packages are the ones above it.
sed -i.bak 's/server: { port: 5280, strictPort: true }/server: { fs: { strict: false } }/; s/^export default defineConfig({/&\n\tcacheDir: ".vite",/' sdk/.old/web/vite.config.ts
