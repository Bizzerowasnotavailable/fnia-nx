# JOURNEY

A log of the work on this project. Newest entry first.

## Sound, blending and a smaller pack, 2026-12-12

Worked through the roadmap in order.

**Sound.** `tools/extract/pack_sound.py` makes `snd.bin`: 32 sounds, mono
22050 Hz, each with its game volume applied (32.1 MB). `runtime/src/snd.c`
mixes them into one 48 kHz stereo voice with libnx `audren` and 24 game voices,
so a sound can overlap itself like `sound_play` does. Every sound call of the
game objects is wired. The play-sound actions use sound table indices with four
empty slots at the start, so action index 19 is `snd_phonecall1` (list entry
15); the names in the GML were the reliable part.

`audren` needs `audrenInitialize`, then `audrvCreate`, a first `audrvUpdate`,
`audrenStartAudioRenderer`, and only then `audrvVoiceInit`. The channel pool
counts one channel per voice, so a stereo voice needs `num_voices` of 2 or more.
Both mistakes cost one test run each.

**Blending.** The port never enabled blending: `DkColorState.blendEnableMask`
is 0 by default. It now binds a normal `src*a + dst*(1-a)` blend state and the
shader outputs the texture alpha instead of cutting it. The vertex format has a
fifth float for alpha, with 65 ready-made quads (0, 1/64 .. 64/64), so
`draw_set_alpha` needs no uniform. The 6 AM black fade and the menu noise now
work, and the soft sprite edges look right. The first attempt drew nothing
because the attribute state still listed two attributes, so the shader read
alpha 0 and discarded every pixel.

**Pack.** The pack stores every image zlib compressed (194 MB become 16.3 MB),
and the loader inflates into one 8 MB staging block and copies 8 MB at a time,
with one GPU wait per batch. 307 waits became 25, so Eden loads the pack in
seconds. The first compressed pack failed with error 24 because the builder
wrote the raw size in the compressed-size field.

**Shell objects.** `obj_phonecall1`..`5`, `obj_stopaphonecall`,
`obj_menumusic`, `obj_menustatic`, `obj_endingmusic`, `obj_endmusic` and
`obj_office_goldenfreddy` are in. The menu noise is a sprite with its own alpha,
so it just needed the blend state. Golden Freddy in the office is role 96 at
0,0, drawn while `myroom = 3`.

**Release and tests.** `scripts/build_release.sh` takes your exe, extracts,
builds both packs and `fnia_nx.nro`, and writes `build/release/sd`.
`scripts/test_all.sh` builds, deploys and (with `FNIA_EDEN`) runs and captures
the automatic tests one by one. `scripts/build_switch.sh` takes
`FNIA_NRO_NAME`, so both scripts share one build.

The menu buttons lost their text in the first build. A quad is 4 vertices of
20 bytes after the alpha attribute was added, but the vertex slots were still
64 bytes apart, so every quad overwrote the next one. The five night buttons
use the cropped quads, which were the worst hit. The slots are now 0x60 apart,
and the menu shows FULL SCREEN TOGGLE and NIGHT 1 to NIGHT 5 again.

The room buttons now need to be in view, like the mouse in the original. The
left buttons sit at x=4 and the right ones at x=748, so the player pans to a
side before the light or door key does anything. A door button also turns both
lights off, as its code does.

The office controls now use one key per action: A for the door on the side in
view, B for that light, X for the vent, L for the monitor, the right stick to
pan and the left stick for the camera map. The menu pointer is a 14 px square
with a black border and moves at half the old speed. A press of A moves the
disclaimer and warning on, and a touch on the menu clicks the button under the
finger. A door click now plays snd_door. The camera map has no pointer: the
left stick clicks the nearest camera in the pushed direction, one step per
push.

The menu pointer did not feel right at any speed, so it is gone. The main menu
now uses the D-pad: up and down move a white bar beside NIGHT 1..5, and A
starts the chosen night. A touch on a night still starts it. The office pans
with the right stick or the left.

The camera close ran at 0.5 frames per step, about 0.7 s. It now runs at 2.0,
so the monitor is gone in about 0.2 s. The seven Freddy poster noses (5x5
sprites) answer a touch within 16 px and play snd_freddybeepposter. The release
now takes the exe's 32x32 Freddy icon, scales it to 256x256 and embeds it in
the NRO with elf2nro --icon.

The last sound feature is in. `obj_mutecallbutton` draws
`spr_mutecallbutton` at view + (16,16), 175x50, and its `alarm[0] = 1500`
removes it after 50 s. A right click in the original stops the five phone
calls. The port adds the sprite as pack role 97, and a touch on the icon stops
the calls and removes the icon. The icon draws in the office only while the
monitor is down, so it does not cover the camera.

