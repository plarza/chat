#!/bin/sh
# Archive Release and upload to TestFlight. Pass a build number, or it uses a timestamp.
set -eu
set -o pipefail
cd "$(dirname "$0")/.."
# The AV1 encoder the app links, built once.
[ -d build/SvtAv1Enc.xcframework ] || scripts/svtav1.sh
# The engine, then the project around it.
# Invoke Cargo's run command directly so Forge selects its compiler for xtask and the engine.
(cd ../sdk && cargo run --quiet --target-dir target/tools --package xtask -- apple --only phone)
xcodegen generate --quiet
# Exporting, Xcode's rsync starts another from the PATH, and only Apple's understands it: any other
# fails the export ("Copy failed"). So from here the system's tools come first.
export PATH="/usr/bin:/bin:/usr/sbin:/sbin:$PATH"
ASC_KEY_ID="${ASC_KEY_ID:-JH8H9T3AN9}"
ASC_ISSUER_ID="${ASC_ISSUER_ID:-570b1823-77bf-407c-b0a6-8b4c726f5741}"
AUTH="-allowProvisioningUpdates -authenticationKeyPath $HOME/.appstoreconnect/private_keys/AuthKey_$ASC_KEY_ID.p8 -authenticationKeyID $ASC_KEY_ID -authenticationKeyIssuerID $ASC_ISSUER_ID"
BUILD="${1:-$(date +%Y%m%d%H%M)}"
mkdir -p build
xcodebuild -project Chat.xcodeproj -scheme Chat -configuration Release -destination 'generic/platform=iOS' \
  -archivePath build/Chat.xcarchive CURRENT_PROJECT_VERSION="$BUILD" $AUTH archive | grep -E 'error:|ARCHIVE'
cat > build/export.plist <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>method</key><string>app-store-connect</string>
  <key>destination</key><string>upload</string>
  <key>teamID</key><string>H5A6B4L9W8</string>
</dict></plist>
PLIST
xcodebuild -exportArchive -archivePath build/Chat.xcarchive -exportOptionsPlist build/export.plist \
  -exportPath build/export $AUTH 2>&1 | grep -E 'error:|EXPORT|Upload' | tee build/export.log
! grep -q 'EXPORT FAILED' build/export.log
