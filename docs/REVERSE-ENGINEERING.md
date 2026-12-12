# Reverse engineering notes

This page lists what the original game does, read from the user's own
`five-nights-in-anime-v5.exe` (GameMaker 8.0). The exe is never in the repo.
The tools in `tools/extract` read it; the notes below come from the decompiled
object events and room data (`tools/extract/dump_gml.py` writes them as plain
`.gml` files into the ignored `.freebuff/gml` folder).

## What is in the data

| Item | Count | Notes |
| --- | --- | --- |
| Sprites | 67 of 101 | 34 sprite slots are empty in the exe (see Gaps) |
| Backgrounds | 8 | |
| Sounds | 32 | WAV, not played yet |
| Objects | 85 | 15 run in the port |
| Rooms | 12 | game rooms 800x360, menu rooms 510x360 |
| Fonts | - | default font is drawn as 5x7 digits in the port |

## Rooms and flow

The game opens on the disclaimer, as the original does:

`rm_disclaimer` (controls) -> `rm_information` (Rule 34 warning) -> `rm_menu`
-> NEW GAME -> `rm_newspaperintro` (HELP WANTED) -> `rm_game` (night 1) ->
`rm_game2` ... `rm_game5` (night 5) -> `rm_comeplete`. A scare goes to
`rm_gameover`.

The room jumps store a room id that is not the room's file position. The ids,
from `obj_towarning`, `obj_gotomenubutton`, `obj_newgame`, the night buttons
and the jumpscare alarms:

| Room | id | Reached from |
| --- | --- | --- |
| rm_disclaimer | 10 | start room (first entry of the room order) |
| rm_information | 7 | obj_towarning (disclaimer CONTINUE) |
| rm_menu | 2 | obj_gotomenubutton (warning CONTINUE), obj_gameoverfadetomenu |
| rm_newspaperintro | 8 | obj_newgame |
| rm_game (night 1) | 0 | obj_newspaperskip, obj_skipnewspaper |
| rm_game2 .. rm_game5 | 15 .. 18 | obj_night2..5, and obj_6am after 6 AM |
| rm_gameover | 6 | obj_jumpscare alarm[2] after 180 steps |
| rm_comeplete | 9 | obj_6am5 |

The room order in the exe is `[10, 7, 2, 8, 0, 15, 16, 17, 18, 6, 13, 9]`.
It matches the table above and confirms that 10 (the disclaimer) is the start
room. Id 13 is not present in the exe: `obj_chica` jumps there and the jump
does nothing.

Night rooms hold these animatronics. `rm_game` has no `obj_foxy`: Foxy starts
on night 2. The right hallway light shows `spr_officelights` frame 2 for Bonnie
at the door, frame 3 for Chica and frame 4 for Mangle (Chica is checked first,
so the "both" frame 5 never shows).

| Room | Controller | Bonnie | Chica | Foxy | Mangle | Golden Freddy | Spring Bonnie |
| --- | --- | --- | --- | --- | --- | --- | --- |
| rm_game | obj_controller | obj_bonnie2 | obj_chica2 | - | - | - | - |
| rm_game2 | obj_controller2 | obj_bonnie2 | obj_chica2 | yes | - | - | - |
| rm_game3 | obj_controller3 | obj_bonnie2 | obj_chica2 | yes | yes | - | - |
| rm_game4 | obj_controller4 | obj_bonnie2 | obj_chica2 | yes | yes | yes | - |
| rm_game5 | obj_controller5 | obj_bonnie2 | obj_chica2 | yes | yes | yes | yes |

`obj_bonnie` and `obj_chica` are never placed in a room. They are leftover
objects from an older build, and only they set `global.leftlightsbroken` and
`global.rightlightsbroken`. In the shipped game the hallway lights never break
from an animatronic.

## Global state

`obj_controller` (and its night copies) set these at Create:

- `global.area = spr_area_1a` - the camera image on the monitor.
- `global.cancloseleftdoor/rightdoor/ventdoor = 1`, `global.canopen... = 0`.
- `global.leftlights = 0`, `global.rightlights = 0`,
  `global.leftlightsbroken = 0`, `global.rightlightsbroken = 0`.
- `global.leftdoor = 0`, `global.rightdoor = 0`, `global.ventdoor = 0`.
- `global.poweruse` counts lit things: each door, each light and the monitor add
  one square, 0..4.
- `global.myimg` - frame of the current camera area image.
- `global.foxyalreadyran` - 0 not seen, 1 running, 2 done.
- `global.playleftdoorscaresound`, `global.playrightdoorscaresound` - one-shot
  flags for the door scare sound.

Create also makes the 13 `obj_mapcamera*` buttons and sets `obj_mapcamera1a.on = 1`.
`alarm[0] = 1900` then adds one hour: at `hours = 5` it makes `obj_6am`.

