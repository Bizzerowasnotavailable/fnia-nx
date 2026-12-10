# Five Nights in Anime v5: the executable format

These notes come from `five-nights-in-anime-v5.exe` (109524703 bytes). They
describe how the game data is stored and how `tools/extract` reads it.

## The engine

GameMaker 8.0, not 8.1. Proof: the runner's loader sequence sits at file offset
`0xA49BE` and matches the GM8.0 build, and the runner carries the window
`TBetaForm` with the caption `WARNING: GM8.0 RELEASE CANDIDATE`.

## Layout of the file

| part | file offsets | content |
| --- | --- | --- |
| Delphi runner (PE image) | `0x0` – `0x1E1000` | win32 code, no game assets |
| game data header | `0x1E8480` | settings, embedded DirectX, key table |
| game data | `0x233FD5` – `0x68736DF` | 107214602 bytes, obfuscated |

The runner finds the header through a dword at file offset `0x144AC0`. Here it
is `0x1E8480`. The header starts with the runner's check value `0x12D591` and the
data version `0x320`.

## Header

```
u32 0x12D591           check value (the runner compares it)
u32 0x320              data version
u32 garbage_count      number of dwords to skip
...
```

After the two dwords the header holds:

1. `u32 len` + `len` bytes of zlib data: the game settings (fullscreen, vsync,
   colour depth, keys, loading bar, ...).
2. `u32 len` + name of the embedded DirectX DLL (`D3DX8.dll`).
3. `u32 len` + the DLL itself (267324 bytes here).
4. The two-pass obfuscation key table (see below).
5. `u32 size` of the obfuscated asset data, then the data.

## Removing the obfuscation

GameMaker 8.0 runs two passes over the asset data. Both run from the last byte
to the first byte, so the key table is not enough on its own.

Key table: 256 bytes. `swap[i]` gives the swap distance for byte position
`i mod 256`. `reverse[swap[i]] = i` builds the inverse.

Pass 1, position `i` counted from the end, `pos` = first byte of asset data,
`len` = data length, all values 8 bit:

```
for i in (pos+len) down to (pos+2):
    data[i-1] = reverse[data[i-1]] - (data[i-2] + (i - pos - 1))
```

Pass 2, same direction:

```
for i in (pos+len-1) down to pos:
    b = max(i - swap[(i - pos) & 0xFF], pos)
    swap data[i] and data[b]
```

`tools/extract/gm8.py` does this in about 35 seconds for the 107 MB block.

## Asset data

```
u32 garbage_dwords      then that many dwords of random bytes
u32 pro_flag            1 here
u32 game_id
u8[16] guid
```

Then the asset lists, in this order. Every list starts with a marker dword:

| marker | list |
| --- | --- |
| 700 | extensions |
| 800 | triggers |
| 800 | constants |
| 800 | sounds |
| 800 | sprites |
| 800 | backgrounds |
| 800 | paths |
| 800 | scripts |
| 800 | fonts |
| 800 | timelines |
| 800 | objects |
| 800 | rooms |
| - | `i32 last_instance_id`, `i32 last_tile_id` |
| 800 | included files |
| 800 | help dialog |
| 500 | action library init code |
| 700 | room order |

A list of assets is a count, then for each asset a `u32 length` and that many
bytes of zlib data.

Inside each zlib block: a `u32`. If it is 0 the asset is deleted, otherwise the
asset structure follows. GM8 writes deleted assets as the 12-byte zlib block
`78 9C 63 60 60 60 00 00 00 04 00 01`.

Strings are `u32 length` + bytes (`latin-1`).

## Asset structures

Only the fields the extractor keeps are listed. All integers are little endian.

**Sound**
`sound name`, `800`, `u32 kind`, `extension`, `source name`,
`u32 has_data` [ + `u32 len` + bytes ], `u32 effects`,
`f64 volume`, `f64 pan`, `u32 preload`.
The data is a complete WAV file.

