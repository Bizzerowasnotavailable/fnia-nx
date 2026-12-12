# Roadmap

The port runs all five nights, the menus and the ending. This list is what is
left, in order of value.

## Done in this round

1. **Sound.** All 32 WAV files are in `snd.bin`, mixed by `runtime/src/snd.c`
   with libnx `audren`. Every `sound_play`, `sound_loop` and `sound_stop` call
   of the game objects is wired: ambience, fan, phone calls, doors, lights,
   static, running Foxy, the scare sounds, power-down, breathing, the 6 AM
   chime, the menu music and the ending music. The pack builder applies each
   sound's game volume, so the mixer has no gain table.
2. **Alpha blending.** The shader now outputs the texture alpha instead of
   cutting it, and deko3d blends with `src * a + dst * (1 - a)`. The 6 AM black
   fade, the menu noise overlay and the soft art edges work. Eden no longer
   draws black frames: the earlier problem was the blend state, not deko3d.
3. **Pack size and load time.** Images are zlib compressed in the pack: 194 MB
   becomes 16.3 MB. The runtime inflates each image and uploads the textures in
   8 MB batches with one GPU wait per batch (25 waits instead of 307), so the
   load is seconds, not minutes.
4. **The last shell pieces.** `obj_phonecall1`..`5`, `obj_stopaphonecall`,
   `obj_menumusic`, `obj_endingmusic`, `obj_endmusic`, `obj_menustatic` and
   `obj_office_goldenfreddy` are in. The phone calls also carry the rules of
   each night.
5. **A release build.** `scripts/build_release.sh` extracts your exe, builds
   both packs and `fnia_nx.nro`, and writes a ready SD card folder.
6. **The call mute.** `obj_mutecallbutton` draws its 175x50 icon at view +
   (16,16) for 1500 steps. A touch on the icon stops the five phone calls and
   removes the icon, like the original's right click.

## What is left

1. **A check on real hardware.** Everything so far is checked in Eden only. A
   real Switch would show deko3d differences that Eden hides: blending,
   texture limits and the 194 MB of texture memory. This is the one item that
   cannot be done without a Switch.
2. **A full test run.** `scripts/test_all.sh` builds, deploys and captures
   every automatic test in turn. It exists but has not been run for all 32
   tests, because each Eden run costs time.

## Not worth doing

- The "both animatronics" light frame 5: the game can never show it, because
  Chica is checked first.
- The 34 empty sprite slots: no art exists in the exe.
- `obj_bonnie` and `obj_chica`: leftovers that are never placed in a room.
- `snd_toreadormarch`: the game only stops it, never starts it.
- `snd_foxydoormoan`: `obj_foxy` starts and stops it in the same step, so it
  can never be heard.
- Save and load: `obj_6am` saves with a GameMaker save action, but the game
  never loads that file. There is nothing to restore.
