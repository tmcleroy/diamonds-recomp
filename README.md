# Diamonds Recomp

**[Join me on Discord](https://discord.gg/cyVJBEgvbE)**

**A quick and dirty proof of concept.** It runs the 1990s Macintosh brick-breakers *Diamonds* and *More Diamonds* (Varcon Systems)
as native programs on macOS and Android. It is not meant to become a full-featured port like my other recomps
([CPS-2 Recomp](https://github.com/tmcleroy/cps2recomp), [Neogecomp](https://github.com/tmcleroy/neogecomp),
[Soulcalibur II](https://github.com/tmcleroy/soulcalibur2-recomp)): expect rough edges, and no regular updates or support.

![Playing on an Android phone: first in black and white, then in color](docs/screenshots/demo.gif)

| Color, 640x480 | Black and white, 512x342 |
|---|---|
| ![Diamonds in color, level 1](docs/screenshots/color-play.png) | ![Diamonds in black and white, level 1](docs/screenshots/bw-play.png) |
| ![The title screen in color](docs/screenshots/color-title.png) | ![The title screen in black and white](docs/screenshots/bw-title.png) |

**No game files are included, and there are no downloads.** You need your own copy of version 2.0.4 and have to build the program
yourself.

## What works

- Both games, each in color and in black and white
- High scores, practice, music and sound
- Keyboard, mouse and touch. Gamepad support is written but untested

## What doesn't

- Importing and exporting levels, custom backgrounds, copy and paste
- Windows and Linux: never built
- Accuracy: never compared with a real Mac, so the speed, drawing and sound may be off
- It has had very little testing. The level editor opens, but editing and saving a level is untried

## How it works

The games' 68000 code is translated to C++ ahead of time, and the parts of the Mac they call (windows, menus, drawing, sound) are
rewritten. There is no emulator, and no Mac ROM is needed.

## Building

You need a Mac with CMake, Ninja, Python 3 and SDL 3, and your copy of the games on an HFS disk image. The image is only read. It
should have a System Folder too, because the lettering comes from the Mac fonts in it.

    make translate IMAGE=/path/to/disk.img   # your game's code into C++; don't share what it makes
    make app                                 # build/Diamonds.app
    make android                             # build/Diamonds-android.apk (Android SDK, NDK 27.2, JDK 17)

The image must have both games on it, named `Diamonds` and `More Diamonds`. More for developers is in
[PROGRESS.md](games/diamonds/PROGRESS.md).

## Controls

| | Keyboard and mouse | Touch | Gamepad |
|---|---|---|---|
| Steer | Left, Right | Hold the arrows | D-pad, left stick |
| Play | Click Play, or Cmd+P | Tap Play | A |
| Pause | P | | Y |
| Menu | Esc | Back, or the three bars | Start |

## License

[GPL-3.0](LICENSE), with [third-party notices](THIRD_PARTY_NOTICES.md). Written with AI assistance. This is an unofficial project with
no connection to Varcon Systems, who made *Diamonds* and *More Diamonds*, or to Apple. The games, their names and the pictures of them
above belong to their owners.
