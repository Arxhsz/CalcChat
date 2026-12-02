#!/usr/bin/env bash
# Builds "CalcChat Bridge.app" into mac-bridge/build/ (ad-hoc signed, for
# this Mac). Run: bash ~/CalcChat/mac-bridge/scripts/make-app.sh
set -euo pipefail
cd "$(dirname "$0")/.."
# Version: argument, else the firmware's FW_VERSION (one version for everything).
VER="${1:-$(sed -n 's/^#define FW_VERSION *"\(.*\)"/\1/p' ../firmware/include/config.h)}"

swift build -c release --product CalcChatBridge
BIN="$(swift build -c release --show-bin-path)/CalcChatBridge"
APP="build/CalcChat Bridge.app"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/CalcChatBridge"
cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>CalcChat Bridge</string>
  <key>CFBundleDisplayName</key><string>CalcChat Bridge</string>
  <key>CFBundleIdentifier</key><string>dev.arxhsz.calcchat.bridge</string>
  <key>CFBundleExecutable</key><string>CalcChatBridge</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VER</string>
  <key>CFBundleVersion</key><string>1</string>
  <key>LSMinimumSystemVersion</key><string>14.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSHumanReadableCopyright</key><string>© 2026 Arxhsz. MIT License.</string>
</dict></plist>
PLIST
codesign --force --sign - "$APP" >/dev/null
echo "Built: $(pwd)/$APP"