The game over room has two paths in the original. `obj_skipgameover` (the
CONTINUE button) runs `action_restart_game`, so it restarts the game at the
controls screen. `obj_gameoverfadetomenu` waits 600 steps and goes to the menu
(room 2). The port had both paths, but the night step only read the pad in the
play state. A button press during the jumpscare or the blackout stayed latched
and became a click on the newspaper, so the game over jumped to the controls
screen at once. The night step now reads and drops the pad in every state. The
newspaper auto-fade reaches the menu when the player does not click; CONTINUE
still restarts the game, as the original does.

The jumpscare review found two bugs. First, the scare switched to the static
sprite after one pass of the animation, and the static stopped on its last
frame. The original loops the scare sprite at image_speed 0.5 until alarm[2]
reaches 180. The port now loops the animation for the whole scare, then goes
to the game over. Second, the power-out scare set the jumpscare state without
setting the Freddy role, so the screen stayed black and then showed the
static. It now calls the jumpscare start, which sets spr_jumpscare_freddy and
plays snd_scream. The scream and the animatronic's own scare sound both play:
the log shows snd_scream then snd_chicajumpscare. The office buttons are now
limited to the play state, so a press during the blackout does nothing.

The building map was missing from the monitor. Its role (37) fell inside the
camera-area range, so the HUD list builder skipped it and the draw submitted an
empty list. The map now gets its own list and shows the white floor plan and
all camera buttons under the feed.

Checked in Eden: the menu with the noise overlay, the office with a light on,
the 6 AM fade at half alpha with the clock on top, Golden Freddy in the office,
the disclaimer after a 6 AM restart. Test builds 31 and 32 were added for the
fade and for Golden Freddy. The sound log shows the expected order: ambience
and fan loops, lights loop, `snd_6am` at 6 AM.

## Plan for the next features, 2026-12-11

Wrote `docs/ROADMAP.md`. The order: sound, alpha blending, pack size, the last
shell objects, a release build, a real hardware check, a batch test runner.
Sound and blending come first because they are the largest visible gaps and
many small objects depend on them.

## Nights 2 to 5, 2026-12-11

The night rooms differ only by their animatronics, so the port now starts a
night with the right set:

| Night | Room | Adds |
| --- | --- | --- |
| 1 | rm_game | Bonnie, Chica |
| 2 | rm_game2 | Foxy |
| 3 | rm_game3 | Mangle |
| 4 | rm_game4 | Golden Freddy, obj_office_goldenfreddy |
| 5 | rm_game5 | Spring Bonnie |

Night 1 has no `obj_foxy` at all, so Foxy now starts on night 2.

- Mangle follows `obj_mangle`: Mangle Cove 0..4, the office door at 5, the
  scare at 6. Every move breaks camera 2d. A closed right door sends it back to
  the cove. Its face is `spr_officelights` frame 4 on the right light.
- Golden Freddy follows `obj_goldenfreddy`: closet 0, eyes open 1, out 2,
  office 3, scare 4. Camera 8 breaks on every move.
- Spring Bonnie follows `obj_springbonnie`: spares and repairs 0..4, the vent
  5, the hugscare 6/7. Cameras 8, 9 and 10 break on the moves. A closed vent
  sends it back.
- `obj_camera` event_user(0) creates every matching jumpscare at once, so the
  last one created is the one on top. The port uses that order: Spring Bonnie,
  Foxy, Golden Freddy, Mangle, Chica, Bonnie.
- 6 AM: `obj_6am` saves and calls `restart_game`, so the game goes back to the
  controls screen. `obj_6am5` goes to room 9 instead, the demo complete screen.
- The jumpscares add 95 frames, so the pack limit is now 320 images and the
  data block is 24 KB. The pack is 194 MB.

## Menus and the real room flow, 2026-12-11

The room jumps in the exe use a room id, not the room's position in the file.
The room order list `[10, 7, 2, 8, 0, 15, 16, 17, 18, 6, 13, 9]` gives the ids,
and the real game follows it exactly:

- `rm_disclaimer` (id 10) is the start room: the controls screen.
- CONTINUE goes to `rm_information` (7), the Rule 34 warning.
- CONTINUE goes to `rm_menu` (2). NEW GAME is room 8, `rm_newspaperintro`
  (the HELP WANTED newspaper). It auto-advances after 560 steps or on a click
  to `rm_game` (0), night 1.
- NIGHT 2..5 are rooms 15..18 (`rm_game2`..`5`). Night 1's `obj_6am` also
  goes to room 15.
- A jumpscare's `alarm[2] = 180` goes to `rm_gameover` (6). Its CONTINUE is
  `action_restart_game`; after 600 steps `obj_gameoverfadetomenu` fades to the
  menu.

This matches the original screens. The exe was opened and clicked through to
confirm: the game starts on the controls screen, and the first menu button
opens the HELP WANTED newspaper.

The port now has five scenes: disclaimer, warning, menu, newspaper and night.
The stick moves the game's mouse pointer and A clicks. The menu buttons are
real: their first 48 pixels hang off the left edge of the 510-wide room, so the
port crops them the same way. The newspaper auto-advance and the game-over
timer are wired. The menu noise overlay (`obj_menustatic`, 12% alpha) is skipped
because the port has no blending.

