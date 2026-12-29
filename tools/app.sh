#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# build/Diamonds.app from build/mac/diamonds, with SDL 3 inside (BUILD and APP: other places, for tools/release.sh).
set -eu
cd "$(dirname "$0")/.."
BUILD=${BUILD:-build/mac}
APP=${APP:-build/Diamonds.app}
rm -rf "$APP" && mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BUILD/diamonds" "$APP/Contents/MacOS/diamonds"
cp resources/icon.icns "$APP/Contents/Resources/icon.icns"
cp LICENSE THIRD_PARTY_NOTICES.md "$APP/Contents/Resources/"
SDL=$(otool -L "$APP/Contents/MacOS/diamonds" | awk '/libSDL3/ {print $1}')
if [ -n "$SDL" ]; then # (a release has SDL built in)
mkdir -p "$APP/Contents/Frameworks"
cp -L "$SDL" "$APP/Contents/Frameworks/libSDL3.0.dylib" && chmod u+w "$APP/Contents/Frameworks/libSDL3.0.dylib"
install_name_tool -change "$SDL" @executable_path/../Frameworks/libSDL3.0.dylib "$APP/Contents/MacOS/diamonds" 2>/dev/null
install_name_tool -id @rpath/libSDL3.0.dylib "$APP/Contents/Frameworks/libSDL3.0.dylib" 2>/dev/null
fi
V=$(cat VERSION)
cat > "$APP/Contents/Info.plist" <<P
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleName</key><string>Diamonds</string><key>CFBundleIdentifier</key><string>io.github.tmcleroy.diamonds</string>
<key>CFBundleExecutable</key><string>diamonds</string><key>CFBundleIconFile</key><string>icon</string>
<key>CFBundlePackageType</key><string>APPL</string><key>CFBundleShortVersionString</key><string>$V</string><key>CFBundleVersion</key><string>$V</string>
<key>LSMinimumSystemVersion</key><string>11.0</string><key>NSHighResolutionCapable</key><true/>
<key>LSApplicationCategoryType</key><string>public.app-category.arcade-games</string>
</dict></plist>
P
codesign --force --deep -s - "$APP" 2>/dev/null
codesign -v "$APP" && echo "wrote $APP"