## Monitor (obj_camera and friends)

- Key 40 (down arrow) on any controller object: if no `obj_camera` and no
  `obj_powerout`, make `obj_camera` at the view origin.
- Create: `image_speed = 5`, `global.poweruse += 1`, play `snd_monitorup`.
- Step: while `pull = 0` and `image_index > 10.2`, switch to
  `spr_cameraforeground`, `image_speed = 0`, make `obj_cameraglitch`, stop
  `snd_energy`. So the monitor needs 3 steps to open (5 per step).
- Step: `offset` pans the area image by itself. `move = 0` moves it left by 1 per
  step until `offset < -180`, then `alarm[0] = 30` and `move = 2`. `move = 1`
  moves it right until `offset > 68`, then `alarm[1] = 30` and `move = 2`.
  The alarms set `move` to 1 and 0. `interruptedimg += 1` every step.
- Draw: the area image at `x-184-offset, y` with frame `global.myimg`; if
  `global.area = spr_interrupted`, the static frames `spr_interrupted` at
  `interruptedimg` instead. Then `spr_cameraforeground`, then `spr_map` at
  `view + (256,192)`.
- Down arrow or `event_user(0)` closes it: `sprite_index = spr_camera`,
  `image_index = 10.2`, `image_speed = -0.5`, `pull = 1`, `global.poweruse -= 1`.
  The instance is destroyed when `image_index < 0` (21 steps). When an
  animatronic waits at a door, closing the monitor makes the jumpscare.
- `obj_cameraglitch`: `image_speed = 0.8`, drawn over the view (512x384), it
  destroys itself when `image_index > 2.5`.
- `obj_powerout` also pulls the monitor down (`image_speed = -1`).

### Camera buttons

`obj_mapcamera*` Create sets `x = view_xview[0] + dx`, `y = view_yview[0] + dy`,
`myarea = spr_area_*`, `broken = 0`. A click sets `global.area = myarea`, clears
every `on`, sets its own `on = 1`, makes a glitch and plays `snd_cameraswap`.
Each Step picks `global.myimg` from the animatronic rooms (below) and sets
`area = spr_interrupted` while `broken = 1`. Draw: `spr_square` frame `on`, then
`spr_cameras` frame N.

| Object | x,y | spr_cameras frame | myimg rule |
| --- | --- | --- | --- |
| 1a | 304,180 | 0 | Bonnie/Chica at room 0 -> 0, one of them -> 1/2, both -> 3 |
| 1b | 296,208 | 1 | both not room 1 -> 0, Bonnie -> 1, Chica -> 2, both -> 3 |
| 2a | 304,308 | 2 | Bonnie at 3 -> 2, lights on -> 1, else 0 |
| 2b | 304,328 | 3 | Bonnie at 4 -> 1, else 0 |
| 2c | 276,248 | 7 | Foxy room 0..3 -> 0..3 |
| 2d | 428,272 | 9 | Mangle room 0..5 -> 0..5 |
| 4a | 360,308 | 12 | Chica at 3 -> 1, else 0 |
| 4b | 360,328 | 13 | Chica at 4 -> 1, else 0 |
| 5 | 240,224 | 10 | Bonnie at 2 -> 1, else 0 |
| 7 | 412,224 | 6 | Chica at 2 -> 1, else 0 |
| 8 | 260,310 | 8 | lights on: Golden/Spring room 0 -> 1, Golden != 0 -> 2, Golden != 1 -> 3, Spring != 0 -> 4/5/6 |
| 9 | 390,288 | 10 | Spring room 1,2,3,4 -> frames 1,2,4,3, else 0 |
| 10 | 330,285 | 11 | Spring room 5 -> 1, else 0 |

`obj_mapcamera2a` has `showlights` toggled by alarm[1] = 5 first, then
`15 + random(15)` on, `10` off. While `showlights = 1` and Bonnie is at room 3,
`global.myimg = 2`, else 1; with the lights off it is 0. Area 8 has the same
kind of flicker.

`obj_mapcamera2a` also makes `obj_foxyrunning` when the area is on, not broken,
`global.foxyalreadyran = 0` and Foxy is at room 3. That object sets
`global.foxyalreadyran = 1`, plays `snd_foxyrunning` and, when Foxy is at room 3,
sets `obj_foxy.movetime = 150`. It animates `foxyrunninganimation` by 0.4 up to
12 frames, then sets `global.foxyalreadyran = 2` and destroys itself. The camera
draws `spr_area_2a_foxyrunning` at that frame while `foxyalreadyran != 2`.

## Animatronics

Every animatronic counts down `movetime` (or `backtimer` when `goingback = 1`)
and moves one room per hit. A move that happens while its camera is on sets
`broken = 1` and `alarm[0] = 150` on that camera, which shows static for 150
steps. Room 5 means the office door, room 6 means the player cannot use that
door or light, and the next move is the scare.