The extraction wrote every sprite under its name, and sprite names repeat in
the exe (`spr_newgame` at 61 and 94, `spr_night2` at 79 and 81, ...), so the
files overwrote each other. Every sprite now has its table index in the folder
name. The original menu labels the first button NIGHT 1, so the port uses that
art for `obj_newgame`.

## Reverse engineering, 2026-12-11

The whole data set is now read: every object event, every room and every
sprite slot. `docs/REVERSE-ENGINEERING.md` lists the findings, and
`tools/extract/dump_gml.py` writes the decompiled events as plain text for
reading. The notes found that:

- Night 1 runs `obj_bonnie2` and `obj_chica2`. `obj_bonnie` and `obj_chica` are
  never placed in a room, so the port now uses the real ones with their real
  timers and paths.
- 34 of the 101 sprite slots in the exe are empty: `spr_camera`, `spr_logo`,
  `spr_power` and the menu art have no data. The game itself draws nothing for
  them.
- The monitor is `obj_camera` plus 13 `obj_mapcamera*` buttons. The area images
  are 800 wide and the 512-wide view shows a moving window of them.

## Cameras

- Down arrow on the controller makes `obj_camera`; `image_index` climbs by 5 a
  step and the monitor shows at `image_index > 10.2`. Down again pulls it down
  at 0.5 a step, and a scare when an animatronic waits at a door.
- The area image pans by itself: `offset` runs from 0 to -180, waits 30, runs to
  68, waits 30, and repeats. The view samples the 800-wide picture at
  `u = (184 + offset) / 800`.
- A camera the animatronics move away from breaks for 150 steps and shows
  `spr_interrupted` static.
- The map and its 13 buttons sit at the real positions, `on` shows the selected
  button, and a click makes `obj_cameraglitch`.
- The left stick moves a cursor on the map and A clicks it. The original uses
  the mouse for this.
- `obj_mapcamera2a` also makes `obj_foxyrunning`: Foxy runs past the camera and
  its `movetime` drops to 150.

Seen in Eden with test 18: camera 1a fills the view, the 13 map buttons are in
place, the selected button is lit and the clock draws over the monitor, as the
real `obj_hours` Draw event does. Test 19 (camera 2a with the lights on) and
test 20 (a broken camera) are built but not seen yet. `Eden` sometimes shows a
black window after many restarts; a fresh start fixes it.

`.freebuff/cam_preview.py` composes the same camera view on the CPU, which
checks the UV window math without the emulator.

## Progress report, 2026-12-10

How much of the game code runs today. Bar length is the part that works.

```
System                        Source                         Progress
----------------------------  -----------------------------  ---------------------
Extract exe -> assets          gm8.py, extract.py             ██████████ 100%
Switch build + deko3d render   gfx.cpp, build_switch.sh       ██████████ 100%
View, pan, HUD placement       obj_slidingmovement, rooms     ██████████ 100%
Doors, lights, vent, gates     obj_doors, obj_buttons_*       ██████████ 100%
Power, use, drain              obj_power                      ██████████ 100%
Hours and 6 AM                 obj_hours, obj_6am             █████████░  90%
Power-out and scare chain      obj_powerout, obj_jumpscare    █████████░  90%
Foxy                          obj_foxy, obj_doors            ██████████ 100%
Cameras and map                obj_camera, obj_mapcamera*     █████████░  90%
Mangle, Golden, Spring        obj_mangle, obj_goldenfreddy   ░░░░░░░░░░   0%
Sound                          snd_* (32 files)               ░░░░░░░░░░   0%
Menus, nights, game over       rm_menu, obj_gameover*         ░░░░░░░░░░   0%
----------------------------  -----------------------------  ---------------------
Animatronics                  6 objects                      █████░░░░░  50%
All game objects              86 objects                     ███░░░░░░░  36%
```

Missing from the 90% rows: the black fade of `obj_6am` (`alpha += 0.02`) and
the fade of `obj_powerout`. Both need alpha blending, and Eden drew black
frames when blending was on.

Objects that run: `obj_controller` (hours and light draw), `obj_slidingmovement`,
`obj_doors`, `obj_buttons_doors`, `obj_buttons_light`, `obj_button_vent`,
`obj_door_vent`, `obj_power`, `obj_hours`, `obj_powerout`, `obj_6am`,
`obj_jumpscare`, `obj_bonnie2`, `obj_chica2`, `obj_foxy`, `obj_camera`,
`obj_cameraglitch`, `obj_foxyrunning` and the 13 `obj_mapcamera*` buttons. That
is 31 of 86. Many of the 86 are per-night copies (`obj_controller2` to `5`,
`obj_6am2` to `5`), so the real share of play logic is higher than 36%.

## Day 2, 2026-12-10

### Goal for today

Get the game data out of the executable.

### Done

