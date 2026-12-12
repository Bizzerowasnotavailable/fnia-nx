![FNIA-NX banner](banner.png)

# FNIA-NX

A native static recompilation of *Five Nights in Anime v5* for the Nintendo Switch,
written in Rust and rendered with deko3d.

You can get the original game from the
[FNIA Archives](https://fnia-archives.itch.io/five-nights-in-anime).
This repository contains no game files. You supply your own copy of the game.

## Status

All five nights are playable: the controls screen, the warning, the main menu,
the newspaper, the office, the doors, the lights, the vent, the power, the hours,
the cameras and the map, the power-out, the 6 AM, the jumpscares, the game over
and the night 5 ending. Sound and alpha blending work. The latest build was
tested on real hardware.

The remaining differences from the original are input remaps:

- The screens accept `A` anywhere. The original needs a click on the button.
- The light is a toggle. The original holds the mouse.
- The office pan and the camera map use the stick. The original uses the mouse.
- The menu's Continue button does nothing. The port has no save file.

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
Cameras and map                obj_camera, obj_mapcamera*     ██████████ 100%
Mangle, Golden, Spring        obj_mangle, obj_goldenfreddy   ██████████ 100%
Sound                          snd_* (32 files)               ██████████ 100%
Pack size and load time        320 images                     ██████████ 100%
Menus, nights, game over       rm_menu, obj_gameover*         ██████████ 100%
----------------------------  -----------------------------  ---------------------
Animatronics                  6 objects                      ██████████ 100%
```

## Build

You need Python 3, devkitPro with libnx and deko3d, and Rust nightly.

One command builds everything from your game exe and writes a ready SD card
folder:

```
bash scripts/build_release.sh "C:/path/to/five-nights-in-anime-v5.exe"
```

```
build/release/sd/switch/fnia_nx.nro
build/release/sd/switch/fnia_nx/pack.bin
build/release/sd/switch/fnia_nx/snd.bin
```

The NRO needs the two data files on the SD card. Copy them to these paths:

```
build/release/sd/switch/fnia_nx.nro      -> sdmc:/switch/fnia_nx.nro
build/release/sd/switch/fnia_nx/pack.bin -> sdmc:/switch/fnia_nx/pack.bin
build/release/sd/switch/fnia_nx/snd.bin  -> sdmc:/switch/fnia_nx/snd.bin
```

The NRO goes in `switch/`. Both pack files go in `switch/fnia_nx/`, next to
each other. If `pack.bin` is missing, the game shows an error. If `snd.bin` is
missing, the game runs without sound. The game writes its log to
`sdmc:/switch/fnia_nx/log.txt`. No other files are needed on the SD card.

The extracted data goes to `build/extracted` and is reused on the next run. To
reuse an existing extraction, set `FNIA_EXTRACT=path/to/extracted`.

## Controls

Office: `A` opens or closes the door on the side in view, `B` toggles the light,
`X` opens or closes the vent, `L` brings the monitor up or down, `+` quits. A
button works only while it is on screen. The right stick pans the view; the left
stick also pans. On the monitor, the left stick picks the nearest camera.

Screens: `A` moves on. In the menu, the D-pad picks NIGHT 1 to NIGHT 5 and `A`
starts the night. Touch works on the menu and on the mute icon.

## Tests

`scripts/test_all.sh` builds, deploys and captures the automatic tests in Eden:

```
FNIA_SD="$APPDATA/eden/sdmc" FNIA_EDEN="/path/to/eden.exe" bash scripts/test_all.sh
```

The game writes each step to `sdmc:/switch/fnia_nx/log.txt`. Error codes 1 to 13
mean the deko3d setup failed. Codes 20 to 25 mean the pack file is missing or
bad.

## Docs

- `docs/format.md` - the executable and game data format
- `docs/REVERSE-ENGINEERING.md` - the object map and the remaining gaps
- `docs/ROADMAP.md` - the next features
- `JOURNEY.md` - the full development log

## Legal

You must own the game. No game data is distributed here. The banner is from the
original game and is used for identification only.
