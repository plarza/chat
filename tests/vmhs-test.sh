#!/usr/bin/env bash
# A throwaway homeserver for the tests on a machine that has vmhs and FoundationDB in its Nix store
# but may not build there: what aza/homelab's `vmhs-test` package does, from what's already built.
# Used by tests/remote.sh. Arguments: <dir> <port>.
set -euo pipefail
umask 077
store() { find /nix/store -maxdepth 1 -name "$1" ! -name '*.drv' | sort | tail -1; }
if [ "${1:-}" != inside ]; then
  dir=$(realpath -m "$1") port=$2
  mkdir -p "$dir"
  if [ ! -s "$dir/vmhs.toml" ]; then
    printf '%s\n' "${VMHS_CONFIG:?}" > "$dir/vmhs.toml"
    if [ -n "${VMHS_APPSERVICE:-}" ]; then printf '%s\n' "$VMHS_APPSERVICE" > "$dir/appservice.yaml"; fi
  fi
  exec "$(store '*-passt-*')/bin/pasta" --config-net --quiet --foreground -t "127.0.0.1/$port:8008" -u none -T none -U none -- \
    "$BASH" "$(realpath "$0")" inside "$dir"
fi
cd "$2"
fdb_at=$(store '*-foundationdb-7.*[0-9]')
# CHAT_VMHS_BIN: a folder with a vmhs built there, to test one that isn't deployed yet.
PATH="$fdb_at/bin:${CHAT_VMHS_BIN:-$(store '*-vmhs-0.*[0-9]')/bin}:$PATH"
export LD_LIBRARY_PATH="$fdb_at/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
mkdir -p fdb/data fdb/logs media
new=""
if [ ! -s fdb.cluster ]; then echo "test:test@127.0.0.1:4500" > fdb.cluster; new=1; fi
fdbserver --cluster-file fdb.cluster --datadir fdb/data --listen-address public --public-address 127.0.0.1:4500 \
  --logdir fdb/logs --memory 1GiB --cache-memory 128MiB < /dev/null > /dev/null &
fdb=$!
if [ -n "$new" ]; then
  until fdbcli -C fdb.cluster --timeout 10 --exec "configure new single ssd" < /dev/null > /dev/null; do sleep 1; done
fi
vmhs --config vmhs.toml < /dev/null &
vmhs=$!
stop() {
  kill -TERM "$vmhs" 2> /dev/null || true; wait "$vmhs" || true
  kill -TERM "$fdb" 2> /dev/null || true; wait "$fdb" || true
}
trap 'stop; exit 0' TERM INT HUP
exec 3<&0
cat <&3 > /dev/null &
gone=$!
code=0
wait -n "$vmhs" "$gone" || code=$?
stop
exit "$code"