**The game data is out.** `tools/extract` decrypts the data block and writes
every asset: 67 sprites (374 frames), 32 sounds, 8 backgrounds, 86 objects,
12 rooms, 0 scripts. I opened one extracted sprite (`spr_area_1a`, 800x360) and
it shows the three animatronics from the game. One sound (`snd_cameraswap`) is a
valid 22050 Hz mono 16-bit WAV.

### The runner does start, and it does load the game

Day 1 said the runner stalled. That was wrong.

- The window list on a run shows `TRunnerForm` at 1600x1200 and working set
  around 690 MB after 8 seconds, so the game loads all its data.
- The earlier "no window" result came from reading the process too early and
  from only looking for visible windows in the first seconds.

### The obfuscation is the normal GameMaker 8.0 one

- Not a third-party protector. The exe is a standard GM8.0 build: the loader
  sequence at file offset `0xA49BE` matches GM8.0, and the runner contains the
  GM8.0 beta window (`WARNING: GM8.0 RELEASE CANDIDATE`).
- Header at `0x1E8480`, found through a dword at file offset `0x144AC0`.
  Check value `0x12D591`, data version `0x320`.
- The asset block is 107,214,602 bytes at `0x233FD5`.
- Two passes remove the obfuscation: a byte substitution from a 256-byte table
  and a byte swap, both from the end of the block backwards. About 33 seconds
  in Python for the full block.
- The algorithm and the whole asset layout are written down in `docs/format.md`.

### Why the first attempt failed

My first decrypt script used the GameMaker 8.1 cipher. This game is 8.0, which
uses a different scheme. The 8.1 checks found no magic value, and the 8.0 check
then matched at the first offset it tries.

### Data found

- Settings: fullscreen, 1600x1200, colour depth 32-bit, vsync on, Esc ends the
  game.
- The data holds 32 WAV sounds, the largest is 20 MB (`snd_ambience`).
- All game logic is in object events (drag-and-drop actions), not in scripts.
- Main room `rm_game` is 800x360 at 30 steps per second.

### Tools added

- `tools/extract/gm8.py`: PE check, decryption, and readers for every asset
  list.
- `tools/extract/extract.py`: CLI that writes PNG, WAV, GML and JSON files plus
  `manifest.json`.
- `docs/format.md`: the format notes.

Run:

```
python tools/extract/extract.py five-nights-in-anime-v5.exe extracted
```

### First working office logic

Not a GML VM yet. The pack now says which instance is what: role 1 left door,
2 right door, 3 left door button, 4 right door button. The packer sets the role
from the object name and `dir` value in the instance creation code.

The runtime drives those roles with the real values from `obj_doors`:
9 frames, `image_speed = 0.8`, `image_index` moves 0..8 and clamps. `L` and `R`
on the pad set the door target; the door steps toward it at room speed (30 Hz)
and the button shows its pressed frame while the door is not open. `+` quits.

Door buttons: real frames from `obj_buttons_doors`, left 0 open / 1 closed,
right 2 open / 3 closed. Setting frame 2 on both buttons was the mirror-like
bug; every button now uses its own pair.

Input loss: `padGetButtonsDown` clears each frame, so a press that landed
between two room steps was dropped. `stage.c` now latches presses until the
logic takes them with `nx_buttons()`.

Eden verification, test build with `FNIA_AUTO_TEST=1` (toggles on a timer):
31 door toggles logged, left door closed with a green button, right door open
with a red button, closed frame 8 art matches `spr_doors/8.png`. Normal build
rebuilt after, no auto toggles.

`keyboard_enabled` in Eden's config resets to false at every start, so key
presses did not reach the game; the pad path is still waiting for a real test.

### Animatronics: Bonnie

From `obj_bonnie`:

- Create: `mybacktimer = 60 + random(100)`, `mymovetime = 200 + random(200)`,
  `movetime` the same as `mymovetime`, `myroom = 0`.
- Step: `movetime -= 1` (or `backtimer -= 1` when `goingback`). At `movetime < 0`
  it moves: 0 -> 1, 1 -> 2 or 3, 2 -> 1 or 3, 3 -> 4, 4 -> 5 (office door),
  5 -> 6, and at 6 it jumpscares with `spr_jumpscare_bonnie`.
- `obj_doors`: while the left door is closing or closed it sets
  `obj_bonnie.goingback = (myroom = 5)`. `backtimer < 0` sends it back to the
  dining area (`myroom = 1`).
- The runtime latches `goingback` once the door is closed with Bonnie at
  myroom 5, and clears it when it leaves. So closing the door while it waits at
  the door always makes it retreat.
- `obj_buttons_light`: Bonnie at `myroom = 6` blocks the left light (error sound).
- `obj_buttons_doors`: a door only closes when fully open and only opens when
  fully closed.

Runtime: `g_bonnie` with the same fields, door gates `g_left_can_close` /
`g_left_can_open`, light blocked at myroom 6, and role 19 draws the Bonnie
jumpscare at view size. Tests: 8 (door open -> jumpscare), 9 (hold a Bonnie
scare frame), 10 (door closed -> Bonnie leaves).

From `obj_chica` (right door):

