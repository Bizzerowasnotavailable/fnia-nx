"""Build a Switch pack for one room from extracted game data.

Usage:
    python tools/extract/pack.py extracted build/sd/switch/fnia_nx/pack.bin rm_game

The pack holds the room backdrop, every frame of every visible sprite the room
uses, and the instance list (position, depth, flip, initial frame, animation
speed). Instances are sorted back to front.

Instance settings come from the game's own CREATE code and the room's instance
creation code: literal assignments such as `dir = 1` and `image_xscale = -1`
are applied, because those are fixed values the game sets once at creation.

Pack layout (little endian):
    "FNIA" | u32 version (5) | u32 image count | u32 instance count
    | u32 room width | u32 room height
    images, 64 bytes each:
      char name[44] | u32 width | u32 height | u32 data offset | u32 origin_x | u32 origin_y
    instances, 32 bytes each:
      u32 first image | u32 frame count | i32 x | i32 y | i32 depth
      | u32 flags (bit 0 = mirror) | u32 initial frame | i32 speed in 1/1000
    then RGBA8 pixels.
"""

import json
import os
import re
import struct
import sys

from pack_test import read_png

ASSIGN = re.compile(r'^\s*(dir|image_xscale|image_speed|image_index)\s*=\s*(-?\d+(?:\.\d+)?)\s*(?://.*)?$')
IF_DIR = re.compile(r'^\s*if\s+dir\s*=\s*(-?\d+)\s*(?://.*)?$')

DEFAULTS = {'dir': 0.0, 'image_xscale': 1.0, 'image_speed': 1.0, 'image_index': 0.0}


def literal_assignments(*codes):
    """Evaluate the small part of the CREATE code that sets fixed values.

    Handles `var = literal` lines and `if dir = N` blocks around them. Anything
    else is ignored, so the values stay what the game sets at creation.
    """
    values = dict(DEFAULTS)
    for code in codes:
        condition = None
        for line in str(code).replace('\r', '\n').split('\n'):
            if not line.strip() or line.strip().startswith('//'):
                continue
            if IF_DIR.match(line):
                condition = int(IF_DIR.match(line).group(1))
                continue
            if line[:1] not in (' ', '\t'):
                condition = None
            m = ASSIGN.match(line)
            if m and (condition is None or int(values['dir']) == condition):
                values[m.group(1)] = float(m.group(2))
    return values


def event_code(obj, list_index, sub_index):
    actions = obj['events'].get(str(list_index), {}).get(str(sub_index), [])
    return ' '.join(str(p) for a in actions for p in a['params'])


