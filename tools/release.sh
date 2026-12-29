#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The downloads, in build/release: Diamonds-macOS.zip (Apple silicon and Intel, SDL 3 built in, signed ad hoc) and
# Diamonds-android.apk (signed with the release key, see tools/android.sh). They hold the games' translated code, made by
# `make translate` first, and none of the games' data: the end of this script checks.
set -eu
cd "$(dirname "$0")/.."
ROOT=$PWD; OUT=build/release; DEPS=$ROOT/build/deps; SDL=$DEPS/SDL3-3.4.16
rm -rf $OUT && mkdir -p $OUT
RELEASE=1 tools/android.sh
MAC="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0 -DCMAKE_OSX_ARCHITECTURES=arm64;x86_64 -DCMAKE_C_FLAGS=-ffile-prefix-map=$ROOT=. -DCMAKE_CXX_FLAGS=-ffile-prefix-map=$ROOT=. -DCMAKE_OBJC_FLAGS=-ffile-prefix-map=$ROOT=."
if [ ! -f "$DEPS/sdl-mac/lib/libSDL3.a" ]; then
    cmake -S "$SDL" -B "$DEPS/sdl-mac-build" $MAC -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TEST_LIBRARY=OFF -DCMAKE_INSTALL_PREFIX="$DEPS/sdl-mac" >/dev/null
    cmake --build "$DEPS/sdl-mac-build" --target install >/dev/null
fi
cmake -S . -B build/release-mac $MAC -DSDL3_DIR="$DEPS/sdl-mac/lib/cmake/SDL3" >/dev/null
cmake --build build/release-mac | tail -1
strip -x build/release-mac/diamonds
BUILD=build/release-mac APP=$OUT/Diamonds.app tools/app.sh
cp "$SDL/LICENSE.txt" $OUT/Diamonds.app/Contents/Resources/SDL3-LICENSE.txt
codesign --force --deep -s - $OUT/Diamonds.app 2>/dev/null
codesign -v $OUT/Diamonds.app
(cd $OUT && ditto -c -k --norsrc --noextattr --keepParent Diamonds.app Diamonds-macOS.zip)
cp build/Diamonds-android.apk $OUT/

for a in arm64 x86_64; do lipo $OUT/Diamonds.app/Contents/MacOS/diamonds -verify_arch $a; done
if otool -L $OUT/Diamonds.app/Contents/MacOS/diamonds | grep -E '/opt/homebrew|/usr/local|libSDL3'; then echo "error: it needs a library from outside macOS" >&2; exit 1; fi
SEEN=$(mktemp -d); trap 'rm -rf "$SEEN"' EXIT
for f in Diamonds-macOS.zip Diamonds-android.apk; do
    mkdir "$SEEN/$f" && unzip -q -B $OUT/$f -d "$SEEN/$f"
    if find "$SEEN/$f" -type f | grep -iE '\.(img|dsk|hfs|rsrc|bin|save)$|program|entries'; then echo "error: $f has game data in it" >&2; exit 1; fi
    if grep -rlaE '/Users/[a-z]|/home/[a-z]+/' "$SEEN/$f"; then echo "error: $f has a home path in it" >&2; exit 1; fi
    for n in LICENSE THIRD_PARTY_NOTICES.md SDL3-LICENSE.txt; do find "$SEEN/$f" -name $n | grep -q . || { echo "error: $f lacks $n" >&2; exit 1; }; done
done
(cd $OUT && shasum -a 256 Diamonds-macOS.zip Diamonds-android.apk > SHA256SUMS.txt)
ls -l $OUT
