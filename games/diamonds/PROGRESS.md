# Diamonds and More Diamonds: progress

Source: both applications, version 2.0.4, from one HFS disk image. CODE 1 is the same in both; CODE 2 differs by a few bytes. Each is
translated into a namespace of its own, so one program holds both.

## Native
- All 68000 code: 16,392 (Diamonds) and 16,396 (More Diamonds) instructions, none interpreted, no interpreter linked.
- Memory, Resource, Window, Menu, Control, Dialog, Event and Sound Managers, QuickDraw (1 and 8 bits, PICT 1 and 2, palettes),
  SANE, MACE 3:1 (`macrecomp/toolbox`). An unknown trap stops the game with its number.
- No routine has been rewritten by hand yet: the game's logic is the translated code.

## Facts
- Screen mode, -0x8B8(a5): 1 black and white 512x342, 2 color 512x384, 3 color 640x480, 4 640x480 in 16 colors. The port offers 1 and 3.
- The game's clock is a VBL task at 60.15 Hz.
- 0x226EC writes the settings (SETT 128) and 0x23368 the scores (HSC2 128). The game runs them only on its own Quit; the port also
  runs them when the player leaves, after a name is entered and when Android puts the app away.
- Windows: title -0x5A2(a5), game -0x5A6, editor -0x59E, help -0x59A. Offscreen ports are 108 bytes, so nothing may be written past that.
- CopyBits masks with the window's visRgn while another port is current: the current port's clip counts only for its own bits.
- Cmd+P plays from the title; P pauses in a game. During a level the game ignores the mouse, its menu bar too, and takes keys: R restarts
  the level for a ball, Q ends the game, M music, B brick sounds, 1 2 3 the volume.

## Not done
- File dialogs are cancelled: no importing or exporting levels, no picture as the background. The color picker too.
- Copy and paste. recomp-common's launcher and in-game menu (the port has small ones of its own). Linux and Windows builds.
- No comparison with a real Mac or an emulator: timing (CPU time is a guess), drawing details and sound levels are unmeasured.
- Finishing a level, and the later levels, have not been reached by the checks.

## Checks
`make check`: both games in both modes, three made-up plays each to the game over, run twice: same pictures, sound and saves.