- Create: `mybacktimer = 200 + random(425)`, `mymovetime = 300 + random(450)`,
  `movetime = 300 + random(300)`.
- Path: 0 stage -> 1 dining -> 2 restrooms -> 3 east hall 1 -> 4 east hall 2 ->
  5 office door -> 6 -> jumpscare with `spr_jumpscare_chica` (10 frames).
- `obj_doors` with `dir = 1`: while the right door is closing or closed it sets
  `obj_chica2.goingback = (myroom = 5)`. `backtimer < 0` sends it to the dining
  area. The right light breaks if it is on when Chica reaches myroom 4.
- `obj_buttons_light`: Chica at `myroom = 6` blocks the right light.

Runtime: `g_chica`, `g_right_door_closed`, `g_right_can_close` /
`g_right_can_open`, `g_right_light_broken`. Role 20 draws the Chica jumpscare.
The scare length comes from the sprite frame count. Tests: 11 (door open ->
jumpscare), 12 (door closes while Chica waits -> it leaves), 13 (hold a Chica
scare frame).

From `obj_foxy` (Pirate Cove, left door):

- Create: `mybacktimer = 5 + random(20)`, `mymovetime = 435 + random(680)`,
  `movetime = 545 + random(1050)`, `myroom = 0`, `alarm[0] = 150` (door knock).
- Step: 0 -> 1 -> 2 -> 3 (west hall). At 2 the next wait becomes
  `200 + random(400)`. At 3 it jumpscares at once if `global.leftdoor = 0`, then
  goes to 4. At 4 a closed door makes it wait `backtimer` (5 to 25 steps) and go
  back to 0, with `global.foxyalreadyran = 0`.
- `obj_doors` dir 0: while the left door is closing or closed it sets
  `obj_foxy.goingback = (myroom = 4)`. When the door finishes opening and
  `goingback = 1`, it creates the Foxy jumpscare.
- `obj_foxyrunning` sets `obj_foxy.movetime = 150` when the player sees it on the
  west hall camera. That needs the camera system, so it is not wired yet.

Runtime: `g_foxy`, `g_left_door_opening`, role 21 for `spr_jumpscare_foxy`.
The scare starts either from room 3 with the door open, or when the player opens
it while Foxy waits at room 4. Tests: 14 (closed door -> leaves), 15 (door opens
-> scare), 16 (hold a Foxy scare frame), 17 (room 3 with the door open -> scare).

One fix: the Create calls now run before the test block, so tests set exact
timers instead of overwriting them.

Not done yet: Mangle, Golden Freddy, Spring Bonnie, `obj_foxyrunning` (needs
cameras), the camera system and `obj_camera` logic.

### Power out and 6 AM

From the real code:

- `obj_power` Step: `mypowercounter < 1` destroys the doors, buttons and vent and
  creates `obj_powerout`.
- `obj_powerout` Create: `alarm[0] = 700`, `alarm[2] = 900`, doors open at
  -0.4, lights off. Alarm 0 shows frame 1, alarm 1 flickers back to frame 0,
  alarm 2 shows frame 2, alarm 3 (200 + random(200)) starts the Freddy jumpscare.
- `obj_controller` alarm: `if hours = 5` creates `obj_6am`.
- `obj_6am`: `myimg` steps 0..10 every 6 steps, frame 11 is the AM label; the
  Draw event also fades a black rectangle with `alpha += 0.02`.

Runtime states: PLAY, POWEROUT, SIXAM, JUMPSCARE. The power-out overlay is
`spr_office_nopower` (3 frames), the ending is `spr_6am` (12 frames), the
jumpscare is `spr_jumpscare_freddy` (9 frames).

`obj_jumpscare` ends with `sprite_index = spr_interrupted` (6 frames of TV
static, 512x384). The runtime switches to an INTERRUPTED state after the last
jumpscare frame and plays those frames at half speed.

The game view is 512x360, not the whole room. `rm_game` has room 800x360 and view
0 of 512x360 with port 512x360, following object 10 (`obj_slidingmovement`).

`obj_slidingmovement` Step pans the view: `x += 20` when the mouse is at the
right edge, `x -= 20` at the left edge, else `x = view_xview[0] + 256`. It exits
while `obj_camera` or `obj_jumpscare` exists. So the office is wider than the
screen and the player pans it.

The runtime now draws the 512x360 view, scaled by 2 to 1024x720 and centred,
with black bars on the sides. Room sprites have one set of draw lists per
camera step (0, 20, ..., 280 and 288); the HUD stays fixed to the view. The left
stick pans, like the mouse in the original.

The view is 1.42:1, not 4:3. The jumpscare art is 512x360 and fills the view.
The ending art is 512x384, so its last 24 px fall below the view, as in the
game.

Stretching the art to the room width was tried first; it looked zoomed.

The black fade of `obj_6am` is not drawn: the renderer has no alpha blending
(the fragment shader only discards), so the room stays visible behind the
6 AM text. That is the one visual part still missing.

