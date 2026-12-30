#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Builds build/Diamonds-android.apk (ARM64, Android 9 and later). Needs the translated code (make translate), CMake, Ninja,
# a JDK 17 and the Android SDK with platform 34, build-tools and NDK 27.2 (ANDROID_HOME).
#   IMAGE=<disk image> tools/android.sh
#       packs your own disk image in, for your own phone: build/Diamonds-android-with-image-DO-NOT-SHARE.apk
#   RELEASE=1 tools/android.sh
#       signs it with the release key that ~/.config/diamonds/android-signing.env names (KEYSTORE, KEYSTORE_PASSWORD, KEY_ALIAS,
#       KEY_PASSWORD), and refuses without it. Otherwise the Android debug key signs it.
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SDL_VERSION=3.4.16
DEPS="$ROOT/build/deps"
for candidate in "${ANDROID_HOME:-}" /opt/homebrew/share/android-commandlinetools "$HOME/Library/Android/sdk" "$HOME/Android/Sdk"; do
    [ -d "$candidate/platforms" ] && ANDROID_HOME="$candidate" && break
done
[ -d "${ANDROID_HOME:-}/platforms" ] || { echo "error: no Android SDK found; set ANDROID_HOME" >&2; exit 1; }
export ANDROID_HOME
NDK="${ANDROID_NDK_HOME:-$ANDROID_HOME/ndk/27.2.12479018}"
[ -z "${JAVA_HOME:-}" ] && [ -d /opt/homebrew/opt/openjdk@17 ] && export JAVA_HOME=/opt/homebrew/opt/openjdk@17
mkdir -p "$DEPS"
if [ ! -d "$DEPS/SDL3-$SDL_VERSION" ]; then
    curl -fsSL -o "$DEPS/SDL3.tar.gz" "https://github.com/libsdl-org/SDL/releases/download/release-$SDL_VERSION/SDL3-$SDL_VERSION.tar.gz"
    tar -xzf "$DEPS/SDL3.tar.gz" -C "$DEPS" && rm "$DEPS/SDL3.tar.gz"
fi
ANDROID="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-28 -DANDROID_STL=c++_static -Wno-deprecated -DCMAKE_C_FLAGS=-ffile-prefix-map=$ROOT=. -DCMAKE_CXX_FLAGS=-ffile-prefix-map=$ROOT=."
if [ ! -f "$DEPS/sdl-android/lib/libSDL3.so" ]; then
    cmake -S "$DEPS/SDL3-$SDL_VERSION" -B "$DEPS/sdl-android-build" $ANDROID -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF \
        -DCMAKE_INSTALL_PREFIX="$DEPS/sdl-android" >/dev/null 2>&1
    cmake --build "$DEPS/sdl-android-build" --target install >/dev/null
fi
cmake -S "$ROOT" -B "$ROOT/build/android" $ANDROID -DSDL3_DIR="$DEPS/sdl-android/lib/cmake/SDL3" >/dev/null 2>&1
cmake --build "$ROOT/build/android" | tail -1
STAGED="$ROOT/build/android/staged"
rm -rf "$STAGED" && mkdir -p "$STAGED/jniLibs/arm64-v8a" "$STAGED/assets"
cp "$DEPS/sdl-android/lib/libSDL3.so" "$ROOT/build/android/libmain.so" "$STAGED/jniLibs/arm64-v8a/"
"$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin/llvm-strip | head -1)" --strip-unneeded "$STAGED"/jniLibs/arm64-v8a/*.so
cp "$ROOT/LICENSE" "$ROOT/THIRD_PARTY_NOTICES.md" "$STAGED/assets/"
cp "$DEPS/SDL3-$SDL_VERSION/LICENSE.txt" "$STAGED/assets/SDL3-LICENSE.txt"
OUT="$ROOT/build/Diamonds-android.apk"
if [ -n "${IMAGE:-}" ]; then
    cp "$IMAGE" "$STAGED/assets/diamonds.img"
    OUT="$ROOT/build/Diamonds-android-with-image-DO-NOT-SHARE.apk"
fi
set --
if [ -n "${RELEASE:-}" ]; then
    [ -z "${IMAGE:-}" ] || { echo "error: a release never has a disk image in it" >&2; exit 1; }
    . "$HOME/.config/diamonds/android-signing.env"
    set -- -PkeyStore="$KEYSTORE" -PkeyStorePassword="$KEYSTORE_PASSWORD" -PkeyAlias="$KEY_ALIAS" -PkeyPassword="$KEY_PASSWORD"
fi
CODE=$(awk -F. '{print $1 * 10000 + $2 * 100 + $3}' "$ROOT/VERSION") # (Android's own version number, which must go up)
(cd "$ROOT/android" && ./gradlew --console=plain -q assembleRelease -PversionCode="$CODE" -PstagedDir="$STAGED" -PsdlDir="$DEPS/SDL3-$SDL_VERSION" "$@")
cp "$ROOT/android/app/build/outputs/apk/release/app-release.apk" "$OUT"
echo "wrote $OUT ($(du -h "$OUT" | cut -f1))"
