# SPDX-License-Identifier: GPL-3.0-only
# make translate   the player's disk image (IMAGE) into C++, in work/ (never committed)
# make             the program: build/mac/diamonds
# make app         build/Diamonds.app
# make android     build/Diamonds-android.apk
IMAGE ?= $(firstword $(wildcard roms/*.img))
GAMES = diamonds more_diamonds
.PHONY: all translate app android check audit release
all:
	cmake -S . -B build/mac -G Ninja > /dev/null
	cmake --build build/mac
translate:
	python3 macrecomp/tools/translate.py "$(IMAGE)" diamonds=Diamonds "more_diamonds=More Diamonds"
app: all
	tools/app.sh
android:
	tools/android.sh
check: all
	tools/check.sh "$(IMAGE)"
audit:
	tools/audit.sh
release:
	tools/release.sh