Role mask bug: roles above 15 wrapped, so role 17 read as 1 and the jumpscare
was drawn as a door. The mask is now 0x1F.

### Power and hour counter

From the real code:

- `obj_power` Create: `mypowercounter = 100`.
- `obj_power` Step: `global.poweruse` clamps to 4, then drains `mypower` by
  0.002 / 0.009 / 0.016 / 0.022 / 0.028 per step for poweruse 0..4. When
  `mypower < 0`, the counter drops by one and `mypower = 1`.
- `obj_power` Draw: counter text at (44,300), `spr_poweruse` frame `poweruse`
  at (44,324).
- `obj_controller` alarm[0] = 1900 steps, then `hours += 1`; `obj_hours` draws
  `spr_hours` frame `hours` at (440,48) and frame 7 (the AM label) at (460,48).

Doors, lights and the vent add 1 to `poweruse` when they turn on and subtract 1
when they turn off, as their GML does.

The counter text uses the game's default font, which is not in the data, so the
runtime draws it with a small built-in 5x7 digit table and a 1x1 white image
from the pack. That is a renderer detail, not game logic.

Eden log: `power 99` after 16 s at poweruse 0, `hour 1` after 63 s. Shot shows
`95`, the green power bar and `1 AM`.

### Vent button

`obj_button_vent` (role 10, sprite `spr_buttonvent`, frames 2 open / 3 closed)
toggles `obj_door_vent` (role 9). The vent door steps 0..8 at 0.8 and clamps at 8,
not at its last frame (13 frames exist). `X` presses it, and like the door
buttons it turns both hallway lights off.

The vent door art is empty in the game data: every `spr_vent` frame is a blank
silhouette (frame 8 is fully transparent). The button changes frame, the door
stays invisible, which is what the data says.

### Hallway lights

`obj_controller` draws the hallway lights in its Draw event with
`spr_officelights` (frame 0 left, 1 right, 2 the Bonnie scare). The pack now
carries that overlay as two front instances (roles 5 and 6) that the runtime
only submits while the matching light is on.

Light buttons are `obj_buttons_light2` (roles 7 and 8), same frame layout as
the door buttons: 0/1 left, 2/3 right. `A` and `B` toggle them, a light turns
the other one off, and a door press clears both, which matches the GML.

The overlay must sit at `obj_controller`'s depth (2), not in front of everything:
`spr_officelights` is fully opaque, so a front overlay hid the door and light
buttons. Only frames 0 and 1 are packed; the rest is the Bonnie scare art.

Test build with `FNIA_AUTO_TEST=1`: log shows `left light 1` / `right light 1`
and the shots show the right hallway lit, then the left one, with both button
columns still visible.

### Second framebuffer back

Rendering works, so the swapchain has 2 images again (7.9 MB of framebuffers).
Each framebuffer has its own target list (bind + clear), and the frame loop
submits the list for the slot it acquired. Eden log: `swapchain 2 images`,
60 FPS, 16.67 ms frame time, room draws normally. Shot:
`.freebuff/shots/room_2fb.png`.

A screenshot cannot prove the absence of tearing; that needs motion on a real
display. Double buffering plus one present per frame is the condition for it.

### Create code drives the instance state

The right door was mirrored wrong. Cause: the packer applied every literal
assignment it found, including `image_xscale = -1` that sits inside
`if dir = 1`. Both doors got mirrored.

Fix: `literal_assignments` now understands `if dir = N` blocks, and the room
instance creation code runs before the Create event, as in GameMaker. The pack
now carries per instance: mirror flag, initial frame and `image_speed`.

Result: left door `dir = 0` not mirrored, right door `dir = 1` mirrored around
its origin (55,0), both at `image_speed = 0` so they stay closed until logic
opens them. Button lights start on their create-code frames.

### Animated room

Pack v4 stores every frame of every used sprite as its own image, and each
instance keeps a first image and a frame count. The runtime records one draw
list per instance per frame (58 lists for rm_game) and steps at room speed:
one step every 2 presents, so 30 Hz on a 60 Hz screen.

Verified in Eden: doors changed state, the button lights went from red to
green, and two screenshots one second apart differ in 12,620 pixels. Shot in
`.freebuff/shots/room_anim.png`.

### White sprite boxes: blending, not textures

Every sprite drew as a white or black box. Textures were fine: a readback with
`dkCmdBufCopyImageToBuffer` compared every byte and found 0 differences for all
7 images, and the pitch-linear padding change and the 2D-engine upload change
made no visible difference.

The real cause was blending. `DkColorState.blendEnableMask` is 0 by default, so
`bindBlendStates` did nothing and transparent pixels (white RGB with alpha 0)
drew opaque. Turning the mask on made Eden draw a fully black frame instead, so
the build now cuts transparent pixels in the fragment shader with `discard`
(`c.a < 0.5`). Hard edges, but correct.

Also learned: the earlier screenshots were of `fnia_test.nro`, not the new
builds, because Eden keeps the old file open. Testing now runs Eden directly
with `eden.exe <nro>` plus a window screenshot, so the result is real.

