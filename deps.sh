#!/bin/sh
# Unpacks our own libraries at pinned commits into .deps/ (ignored): azalab-1 gets only this
# repository. Until they are published. Usage: ./deps.sh
set -eu
cd "$(dirname "$0")"
while read -r name repo rev; do
  dir=.deps/$name
  [ "$(cat "$dir/.rev" 2>/dev/null || true)" = "$rev" ] && continue
  rm -rf "$dir"; mkdir -p "$dir"
  git -C "$HOME/aza/$repo" archive "$rev" | tar -x -C "$dir"
  echo "$rev" > "$dir/.rev"
done < deps.lock