### Bonnie (obj_bonnie2, left door)

- Create: `mybacktimer = 125 + random(250)`, `mymovetime = 260 + random(785)`,
  `movetime = 450 + random(1000)`.
- Path: 0 stage -> 1 dining -> 2 backstage / 3 west hall 1 / 4 west hall 2
  (`choose(2,3,4)`); from 2 back to 1/3/4; 3 -> 4; 4 -> 5 door; 5 -> 6 scare.
- From room 4 the next wait is `90 + random(200)`.
- Arriving at 5 sets `global.playleftdoorscaresound = 1`.
- `obj_doors` dir 0: while the door is closing or closed it sets
  `obj_bonnie2.goingback = (myroom = 5)`. Leaving sets room 1.
- `obj_buttons_light` dir 0 exits while `obj_bonnie2.myroom = 6`.
- `obj_buttons_doors` exits while `obj_camera` exists.

### Chica (obj_chica2, right door)

- Create: `mybacktimer = 250 + random(500)`, `mymovetime = 280 + random(720)`,
  `movetime = 800 + random(1500)`.
- Path: 0 -> 1 -> 2 restrooms -> 3 east hall 1 -> 4 east hall 2 -> 5 -> 6.
- From room 4 the next wait is `50 + random(130)`.
- Arriving at 5 sets `global.playrightdoorscaresound = 1`.

### Foxy (obj_foxy, left door)

- Create: `mybacktimer = 5 + random(20)`, `mymovetime = 435 + random(680)`,
  `movetime = 545 + random(1050)`, `alarm[0] = 150`.
- Path: 0 -> 1 -> 2 -> 3 west hall; at 2 the next wait is `200 + random(400)`.
- At 3 it moves to 4 and jumpscares at once when `global.leftdoor = 0`.
- At 4 a closed door waits `backtimer` then goes back to 0 with
  `global.foxyalreadyran = 0`; `obj_doors` sets `goingback` there, and a door that
  finishes opening starts the scare.

### Mangle (obj_mangle, right door)

- Create: `mybacktimer = 275 + random(650)`, `mymovetime = 160 + random(600)`,
  `movetime = 630 + random(900)`.
- Path: 0 -> 1 (curtains) -> `choose(2,0)`; from 2 -> `choose(1,3)`; 3 -> 4; 4 -> 5
  office; 5 -> 6 scare. From room 4 the next wait is `35 + random(75)`.
- Arriving at 5 sets `global.playrightdoorscaresound = 1`.
- A closed right door sets `obj_mangle.goingback`; it leaves to room 0.

### Golden Freddy (obj_goldenfreddy, office chair)

- Create: `mybacktimer = 25 + random(40)`, `mymovetime = 50 + random(2850)`,
  `movetime = 50 + random(2000)`.
- Path: 0 -> 1 (eyes open) -> 2 gone -> 3 in the office (`snd_office_goldenfreddy`);
  from 2 the next wait is `20 + random(20)`; 3 -> 4 scare.
- `obj_office_goldenfreddy` fades in (`image_alpha += 0.01`) and draws
  `spr_office_goldenfreddy` while `myroom = 3`. Pressing the down arrow (monitor)
  sets `goingback = 1` when it is in the office, so it leaves after
  `backtimer`.

### Spring Bonnie (obj_springbonnie, vent)

- Create: `mybacktimer = 5 + random(5)`, `mymovetime = 95 + random(425)`,
  `movetime = 50 + random(180)`.
- Path: 0 -> 1 -> 2 -> 3 (with puppet) -> 4 -> 5 vent -> 6 -> 7 scare.
- From room 5 the next wait is `40 + random(80)`.
- `obj_button_vent` sets `obj_springbonnie.goingback = 1` while its vent door is
  closed at room 5; it leaves to room 1.

## Doors

- `obj_doors` has `image_speed = 0`, `image_index` 0 open .. 8 closed.
  Closing: speed 0.8 until `image_index > 8.5`, then it snaps to 8 and sets
  `global.canopenleftdoor/rightdoor = 1`.
  Opening: speed -0.8 until `image_index < 0`, then it snaps to 0, sets
  `global.canclose... = 1` and clears `global.canopen...`.
- Dir 0 (left) adds the Foxy check on a finished opening.
- `obj_buttons_doors` (dir 0/1) and `obj_button_vent` (dir 2) do nothing while
  `obj_camera` exists. They only act on a settled door, and they set the
  `global.*door` and `global.can*` values.

## Shell

Every screen is a 510x360 room. A mouse click is the only input; the port uses
the cursor and A for it.