### Pack v3: real room from rm_game

The extractor now keeps the asset table index on every sprite, background and
object (`index`). Rooms refer to objects by that index, and the tables have
holes, so the list order was not enough.

`tools/extract/pack.py` takes a room name and writes: the first visible
background layer as image 0, one frame of every visible sprite the room uses,
and the instance list sorted back to front. `scripts/pack_preview.py` renders
the same pack on the PC with the same origin and depth rules.

rm_game: 7 images, 15 instances, pack 1,539,164 bytes. The preview shows the
office, closed doors, the button panels on both sides and the vent button.

### Pack v2: backdrop plus one animation

`tools/extract/pack.py` writes a pack of images: the first is the backdrop, the
rest are the frames of one animation. `runtime/src/pack.h` describes it; the
runtime uploads each image as its own texture and records one command list per
animation frame, so the frame loop only submits lists.

Scene: `bg_office` plus `spr_door_buttons` (4 frames, 46x124), sprite at 3x on
the left, alpha blended, stepped every 5 presents. Pack size 1,243,600 bytes.

Two writer bugs found by checking the pack by hand: records were 60 bytes in a
64-byte table, and the header was 12 bytes while offsets assumed 16. Both are
fixed, and every image offset is now checked to land inside the file.

Also: the build now writes to `build/fnia_test.new.nro` and moves it over
`build/fnia_test.nro` when that file is free. Eden keeps the NRO open while the
app runs, so a plain overwrite failed.

### Eden hangs in dkMemBlockCreate for sizes that are not page-aligned

The step log put every hang inside `dkMemBlockCreate`, never in the GPU copy or
the draw. The bad blocks were both 1,152,000 bytes, the size of the raw
800x360 RGBA image. Every block that worked was a multiple of 4096: 3,932,160
(one framebuffer), 32 KB (commands), 4096 (data), 8192 (shaders). The
block-linear texture block in the first try worked too, and that layout pads to
a page. The call does not return, so it is a wait, not an error.

Change: `make_block` rounds every size up to 4096 and logs both numbers. Memory
is also down to one framebuffer (about 5 MB in total) as a second precaution.

With that fixed, the app no longer froze and the error screen worked. It then
stopped on code 11: the pixel copy got a null pointer. The log showed
`pixels addr 0x0`. deko3d only maps a CPU address for memblocks that ask for
CPU access, so the texture block now has `DkMemBlockFlags_CpuUncached` too.
The rule on this project: page-aligned block sizes, and `CpuUncached` on every
block the CPU writes.

### The textured build did not start in Eden

The first textured NRO never reached a picture: Eden stayed on "Launching".
Two changes for the next try:

- The texture upload now uses the standard path: pixels go to a linear buffer,
the 2D engine copies them into a block-linear image (`DkImageFlags_Usage2DEngine`),
and the draw list invalidates the image and descriptor caches. A pitch-linear
texture was the likely cause of a GPU hang.
- The app writes `sdmc:/switch/fnia_nx/log.txt` at every step (one line per
step, file closed each time), so a hang shows the step that stopped. The file
is reset at start.

The NRO builds (249,856 bytes). The cause is not yet known, because Eden shows
no error.

### First game image on the Switch

Added the texture path: one extracted sprite frame goes to the SD card as
`stage1.bin` (`FNIA` magic, u32 width, height, format, then RGBA8 pixels), the
Rust code reads it, and `gfx.cpp` uploads it as a pitch-linear deko3d texture
and draws one quad. Shaders are GLSL, compiled by `uam` at build time and
embedded in the NRO as byte arrays.

Checked here: the pack is built from `spr_area_1a` (800x360, 1,152,016 bytes),
and `scripts/pack_to_png.py` turns it back into a PNG that shows the three
animatronics with correct colours, so the packer and the PNG decoder agree.
The NRO builds and the C/C++ symbols are unmangled. Not yet run on the Switch.

### Switch build works, and runs on hardware

The user started `build/fnia_test.nro` in the Eden emulator. It boots and shows
the colour cycle from the Rust frame loop. The button to quit was not tested.

### Switch build works

`bash scripts/build_switch.sh` now writes `build/fnia_test.nro` (225,280 bytes)
in 23 seconds from a clean tree.

- Target: `runtime/switch.json`, a custom target file. Rust has no prebuilt
  `core` for the Switch, so the build uses `-Z build-std=core`.
- Linker script: `runtime/switch.ld`, copied from libnx with its ISC notice.
- The linker is devkitA64 GCC. rustc does not link here: it builds
  `libfnia_core.a`, and the script links it with `main.c`, `gfx.c`, libnx and
  deko3d.
- `elf2nro` writes the NRO. The file starts with the `HOMEBREW` magic, and the
  ELF has `_start`, `main`, `nx_main` and the deko3d init code.
- deko3d calls live in C (`runtime/src/gfx.c`). The C headers define the maker
  structs exactly; writing them by hand in Rust would be guesswork.
