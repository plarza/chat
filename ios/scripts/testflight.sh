#!/bin/sh
# Build the web app, archive Release and upload to TestFlight. Pass a build number, or it uses a timestamp.
set -eu
set -o pipefail
cd "$(dirname "$0")/.."
ASC_KEY_ID="${ASC_KEY_ID:-JH8H9T3AN9}"
ASC_ISSUER_ID="${ASC_ISSUER_ID:-570b1823-77bf-407c-b0a6-8b4c726f5741}"
AUTH="-allowProvisioningUpdates -authenticationKeyPath $HOME/.appstoreconnect/private_keys/AuthKey_$ASC_KEY_ID.p8 -authenticationKeyID $ASC_KEY_ID -authenticationKeyIssuerID $ASC_ISSUER_ID"
BUILD="${1:-$(date +%Y%m%d%H%M)}"
(cd .. && VITE_HOMESERVER="${VITE_HOMESERVER:-matrix.aza.network}" bun run build >/dev/null)
mkdir -p build
xcodegen generate >/dev/null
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
