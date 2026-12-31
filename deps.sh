#!/bin/sh
# Unpacks our shared repositories, protocol and ui, at the commits in deps.lock into .deps/ (ignored): azalab-1 gets
# only this folder. From the checkouts beside this one, or from the forge. And the two libraries in C that aren't ours,
# SQLCipher and zstd, by what their packages hash to. Usage: ./deps.sh [latest]
set -eu
cd "$(dirname "$0")"
[ ! -L .deps ] || exit 0                                    # laid out already, by Nix
repos=..
if [ "${1:-}" = latest ]; then
  while read -r name _; do echo "$name $(git -C "$repos/$name" rev-parse main)"; done < deps.lock > .deps.new; mv .deps.new deps.lock
fi
unpack() { # repo, commit, folder
  [ "$(cat "$3/.rev" 2>/dev/null || true)" = "$2" ] && return
  from=$repos/$1
  if ! git -C "$from" cat-file -e "$2" 2>/dev/null; then
    from=.deps/.forge/$1; [ -d "$from" ] || git clone -q --bare "https://git.aza.network/aza/$1" "$from"
    git -C "$from" fetch -q origin "$2"
  fi
  # Only what is another is written, stamped now: builds go by time, and what stayed as it was needn't be compiled again.
  new=$3.new; rm -rf "$new"; mkdir -p "$new" "$3"
  git -C "$from" archive "$2" | tar -xm -C "$new"
  (cd "$3" && find . ! -type d ! -path ./.rev) | while IFS= read -r f; do [ -e "$new/$f" ] || [ -L "$new/$f" ] || rm -f "$3/$f"; done
  (cd "$new" && find . ! -type d) | while IFS= read -r f; do
    [ ! -L "$new/$f" ] && [ ! -L "$3/$f" ] && cmp -s "$new/$f" "$3/$f" && continue
    mkdir -p "$3/${f%/*}"; rm -rf "${3:?}/$f"; mv "$new/$f" "$3/$f"
  done
  rm -rf "$new"; echo "$2" > "$3/.rev"
}
while read -r name rev; do unpack "$name" "$rev" ".deps/$name"; done < deps.lock
outer() { # folder, package, what it hashes to
  [ "$(cat ".deps/$1/.rev" 2>/dev/null || true)" = "$3" ] && return
  new=.deps/.$1.$$; rm -rf "$new"; mkdir -p "$new"
  curl -fsSL "https://static.crates.io/crates/$2.crate" -o "$new.gz"
  [ "$( (shasum -a 256 "$new.gz" 2>/dev/null || sha256sum "$new.gz") | cut -d' ' -f1)" = "$3" ] || { echo "$2 isn't what it was" >&2; rm -rf "$new" "$new.gz"; exit 1; }
  tar -xmz --strip-components 1 -f "$new.gz" -C "$new"; rm "$new.gz"; echo "$3" > "$new/.rev"
  rm -rf ".deps/$1"; mv "$new" ".deps/$1"
}
[ ! -d core ] || {
  outer sqlcipher sqlcipher-src/sqlcipher-src-420.0.0+sqlcipher-4.20.0-sqlite-3.54.1-libtomcrypt-1.18.2 fd6b5280ed2593d07b2816ec531821c15c306903bcca224716f1fbcc2bbfedfe
  outer zstd zstd-sys/zstd-sys-2.2.1+zstd.1.6.0 f2942abde77c8e89708627091e1001f664c8f50e4979ca99d0d30a4ee5f40127
}
