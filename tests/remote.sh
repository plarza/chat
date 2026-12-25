#!/bin/sh
# Runs the engine's tests on azalab-1, homeserver, driver and all: `tests/remote.sh engine order queue`.
# Nothing of it touches a real account: each run has a homeserver of its own, in a folder, on loopback.
set -e
sh "$(dirname "$0")/old.sh"
cd "$(dirname "$0")/.."
files=$(for t in "$@"; do printf 'tests/%s.test.ts ' "$t"; done)
exec "$HOME/aza/rebuild/remote.sh" "
s() { find /nix/store -maxdepth 1 -name \"\$1\" ! -name '*.drv' | sort | tail -1; }
ssl=\$(s '*-openssl-3.6*-dev'); lib=\$(dirname \$(find /nix/store -maxdepth 3 -name 'libcrypto.so' -path '*openssl-3.6*' | sort | tail -1))
export OPENSSL_INCLUDE_DIR=\$ssl/include OPENSSL_LIB_DIR=\$lib LD_LIBRARY_PATH=\$lib PATH=\$(s '*-bun-1.5.0')/bin:\$(s '*-nodejs-26*')/bin:\$PATH
# Its disk is small and shared: no debugging information, and no libraries for iPhone.
export CARGO_PROFILE_DEV_DEBUG=0 CARGO_INCREMENTAL=0 RUSTUP_TOOLCHAIN=1.100.1
export CHAT_CHROME=\$(find -L \$(s '*-playwright-chromium-headless-shell') -type f -name '*headless*shell' | head -1)
export CHAT_TEST_HOST=local CHAT_VMHS_TEST=\"bash \$PWD/tests/vmhs-test.sh\"
${CHAT_TEST_COMMAND:-bun test --timeout 240000 $files}"
