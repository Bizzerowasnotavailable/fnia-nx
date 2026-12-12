# FNA-NX

A static recompilation of *Five Nights in Anime v5* for the Nintendo Switch.
Target: a native `.nro` that runs on custom firmware with **deko3d**, written in **Rust**.

## Status

The game data can be read, and the Switch build runs the real flow: the
controls screen, the warning, the main menu, the HELP WANTED newspaper, and all
five nights in the office with doors, lights, vent, power, hours, power-out,
6 AM, the jumpscares, the cameras and the map. Bonnie, Chica, Foxy, Mangle,
Golden Freddy and Spring Bonnie can kill you. Night 5 ends on the demo complete
screen. Sound, alpha blending and a compressed pack are in. What is left is a
check on real hardware and a full test run; the plan is in `docs/ROADMAP.md`.

## Progress

Bar length shows the part of each system that works. `██████████` is done.

```
System                        Source                         Progress
----------------------------  -----------------------------  ---------------------
Extract exe -> assets          gm8.py, extract.py             ██████████ 100%
Switch build + deko3d render   gfx.cpp, build_switch.sh       ██████████ 100%
View, pan, HUD placement       obj_slidingmovement, rooms     ██████████ 100%
Doors, lights, vent, gates     obj_doors, obj_buttons_*       ██████████ 100%
Power, use, drain              obj_power                      ██████████ 100%
Hours and 6 AM                 obj_hours, obj_6am             ██████████ 100%
Power-out and scare chain      obj_powerout, obj_jumpscare    ██████████ 100%
Foxy                          obj_foxy, obj_doors            ██████████ 100%
Cameras and map                obj_camera, obj_mapcamera*     █████████░  90%
Mangle, Golden, Spring        obj_mangle, obj_goldenfreddy   ██████████ 100%
Sound                          snd_* (32 files)               █████████░  90%
Pack size and load time        320 images                     ██████████ 100%
Menus, nights, game over       rm_menu, obj_gameover*         ████████░░  80%
----------------------------  -----------------------------  ---------------------
Animatronics                  6 objects                      ██████████ 100%
All game objects              86 objects                     ███████░░░  73%
```

What is left in the 90% rows:

- Sound: the Freddy poster honk (`obj_freddynosenoise`) works with a touch on
  a poster nose. The call mute (`obj_mutecallbutton`) needs a touch on its
  icon. Every other sound plays.
- Power-out: `obj_powerout` has no `draw_set_alpha` in the game code. It swaps
  the office sprite, which the port does; the row is complete.

Object count: 63 of 86 objects are reimplemented (`obj_controller`,
`obj_slidingmovement`, `obj_doors`, `obj_buttons_doors`, `obj_buttons_light`,
`obj_button_vent`, `obj_door_vent`, `obj_power`, `obj_hours`, `obj_powerout`,
`obj_6am`, `obj_jumpscare`, `obj_bonnie2`, `obj_chica2`, `obj_foxy`,
`obj_camera`, `obj_cameraglitch`, `obj_foxyrunning` and the 13
`obj_mapcamera*` buttons, plus the shell objects `obj_towarning`,
`obj_gotomenubutton`, `obj_newgame`, `obj_newspaperskip`, `obj_skipnewspaper`,
`obj_skipgameover` and `obj_gameoverfadetomenu`, plus `obj_mangle`,
`obj_goldenfreddy`, `obj_springbonnie`, `obj_office_goldenfreddy`,
`obj_controller2`..`5`, `obj_hours2`..`5`, `obj_6am2`..`5`, `obj_phonecall1`..`5`,
`obj_stopaphonecall`, `obj_menumusic`, `obj_menustatic`, `obj_endingmusic` and
`obj_endmusic`). Several of the 86 are copies
for other nights
(`obj_controller2` to `5`, `obj_6am2` to `5`), so the real share of play logic
is higher than 44%.

The details of every object, and the objects that are not in the port yet, are
in `docs/REVERSE-ENGINEERING.md`. The next features, in order of value, are in
`docs/ROADMAP.md`.

`tools/extract` reads the game exe and writes every asset out:
sprites as PNG, sounds as WAV, objects, rooms, code and settings as JSON.

This repository holds **no game files, ever**.
It holds only source code and build tools.
You supply your own copy of the game.
You run the tools on your own machine.