def main(argv):
    if len(argv) < 4:
        print(__doc__)
        return 2
    extracted, out_path, room_name = argv[1], argv[2], argv[3]

    manifest = json.load(open(os.path.join(extracted, 'manifest.json')))
    sprites = {s['index']: s for s in manifest['sprites']}
    backgrounds = {b['index']: b for b in manifest['backgrounds']}
    objects = {}
    for entry in manifest['objects']:
        objects[entry['index']] = json.load(open(os.path.join(extracted, entry['file'])))

    room = json.load(open(os.path.join(extracted, 'rooms', room_name + '.json')))

    images = []
    image_of_sprite = {}

    bg = next((b for b in room['backgrounds'] if b['visible'] and not b['foreground']), None)
    if bg is None:
        raise SystemExit('room has no visible background layer')
    backdrop = backgrounds.get(bg['background_index'])
    if backdrop is None or 'file' not in backdrop:
        raise SystemExit(f'background {bg["background_index"]} has no image')
    images.append((backdrop['name'], backdrop['file'], backdrop['width'], backdrop['height'], 0, 0))

    instances = []
    for inst in room['instances']:
        obj = objects.get(inst['object'])
        if obj is None:
            continue
        if not obj['visible']:
            continue
        sprite_index = obj['sprite_index']
        sprite = sprites.get(sprite_index)
        if sprite is None or not sprite['frames']:
            continue

        if sprite_index not in image_of_sprite:
            first = len(images)
            for frame in sprite['frames']:
                images.append((sprite['name'], frame['file'], frame['width'], frame['height'],
                               sprite['origin_x'], sprite['origin_y']))
            image_of_sprite[sprite_index] = (first, len(sprite['frames']))

        # GameMaker runs the room instance creation code before the Create event.
        values = literal_assignments(inst.get('code', ''), event_code(obj, 0, 0))
        frames = len(sprite['frames'])
        initial = int(values['image_index'])
        initial = max(0, min(frames - 1, initial))
        flags = 1 if values['image_xscale'] < 0 else 0
        # Role in the low bits above the mirror flag, for the office controller.
        role = 0
        if obj['name'] == 'obj_doors':
            role = 1 + int(values['dir'])
        elif obj['name'] == 'obj_buttons_doors':
            role = 3 + int(values['dir'])
        elif obj['name'] == 'obj_buttons_light2':
            role = 7 + int(values['dir'])
        elif obj['name'] == 'obj_door_vent':
            role = 9
        elif obj['name'] == 'obj_button_vent':
            role = 10
        flags |= role << 1
        speed_milli = int(round(values['image_speed'] * 1000))

        first, _ = image_of_sprite[sprite_index]
        instances.append([first, frames, inst['x'], inst['y'], obj['depth'],
                          flags, initial, speed_milli])

    # Light overlay from obj_controller's Draw event: spr_officelights frame 0
    # is the lit left hallway, frame 1 the lit right hallway.
    overlay = next((s for s in sprites.values() if s['name'] == 'spr_officelights'), None)
    overlay_first = None
    if overlay is not None and len(overlay['frames']) >= 2:
        overlay_first = len(images)
        # Only the two hallway frames; the others are the Bonnie scare art.
        for frame in overlay['frames'][:2]:
            images.append((overlay['name'], frame['file'], frame['width'], frame['height'],
                           overlay['origin_x'], overlay['origin_y']))
        # Roles 5 and 6: same depth as obj_controller, which draws them, so the
        # door and light buttons (depth -1) stay in front.
        controller_depth = next((o['depth'] for o in objects.values()
                                 if o['name'] == 'obj_controller'), 2)
        for role, frame in ((5, 0), (6, 1)):
            instances.append([overlay_first, 2, 0, 0, controller_depth, role << 1, frame, 0])

    # HUD sprites from the Draw events of obj_power and obj_hours.
    def sprite_first(name):
        sprite = next((s for s in sprites.values() if s['name'] == name), None)
        if sprite is None or not sprite['frames']:
            return None, 0
        first = len(images)
        for frame in sprite['frames']:
            images.append((sprite['name'], frame['file'], frame['width'], frame['height'],
                           sprite['origin_x'], sprite['origin_y']))
        return first, len(sprite['frames'])

    power_first, power_frames = sprite_first('spr_poweruse')
    if power_first is not None:
        # obj_power Draw: draw_sprite(spr_poweruse, global.poweruse, 44, 324)
        instances.append([power_first, power_frames, 44, 324, -100, 11 << 1, 0, 0])

    hours_first, hours_frames = sprite_first('spr_hours')
    if hours_first is not None:
        # obj_hours Draw: digit at 440,48 and the AM label (frame 7) at 460,48.
        instances.append([hours_first, hours_frames, 440, 48, -20, 12 << 1, 0, 0])
        if hours_frames > 7:
            instances.append([hours_first + 7, 1, 460, 48, -20, 13 << 1, 0, 0])

    # obj_powerout and obj_6am overlays.
    nopower_first, nopower_frames = sprite_first('spr_office_nopower')
    if nopower_first is not None:
        # obj_powerout: depth 1, full room frames.
        instances.append([nopower_first, nopower_frames, 0, 0, 1, 14 << 1, 0, 0])

    sixam_first, sixam_frames = sprite_first('spr_6am')
    if sixam_first is not None:
        # obj_6am Draw: spr_6am frame myimg at 192,176 and frame 11 at 250,176.
        instances.append([sixam_first, sixam_frames, 192, 176, -50, 15 << 1, 0, 0])
        if sixam_frames > 11:
            instances.append([sixam_first + 11, 1, 250, 176, -50, 16 << 1, 0, 0])

    jump_first, jump_frames = sprite_first('spr_jumpscare_freddy')
    if jump_first is not None:
        instances.append([jump_first, jump_frames, 0, 0, -100, 17 << 1, 0, 0])

    # obj_bonnie at the left door: ID.sprite_index = spr_jumpscare_bonnie.
    bonnie_first, bonnie_frames = sprite_first('spr_jumpscare_bonnie')
    if bonnie_first is not None:
        instances.append([bonnie_first, bonnie_frames, 0, 0, -100, 19 << 1, 0, 0])

    # obj_chica at the right door: ID.sprite_index = spr_jumpscare_chica.
    chica_first, chica_frames = sprite_first('spr_jumpscare_chica')
    if chica_first is not None:
        instances.append([chica_first, chica_frames, 0, 0, -100, 20 << 1, 0, 0])

    # obj_foxy and obj_doors: spr_jumpscare_foxy.
    foxy_first, foxy_frames = sprite_first('spr_jumpscare_foxy')
    if foxy_first is not None:
        instances.append([foxy_first, foxy_frames, 0, 0, -100, 21 << 1, 0, 0])

    # obj_jumpscare ends with sprite_index = spr_interrupted (6 frames).
    intr_first, intr_frames = sprite_first('spr_interrupted')
    if intr_first is not None:
        instances.append([intr_first, intr_frames, 0, 0, -100, 18 << 1, 0, 0])

    # 1x1 white image for the power counter digits and 1x1 black for the
    # side bars next to the jumpscare and ending art.
    images.append(('white', None, 1, 1, 0, 0))
    images.append(('black', None, 1, 1, 0, 0))

    if len(images) > 128:
        raise SystemExit(f'too many images: {len(images)}')

    # GameMaker draws the highest depth first.
    instances.sort(key=lambda i: -i[4])

    blobs = []
    for name, path, width, height, ox, oy in images:
        if path is None:
            blobs.append(b'\x00\x00\x00\xff' if name == 'black' else b'\xff\xff\xff\xff')
            continue
        w, h, rgba = read_png(os.path.join(extracted, path))
        if (w, h) != (width, height):
            raise SystemExit(f'{path}: size mismatch {w}x{h} vs {width}x{height}')
        blobs.append(rgba)

    header_size = 24
    offset = header_size + 64 * len(images) + 32 * len(instances)
    image_records = []
    for (name, _, width, height, ox, oy), blob in zip(images, blobs):
        image_records.append(struct.pack('<44sIIIII', name.encode('ascii', 'replace'),
                                         width, height, offset, ox, oy))
        offset += len(blob)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(b'FNIA' + struct.pack('<IIIII', 5, len(images), len(instances),
                                      room['width'], room['height']))
        for rec in image_records:
            f.write(rec)
        for inst in instances:
            f.write(struct.pack('<IIiiiIii', *inst))
        for blob in blobs:
            f.write(blob)

    print(f'{room_name}: {len(images)} images, {len(instances)} instances -> {out_path} ({offset} bytes)')
    for name, _, width, height, _, _ in images:
        print(f'  image {width}x{height} {name}')
    for i in instances:
        if i[5] or i[7] != 1000:
            print(f'  instance image {i[0]} flags {i[5]} frame {i[6]} speed {i[7]}/1000')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