- `rm_disclaimer`: `bg_disclaimer` and `obj_towarning`
  (`spri_gotomenubutton` at 320,304). A click jumps to `rm_information`.
- `rm_information`: `bg_information` (the Rule 34 warning) and
  `obj_gotomenubutton` (`spri_gotomenubutton` at 176,288). A click jumps to
  `rm_menu`.
- `rm_menu`: `back_menu`, `obj_newgame` (`spr_newgame` at -48,224),
  `obj_night2`..`5` (`spr_night2`..`5` at -48,240..288),
  `obj_fullscreenbutton` (`spr_fullscreen` at -16,192), `obj_menustatic`
  (a 6-frame noise sprite at depth 0, created last, so it draws over the
  buttons; its transparency is in the art, not `image_alpha`) and
  `obj_menumusic`. The buttons hang 48 pixels off the left edge, so the game
  itself clips their first 48 pixels.
- `rm_newspaperintro`: `bg_newspaperintro` (HELP WANTED) and
  `obj_skipnewspaper` (`spr_continue` at 336,320). `obj_newspaperskip`
  alarm[0] = 560 steps jumps to room 0 on its own; a click does the same.
- `rm_gameover`: `bg_gameover` (Night Guard killed!), `obj_skipgameover`
  (`spr_continue` at 336,320, action_restart_game) and
  `obj_gameoverfadetomenu` (alarm[0] = 600, then room 2). The CONTINUE button
  restarts the game at `rm_disclaimer`, so it shows the two disclaimer screens.
  The 600-step alarm goes to the menu. The port reads and drops pad presses in
  the non-play states, so a press made during a scare does not count as a
  click on the newspaper.
- `rm_comeplete`: ending art.
- Phone calls: `obj_phonecall1`..`5`, stopped by `obj_stopaphonecall`.
- `obj_mutecallbutton`: draws `spr_mutecallbutton` (175x50) at view + (16,16),
  `alarm[0] = 1500`. A right click stops `snd_phonecall1`..`5` and destroys the
  button. The port uses a touch on the icon.

## Sound

32 WAV files. The play-sound actions store the sound table index, and the table
has four empty slots at the start (deleted sounds). An action index of 19 is
list entry 15, `snd_phonecall1`. The `snd_*` names in the GML are the reliable
part; the port looks up sounds by name.

| Sound | Where |
| --- | --- |
| `snd_ambience`, `snd_energy` | `obj_controller*` Create: both loop |
| `snd_phonecall1`..`5` | `obj_phonecall1`..`5` Create: one per night |
| `snd_monitorup`, `snd_monitordown`, `snd_energy` | `obj_camera` Create and keypress 40 |
| `snd_cameraswap` | every `obj_mapcamera*` click |
| `snd_static` | animatronic moves and camera breaks |
| `snd_door`, `snd_doorscare` | door buttons, light buttons |
| `snd_lights`, `snd_error` | light loop and blocked light |
| `snd_foxyrunning` | `obj_foxyrunning` Create |
| `snd_scream`, `snd_*jumpscare`, `snd_goldenfreddy_death` | scares |
| `snd_powerdown`, `snd_breathing`, `snd_menumusic` | `obj_powerout` |
| `snd_6am` | `obj_6am` Create, after `sound_stop_all` |
| `snd_menumusic`, `snd_endingmusic` | menu and ending rooms, looped |
| `snd_toreadormarch` | only stopped by `obj_powerout`, never started |
| `snd_foxydoormoan` | `obj_foxy` alarm[2] starts and stops it at once |
| `snd_freddybeepposter` | `obj_freddynosenoise` left click (poster) |

## Gaps and deviations

- 34 sprite slots are empty in the exe, so their art does not exist: `spr_camera`
  (the monitor sliding up), `spr_logo`, `spr_power` are among them. The game
  still runs because GameMaker draws nothing for a missing sprite; the monitor
  appears after `image_index > 10.2` with no art in between.
- `obj_menustatic` has no events: it is a plain sprite object at depth 0. Its
  noise is in the art's own alpha, and the port draws it over the menu buttons
  in the same order as `rm_menu` (last instance at depth 0).
- `obj_office_goldenfreddy` has no sprite; its Draw event draws
  `spr_office_goldenfreddy` at 0,0 while `obj_goldenfreddy.myroom = 3`. Its
  `image_alpha` goes up by 0.01, but the Draw event passes alpha 1, so the fade
  is unused in the game; the port draws it at alpha 1 too.
- `obj_6am` fades a black rectangle in with `alpha += 0.02` and draws the clock
  on top at full alpha. The port has one pre-built black quad per 1/64 of
alpha and picks the right one at draw time.
- The office has no mouse pointer; the port uses touches for the
  `obj_freddynosenoise` poster noses and the `obj_mutecallbutton` icon.