## Why you must supply the game

The game is one Windows executable with all content inside it.
That content is copyrighted, so it cannot go in a public repository.
The tools read **your** copy and write a pack for the SD card.
The `.nro` loads that pack at runtime.

## What we know (full log in `JOURNEY.md`, format in `docs/format.md`)

- The engine is **GameMaker 8.0** (not 8.1, not Clickteam Fusion).
- The exe is 109,524,703 bytes. The runner is about 1.9 MB; the rest is game data.
- The game data is obfuscated with two byte passes that GameMaker 8.0 applies
  to every game. The key table sits in the data header at `0x1E8480`.
- `tools/extract` removes that obfuscation and reads the asset lists.

## Current counts from the retail exe

| asset | count |
| --- | --- |
| sprites | 67 (374 frames) |
| sounds | 32 (WAV) |
| backgrounds | 8 |
| objects | 86 |
| rooms | 12 |
| scripts | 0 |

## Layout

```
tools/extract/     reads your game .exe and writes the assets
runtime/           Rust core + deko3d back end
runtime/switch.json  custom Rust target for the Switch
docs/format.md     the executable and game data format
scripts/build_switch.sh   builds build/fnia_test.nro
scripts/build_release.sh  builds fnia_nx.nro and the SD card folder
scripts/test_all.sh       builds and checks the automatic tests
```

## Requirements

- Python 3 (extractor)
- devkitPro with `libnx` and `deko3d` (for the Switch build)
- Rust nightly

## Extract

```
python tools/extract/extract.py five-nights-in-anime-v5.exe extracted
```

Result: `extracted/manifest.json` plus `sprites/`, `sounds/`, `objects/`,
`rooms/`, `backgrounds/`, `fonts/`, `game_info.rtf`.
About 126 MB. Keep this folder out of git (`extracted/` is ignored).

## Switch test build

The current Switch build draws one room from the game data: the backdrop and
every visible sprite at its room position, in depth order. The `rm_game` pack
also holds the menu screens: the disclaimer, the warning, the menu, the
newspaper and the game over screen.

1. Extract the game data (see above), then build the room pack and the sound
pack:

```
python tools/extract/pack.py extracted build/sd/switch/fnia_nx/pack.bin rm_game
python tools/extract/pack_sound.py extracted build/sd/switch/fnia_nx/snd.bin
```

The room pack is 16.3 MB and the sound pack 32.1 MB. Both are zlib compressed
or resampled, so they stay small.

To see what the pack should look like, render it on the PC:

```
python scripts/pack_preview.py build/sd/switch/fnia_nx/pack.bin preview.png
```

2. Build the NRO:

```
bash scripts/build_switch.sh
```

3. Copy the three files to the SD card, keeping the folders:

```
build/sd/switch/fnia_test.nro       -> sdmc:/switch/fnia_test.nro
build/sd/switch/fnia_nx/pack.bin    -> sdmc:/switch/fnia_nx/pack.bin
build/sd/switch/fnia_nx/snd.bin     -> sdmc:/switch/fnia_nx/snd.bin
```

Controls in the office: `A` opens or closes the door on the side in view, `B`
toggles the light on that side, `X` opens or closes the vent door, `L` brings
the monitor up or down, `+` quits. A light turns the other one off, and a door
button turns both lights off, as in the game. A button only works while it is
on screen, as with the mouse in the original: pan left for the left buttons,
right for the right ones. The right stick pans the view, and the left stick
also pans, so either hand can move it. On the monitor the left stick jumps to
the nearest camera in that direction.

Controls on the screens: `A` moves on, the same as a click in the original.
The main menu uses the D-pad to pick NIGHT 1 to NIGHT 5 and `A` to start the
chosen night; a white bar marks the choice, and a touch on a night button also
starts it. In order: controls screen -> warning -> main menu -> NIGHT 1 ->
newspaper -> night 1. The paper moves on by itself after 560 steps, or on a
press. After a scare, the newspaper goes to the main menu by itself after 600
steps, without the two disclaimer screens. The newspaper's CONTINUE button
restarts the game at the controls screen, as `obj_skipgameover` does in the
original. A button press made during the scare does not count as a click on
the newspaper. A tap on one of the Freddy poster noses in the office plays the
poster beep. The monitor drops quickly when you press `L` again.

