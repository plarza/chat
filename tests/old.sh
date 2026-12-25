#!/bin/sh
# Unpacks the app before this one into sdk/.old, for tests that update from it: version 2, or any
# commit since (CHAT_OLD=<commit>), with its own libraries.
set -e
cd "$(dirname "$0")/.."
rev=$(git rev-parse "${CHAT_OLD:-3fd3927}")
[ "$(cat sdk/.old/.rev 2>/dev/null || true)" = "$rev" ] && exit
rm -rf sdk/.old; mkdir -p sdk/.old/web
git archive "$rev" sdk | tar x -m -C sdk/.old
if git cat-file -e "$rev:deps.lock" 2>/dev/null; then
	git archive "$rev" deps.lock deps.sh | tar x -m -C sdk/.old
	(cd sdk/.old && sh deps.sh)
fi
git archive "$rev" package.json vite.config.ts tsconfig.json src static | tar x -C sdk/.old/web
# Its packages are the ones above it.
sed -i.bak 's/server: { port: 5280, strictPort: true }/server: { fs: { strict: false } }/; s/^export default defineConfig({/&\n\tcacheDir: ".vite",/' sdk/.old/web/vite.config.ts
[ ! -d sdk/.old/.deps ] || ln -s ../.deps sdk/.old/web/.deps
echo "$rev" > sdk/.old/.rev