- The screen shows colour cycles from a Rust frame loop. If deko3d fails, a
  console screen shows which step failed.

Two build problems had to be solved first:

1. This machine has no MSVC linker, so no native Rust binary can link. The
   build uses the `nightly-x86_64-pc-windows-gnu` host toolchain with rust-lld
   and rust-mingw, which links its helper programs without MSVC.
2. rustc passed `-nodefaultlibs` and devkitA64's `crt0.o` clashed with libnx's
   `_start`. Linking with GCC as the driver and `-nostartfiles` fixes this.

### Toolchain facts for the Switch build

- devkitPro is at `C:\devkitPro`. `libnx` has `deko3d.h`, `deko3d.hpp`,
  `libdeko3d.a`, and `elf2nro.exe` is in `C:\devkitPro\tools\bin`.
- `rustup target add aarch64-nintendo-switch-freestanding` fails: rustup has no
  prebuilt artifacts for that target. The Switch build needs a custom target
  file and `-Z build-std` with `rust-src`, on nightly.
- No MSVC linker on this machine, only Git's `link`, so native Windows Rust
  builds fail until a linker is set. The extractor is Python, so it is not
  affected.

### Next steps

1. Decide the runtime plan: write a GML runtime for this game, or port the
   existing open-source GM8 runtime (OpenGMK, Rust) to the Switch.
2. Set up the Rust Switch build: custom target, `-Z build-std`, NRO link
   script, then a deko3d window that shows one extracted sprite.
3. Data pack format for the SD card.
4. Ask the user to test the `.nro` in the Eden emulator before any push.

### Open questions

- The game draws with Direct3D 8 surfaces. A port must copy sprite tint, blend
  and speed behaviour exactly, or the jumpscares will look wrong.
- Objects reference sprites by index, so the pack must keep the original index
  order, including deleted slots.

## Day 1, 2026-12-09

### Goal for today

Set up the project, learn what the game is made with, and get the game data out
of the executable.

### Facts found about the executable

- Size: 109,524,703 bytes.
- Format: PE32, Intel i386, image base 0x400000.
- Sections: `.text`, `.itext`, `.data`, `.bss`, `.idata`, `.tls`, `.rdata`,
  `.reloc`, `.rsrc`.
- Last section ends at file offset `0x1e1000`. Everything after that is the game
  content.
- Imports: `ddraw.dll` (DirectDrawCreate), `d3d8.dll` (Direct3DCreate8),
  `winmm.dll` (mciSendString, joyGetPos, sndPlaySound), plus Delphi VCL
  libraries.
- The `.data` area holds the particle system names `ps_shape_diamond`,
  `ps_force_linear`, `ef_explosion`, `ef_ring`, `ef_snow`. These are GameMaker
  built-in constants.

### Engine: GameMaker 8.x

**Correction:** at first I reported Clickteam Fusion 2.5. That was wrong.
The evidence points to GameMaker 8.x, built as a Delphi program:

1. The particle system constants above belong to GameMaker.
2. The startup creates the folder `%TEMP%\gm_ttt_76323`. The `gm_ttt_` prefix is
   used by the GameMaker runner.
3. DirectDraw, Direct3D 8, `mciSendString` and joystick calls match the
   GameMaker 8 runner.
4. The window class `TApplication` is Delphi.

### The content is obfuscated

- The region from `0x1e1000` to the end of the file is 107 MB with entropy
  7.9998 bits per byte at every sample point.
- There is no readable data in it: no PNG files, no Ogg files, no RIFF files,
  only chance matches.
- The Clickteam chunk list magic (`PAME`, `PAMU`) is absent, so the Clickteam
  path does not apply.
- Conclusion: the runner decrypts this region while it runs. Day 2 showed this
  is the standard GameMaker 8.0 obfuscation.

### Memory dump attempts

We wrote a dumper that starts the game, then reads process memory.

- Run 1: no magic found. The scan code had a bug (null base address). Fixed.
- Run 2, scanning the game process and its children for 25 s: no `PAME` or
  `PAMU`, no readable assets.
- Run 3: the process started, then stopped using the CPU (0.05 s total), and
  only made a hidden `TApplication` window. No game window appeared in 20 s.
- Run 4: same result over 45 s. CPU stayed at 0.05 s. It created
  `%TEMP%\gm_ttt_76323` (empty) and wrote no game files.
- The game process was killed after each test. No process was left running.

Day 2 showed these runs were too short or read the wrong moment: the game does
start, and it does load its data.

### Other findings

- `gh` (GitHub CLI) is not installed.
- The Rust toolchain is nightly, but the Switch target
  (`aarch64-nintendo-switch-freestanding`) is not installed.
- devkitPro is installed at `C:\devkitPro`, with `libnx` present.
- Work scripts and test dumps live in `.freebuff/`, which is not part of the
  repository.

### Decisions made today

- The user has only this executable, so we must get the data from the running
  game. No `.dat`, no project file.
- The user approved the project start: repository scaffold, extractor tool, and
  Rust runtime core.
