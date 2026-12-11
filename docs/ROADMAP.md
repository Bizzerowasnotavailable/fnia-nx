# Roadmap

What to build next, in order of value. Each item says why it is worth doing.
The port already runs all five nights, the menus and the ending. These are the
gaps that are left.

## 1. Sound

The game runs on sound: the jumpscare screams, the door slams, the phone calls
at the start of each night, the menu music. The port is silent, so the biggest
part of the game's feel is missing. This is also the largest untouched system
(0% done), and the 32 WAV files are already extracted.

Work: load the WAV files into the pack, play them with libnx `audren`, and wire
the `snd_*` calls of each object to the matching file.

## 2. Alpha blending

The port skips blending because Eden drew black frames. That one workaround
hides six effects that the original has:

- the 6 AM black fade (`alpha += 0.02`)
- the power-out fade
- the monitor's 20% static layer
- the menu noise overlay (`obj_menustatic`, 12% alpha)
- Golden Freddy's fade-in (`obj_office_goldenfreddy`)
- the office Golden Freddy fade

Fix the blend state once and all six come back with little new code. The likely
cause is the blend factors, not deko3d.

## 3. Pack size and load time

The pack is 194 MB and takes about 8 minutes to load in Eden. The jumpscares
alone are 95 full-size frames (about 70 MB). Compressed textures (BC1) or one
atlas would cut this a lot. This helps every test cycle and the player's load
time, and it keeps the pack away from the 320-image limit.

## 4. The last shell pieces

`obj_phonecall1`..`5`, `obj_stopaphonecall`, `obj_menumusic` and
`obj_menustatic` are the remaining menu objects. The phone calls also carry the
rules of the night, so they are gameplay, not decoration. They need items 1
and 2 first, so they come after them.

## 5. A release build and SD layout

The build still makes `fnia_test.nro` with a fixed pack path. A release script
that writes `fnia_nx.nro` plus the pack, with a short SD card section in the
README, makes the port easy to copy and share. This is small work and it
matches the goal: the user builds the NRO on their own machine.

## 6. A check on real hardware

Everything so far is checked in Eden only. A real Switch would show deko3d
differences that Eden hides, especially blending, texture limits and memory.
This matters most right after items 2 and 3.

## 7. A batch test runner

There are 30 auto-test builds, and each Eden run costs about 8 minutes. A small
script that builds and captures each test in turn would make every later change
faster to check.

## Not worth doing

- The "both animatronics" light frame 5: the game can never show it, because
  Chica is checked first.
- The 34 empty sprite slots: no art exists in the exe.
- `obj_bonnie` and `obj_chica`: leftovers that are never placed in a room.