**Sprite**
`name`, `800`, `i32 origin_x`, `i32 origin_y`, `u32 frame_count`,
then per frame: `800`, `u32 width`, `u32 height`, `u32 len`, BGRA bytes
(`width*height*4`).
Then `u32 per_frame_colliders`, then the collision maps: `800`, `u32 width`,
`u32 height`, `u32 bbox_left/right/bottom/top`, then `width*height` dwords
(1 = solid). One map, or one per frame.

The frame bytes are BGRA with premultiplied-free alpha; swapping R and B gives
the correct picture.

**Background**
`name`, `710`, `800`, `u32 width`, `u32 height`, then `u32 len` + BGRA bytes
when both sizes are non-zero.

**Path**
`name`, `530`, `u32 connection`, `u32 closed`, `u32 precision`,
`u32 point_count`, then per point `f64 x`, `f64 y`, `f64 speed`.

**Script**
`name`, `800`, `source code`.

**Font**
`name`, `800`, `system font name`, `u32 size`, `u32 bold`, `u32 italic`,
`u32 range_start`, `u32 range_end`, 0x600 dwords of glyph map
(x, y, width, height, cursor offset, cursor step for 256 chars),
`u32 map_width`, `u32 map_height`, `u32 len` + 8-bit alpha pixels.

**Timeline**
`name`, `500`, `u32 moment_count`, then per moment: `u32 step`,
`400`, `u32 action_count`, then the actions.

**Object**
`name`, `430`, `i32 sprite_index`, `u32 solid`, `u32 visible`, `i32 depth`,
`u32 persistent`, `i32 parent_index`, `i32 mask_index`, `u32 list_count` (11).
Then 12 event lists. Each list is a series of sub-events until a `-1` dword:
`i32 sub_index`, `400`, `u32 action_count`, then the actions.

**Action** (`440`)
`440`, `u32 lib_id`, `u32 action_id`, `u32 kind`, `u32 can_be_relative`,
`u32 is_condition`, `u32 applies_to_something`, `u32 execution_type`,
`function name`, `function code`, `u32 param_count`, `u32 8`,
8 dwords of parameter types, `i32 applies_to`, `u32 is_relative`, `u32 8`,
8 parameter strings, `u32 invert_condition`.

`execution_type`: 0 runs nothing, 1 calls the function, 2 runs the code field.

**Room**
`name`, `541`, `caption`, `u32 width`, `u32 height`, `u32 speed`,
`u32 persistent`, `u32 bg_colour`, `u32 clear_screen`, `creation code`,
`u32 background_count` + backgrounds (visible, foreground, index, x, y,
tile_x, tile_y, speed_x, speed_y, stretch),
`u32 views_enabled`, `u32 view_count` + views (visible, x, y, w, h, port x, y,
w, h, border x, y, speed x, y, target),
`u32 instance_count` + instances (x, y, object, id, code),
`u32 tile_count` + tiles (x, y, background, tile_x, tile_y, w, h, depth, id).

**Included file**
`800`, `file name`, `source path`, `u32 data_exists`, `u32 source_length`,
`u32 stored_in_gmk` [ + `u32 len` + bytes ], `u32 export_flag`,
`custom export path`, `u32 overwrite`, `u32 free_memory`, `u32 remove_at_end`.

**Extension**
`700`, `name`, `folder name`, `u32 file_count`, then per file:
`700`, `name`, `u32 kind`, `init code`, `final code`, functions, constants.
Functions: `700`, `name`, `external name`, `u32 convention`, `u32 id`,
`i32 arg_count`, 17 dwords of types, `u32 return_type`.
Constants: `700`, `name`, `value`.
After the files: `u32 contents_len` (including the next dword), `u32 seed`,
then obfuscated file data. Each data file is `u32 len` + zlib bytes.

The extension data uses a 512-byte substitution table built from `seed`
(two 16-bit halves). `tools/extract/gm8.py` implements it.

## What this game contains

| list | count |
| --- | --- |
| sprites | 67 (374 frames) |
| sounds | 32 |
| backgrounds | 8 |
| objects | 86 |
| rooms | 12 |
| scripts | 0 (all logic is in object events) |

The main room is `rm_game`, 800x360 at 30 steps per second. The game starts in
fullscreen at 1600x1200 with vsync on.
