#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Checks the tracked files for what must never be committed: game files, anything made from a game, personal paths and addresses.
# Run it before pushing (make audit). After cps2recomp's tools/audit.sh.
set -eu
cd "$(git rev-parse --show-toplevel)"
LIST=$(mktemp); trap 'rm -f "$LIST"' EXIT
git ls-files > "$LIST"
fail=0
check() { if [ -n "$2" ]; then echo "AUDIT FAIL: $1"; echo "$2" | head -10; fail=1; else echo "ok: $1"; fi; }
# (this script names what it looks for, so it isn't searched)
search() { grep -vx 'tools/audit\.sh' "$LIST" | tr '\n' '\0' | xargs -0 grep -nIE "$@" 2>/dev/null || true; }
check "no game, disk image, save or archive file" "$(grep -iE '\.(img|dsk|hfs|image|rsrc|sit|hqx|cpt|bin|rom|zip|7z|save|state|apk)$' "$LIST" || true)"
check "nothing made from a game" "$(grep -E '(^|/)(work|build|gen|roms)(/|$)|(^|/)native_[^/]*$|(^|/)(entries|guess|list)\.txt$|\.(lst|dump)$' "$LIST" || true)"
check "no pictures but the README's and the icon's, no sound, no video" "$(grep -iE '\.(png|jpe?g|gif|bmp|webp|wav|mp3|ogg|flac|mp4|mov|icns)$' "$LIST" | grep -vE '^docs/screenshots/[a-z-]+\.(png|gif)$|^resources/icon\.icns$|^android/app/src/main/res/mipmap-[a-z]+/ic_launcher\.png$' || true)"
check "no key-like hex strings" "$(search '(^|[^0-9a-fA-F])[0-9a-fA-F]{32,}([^0-9a-fA-F]|$)')"
check "no home folders, private addresses or session links" "$(search -e '/Users/[a-z]' -e '/home/[a-z]+/' -e '192\.168\.[0-9]' -e 'claude\.ai/code')"
check "no words that point to where game files are found" "$(search -i -e 'archive\.org' -e 'macintosh ?(garden|repository)' -e 'abandonware' -e 'torrent' -e 'dandmored')"
check "no submodules" "$(git ls-files -s | awk '$1 == "160000" {print $4}')"
check "no file over 512 KB (the README's demo: 3 MB)" "$(find docs/screenshots -size +3072k; grep -vx 'docs/screenshots/demo\.gif' "$LIST" | tr '\n' '\0' | xargs -0 -I{} find {} -prune -type f -size +512k)"
check "every source file has a license line" "$(grep -E '\.(h|cpp|py|sh|java|gradle)$|CMakeLists\.txt$|^Makefile$' "$LIST" | tr '\n' '\0' | xargs -0 grep -L 'SPDX-License-Identifier:' || true)"
[ $fail = 0 ] || { echo "audit failed"; exit 1; }
echo "audit passed ($(wc -l < "$LIST" | tr -d ' ') files)"