Menu buttons: NIGHT 1 starts night 1, NIGHT 2 to 5 start nights 2 to 5. The
nights differ by their animatronics: night 1 has Bonnie and Chica, night 2 adds
Foxy, night 3 adds Mangle, night 4 adds Golden Freddy, night 5 adds Spring
Bonnie. FULL SCREEN TOGGLE has no effect on the Switch.

6 AM: the game saves and restarts, as `obj_6am` does, so it goes back to the
controls screen. Night 5 goes to the demo complete screen instead.

On screen: the office room with the power counter, the power bar and the hour
counter, drawn from `rm_game`, with every sprite animated at
room speed (30 steps a second). Sprites blend with the normal GameMaker alpha
(`src * a + dst * (1 - a)`), so the 6 AM black fade and the menu noise show.
Sound plays through the Switch audio renderer; a missing `snd.bin` only makes
the game silent. Press **+** to quit.
If it stops, a text screen shows a code: 20 to 25 mean the pack file is missing
or bad, 1 to 13 mean the deko3d setup failed.
The build uses two framebuffers (about 7.9 MB) and presents every frame, so the
screen shows whole frames only.

Every step is also written to `sdmc:/switch/fnia_nx/log.txt`, one line at a
time. If the app hangs, the last line shows where.

How the build works:

- `runtime/switch.json` is the custom target. Rust has no prebuilt `core` for
  this target, so the script builds it with `-Z build-std=core`.
- `runtime/src/lib.rs` is Rust. It loads the pack, runs the frame loop and picks
  the error codes.
- `runtime/src/gfx.cpp` holds the deko3d calls. It uses the C++ helpers in
  `deko3d.hpp`, which are header only. C++ stops at this file.
- `runtime/shaders/` holds GLSL sources. `uam` turns them into `.dksh` at build
  time and the script embeds them in the NRO as byte arrays.
- Every pack image goes to the GPU as its own block-linear RGBA8 texture. The
  pack holds the pixels zlib compressed, and the loader inflates them into one
  shared 8 MB staging block. Copies go to the GPU in batches.
- `runtime/src/snd.c` loads `snd.bin` (32 mono 22050 Hz sounds) and mixes them
  at 48 kHz stereo with libnx `audren`.
- `runtime/src/pack.h` and `stage.c` read the pack and the **+** button.
- deko3d runs under Eden only if every memory block size is a multiple of 4096
  and every block the CPU writes has `DkMemBlockFlags_CpuUncached`.
- `runtime/switch.ld` is the linker script (from libnx, ISC licence).
- devkitA64 GCC/G++ links the program, then `elf2nro` writes the NRO.

On a machine without the MSVC linker (like this one), the script uses the
`nightly-x86_64-pc-windows-gnu` toolchain and rust-lld for the Rust helper
programs. Install both with rustup:

```
rustup toolchain install nightly-x86_64-pc-windows-gnu
rustup component add rust-src --toolchain nightly-x86_64-pc-windows-gnu
```

## Release build

`scripts/build_release.sh` does the whole job from your game exe: extract,
room pack, sound pack, NRO. It writes a ready SD card folder:

```
bash scripts/build_release.sh "C:/path/to/five-nights-in-anime-v5.exe"
```

```
build/release/sd/switch/fnia_nx.nro
build/release/sd/switch/fnia_nx/pack.bin
build/release/sd/switch/fnia_nx/snd.bin
```

Copy the `switch` folder to the root of the SD card. The extracted data goes to
`build/extracted` (about 126 MB) and is reused on the next run.

## Automatic tests

`scripts/test_all.sh` builds and checks the automatic test builds in turn:

```
FNIA_SD="$APPDATA/eden/sdmc" FNIA_EDEN="/path/to/eden.exe" bash scripts/test_all.sh
```

Each test is built with `FNIA_AUTO_TEST=<n>`, copied to the SD card, started in
Eden, captured to `build/tests/test_<n>.png` and its log saved next to it. A
test passes when the log has "gfx: init ok" and "gfx: frame 1 presented".
Without `FNIA_EDEN` it only builds and deploys, so you can start each one
yourself.

## Legal

You must own the game. No game data is distributed here.
Do not commit game files, dumps, or extracted assets.
