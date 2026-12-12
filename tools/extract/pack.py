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
    "FNIA" | u32 version (6) | u32 image count | u32 instance count
    | u32 room width | u32 room height
    images, 68 bytes each:
      char name[44] | u32 width | u32 height | u32 data offset
      | u32 compressed size (0 = raw) | u32 origin_x | u32 origin_y
    instances, 32 bytes each:
      u32 first image | u32 frame count | i32 x | i32 y | i32 depth
      | u32 flags (bit 0 = mirror) | u32 initial frame | i32 speed in 1/1000
    then the RGBA8 pixels of every image, zlib compressed when that is smaller.

Compression keeps the pack at about 26 MB instead of 194 MB. The runtime
inflates each image once, while it uploads the textures.
"""

import json
import os
import re
import struct
import sys
import zlib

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
    if overlay is not None and len(overlay['frames']) >= 6:
        overlay_first = len(images)
        # Frames 0/1 are the lit hallways; 2/3/4 are Bonnie, Chica and Mangle at
        # the door (obj_controller Draw). Frame 5 (both) is unreachable in the
        # game because Chica is checked first.
        for frame in overlay['frames'][:6]:
            images.append((overlay['name'], frame['file'], frame['width'], frame['height'],
                           overlay['origin_x'], overlay['origin_y']))
        # Roles 5, 6 and 88..90: same depth as obj_controller, which draws them,
        # so the door and light buttons (depth -1) stay in front.
        controller_depth = next((o['depth'] for o in objects.values()
                                 if o['name'] == 'obj_controller'), 2)
        for role, frame in ((5, 0), (6, 1), (88, 2), (89, 3), (90, 4)):
            instances.append([overlay_first, 6, 0, 0, controller_depth, role << 1, frame, 0])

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

    # obj_camera: the monitor frame, the 13 camera areas, the map and the
    # flicker. Roles 22..38, see runtime/src/gfx.cpp. FNIA_NO_CAM=1 leaves the
    # camera art out, to keep the pack small while testing.
    if os.environ.get('FNIA_NO_CAM') == '1':
        camera_enabled = False
    else:
        camera_enabled = True
    cam_first, cam_frames = sprite_first('spr_cameraforeground') if camera_enabled else (None, 0)
    if cam_first is not None:
        instances.append([cam_first, cam_frames, 0, 0, -10, 22 << 1, 0, 0])

    AREAS = ['spr_area_1a', 'spr_area_1b', 'spr_area_2a', 'spr_area_2b',
             'spr_area_2c', 'spr_area_2d', 'spr_area_4a', 'spr_area_4b',
             'spr_area_5', 'spr_area_7', 'spr_area_8', 'spr_area_9',
             'spr_area_10']
    for index, name in enumerate(AREAS):
        first, frames = sprite_first(name) if camera_enabled else (None, 0)
        if first is not None:
            instances.append([first, frames, 0, 0, -10, (23 + index) << 1, 0, 0])

    foxyrun_first, foxyrun_frames = sprite_first('spr_area_2a_foxyrunning') if camera_enabled else (None, 0)
    if foxyrun_first is not None:
        instances.append([foxyrun_first, foxyrun_frames, 0, 0, -10, 36 << 1, 0, 0])

    # obj_camera Draw: spr_map at view + (256,192).
    map_first, map_frames = sprite_first('spr_map') if camera_enabled else (None, 0)
    if map_first is not None:
        instances.append([map_first, map_frames, 256, 192, -10, 37 << 1, 0, 0])

    glitch_first, glitch_frames = sprite_first('spr_cameraglitch') if camera_enabled else (None, 0)
    if glitch_first is not None:
        instances.append([glitch_first, glitch_frames, 0, 0, -10, 38 << 1, 0, 0])

    # obj_mapcamera* Create positions and Draw frames: spr_square (frame on) and
    # then spr_cameras at +4,+4.
    BUTTONS = [(304, 180, 0), (296, 208, 1), (304, 308, 2), (304, 328, 3),
               (276, 248, 7), (428, 272, 9), (360, 308, 12), (360, 328, 13),
               (240, 224, 10), (412, 224, 6), (260, 310, 8), (390, 288, 10),
               (330, 285, 11)]
    square_first, square_frames = sprite_first('spr_square') if camera_enabled else (None, 0)
    cameras_first, cameras_frames = sprite_first('spr_cameras') if camera_enabled else (None, 0)
    for index, (bx, by, label) in enumerate(BUTTONS):
        if square_first is not None:
            instances.append([square_first, square_frames, bx, by, -15,
                              (40 + index) << 1, 0, 0])
        if cameras_first is not None:
            instances.append([cameras_first + label, 1, bx + 4, by + 4, -15,
                              (55 + index) << 1, 0, 0])

    # Menu screens. The game opens on rm_disclaimer, goes to rm_information
    # (the warning), then rm_menu; NEW GAME opens rm_newspaperintro, and its
    # CONTINUE starts rm_game (night 1). rm_gameover follows a jumpscare.
    # Roles, see runtime/src/gfx.cpp: 70 menu backdrop, 71..76 menu buttons,
    # 80/81 disclaimer, 82/83 warning, 84/85 newspaper, 86/87 game over.
    def background_first(name):
        bg = next((b for b in backgrounds.values() if b['name'] == name and 'file' in b), None)
        if bg is None:
            return None
        first = len(images)
        images.append((bg['name'], bg['file'], bg['width'], bg['height'], 0, 0))
        return first

    def screen_bg(role, name):
        first = background_first(name)
        if first is not None:
            instances.append([first, 1, 0, 0, -300, role << 1, 0, 0])

    screen_bg(70, 'back_menu')
    # The game shows five night buttons; obj_newgame's art is labelled
    # NIGHT 1 in the original menu (the exe also holds an unused NEW GAME
    # sprite, which the port does not use).
    for role, name, x, y in ((71, 'spr_fullscreen', -16, 192), (72, 'spr_night1', -48, 224),
                             (73, 'spr_night2', -48, 240), (74, 'spr_night3', -48, 256),
                             (75, 'spr_night4', -48, 272), (76, 'spr_night5', -48, 288)):
        first, frames = sprite_first(name)
        if first is not None:
            instances.append([first, frames, x, y, -300, role << 1, 0, 0])
    screen_bg(80, 'bg_disclaimer')
    screen_bg(82, 'bg_information')
    screen_bg(84, 'bg_newspaperintro')
    screen_bg(86, 'bg_gameover')
    for role, name, x, y in ((81, 'spri_gotomenubutton', 320, 304),
                             (83, 'spri_gotomenubutton', 176, 288),
                             (85, 'spr_continue', 336, 320),
                             (87, 'spr_continue', 336, 320)):
        first, frames = sprite_first(name)
        if first is not None:
            instances.append([first, frames, x, y, -300, role << 1, 0, 0])

    # obj_menustatic: the VHS noise over the menu. It is the last instance at
    # depth 0 in rm_menu, so it also covers the night buttons.
    static_first, static_frames = sprite_first('spr_menustatic')
    if static_first is not None:
        instances.append([static_first, static_frames, 0, 0, -300, 95 << 1, 0, 0])

    # rm_comeplete: the demo complete screen (obj_6am5 alarm[3] -> room 9).
    screen_bg(87, 'bg_democomeplete')

    # obj_office_goldenfreddy Draw: spr_office_goldenfreddy at 0,0 while
    # obj_goldenfreddy waits in the office (myroom 3).
    office_golden_first, office_golden_frames = sprite_first('spr_office_goldenfreddy')
    if office_golden_first is not None:
        instances.append([office_golden_first, office_golden_frames, 0, 0, -1,
                          96 << 1, 0, 0])

    # obj_mutecallbutton Draw: spr_mutecallbutton at view + (16,16).
    mute_first, mute_frames = sprite_first('spr_mutecallbutton')
    if mute_first is not None:
        instances.append([mute_first, mute_frames, 16, 16, -100, 97 << 1, 0, 0])

    # Jumpscares of nights 3..5: obj_mangle, obj_goldenfreddy, obj_springbonnie.
    for role, name in ((92, 'spr_jumpscare_mangle'), (93, 'spr_jumpscare_goldenfreddy'),
                       (94, 'spr_jumpscare_springbonnie')):
        first, frames = sprite_first(name)
        if first is not None:
            instances.append([first, frames, 0, 0, -100, role << 1, 0, 0])

    # obj_jumpscare ends with sprite_index = spr_interrupted (6 frames).
    intr_first, intr_frames = sprite_first('spr_interrupted')
    if intr_first is not None:
        instances.append([intr_first, intr_frames, 0, 0, -100, 18 << 1, 0, 0])

    # 1x1 white image for the power counter digits and 1x1 black for the
    # side bars next to the jumpscare and ending art.
    images.append(('white', None, 1, 1, 0, 0))
    images.append(('black', None, 1, 1, 0, 0))

    if len(images) > 320:
        raise SystemExit(f'too many images: {len(images)}')
    # 320 images and 128 instances fit the runtime limits.

    # GameMaker draws the highest depth first.
    instances.sort(key=lambda i: -i[4])

    blobs = []
    for name, path, width, height, ox, oy in images:
        if path is None:
            blob = b'\x00\x00\x00\xff' if name == 'black' else b'\xff\xff\xff\xff'
        else:
            w, h, blob = read_png(os.path.join(extracted, path))
            if (w, h) != (width, height):
                raise SystemExit(f'{path}: size mismatch {w}x{h} vs {width}x{height}')
        packed = zlib.compress(blob, 6)
        if len(packed) < len(blob):
            blobs.append((packed, len(packed)))  # compressed size
        else:
            blobs.append((blob, 0))  # stored raw

    header_size = 24
    offset = header_size + 68 * len(images) + 32 * len(instances)
    image_records = []
    raw_total = 0
    for (name, _, width, height, ox, oy), (blob, csize) in zip(images, blobs):
        if csize == 0 and len(blob) != width * height * 4:
            raise SystemExit(f'{name}: raw image is {len(blob)} bytes, expected {width * height * 4}')
        image_records.append(struct.pack('<44sIIIIII', name.encode('ascii', 'replace'),
                                         width, height, offset, csize, ox, oy))
        offset += len(blob)
        raw_total += width * height * 4

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(b'FNIA' + struct.pack('<IIIII', 6, len(images), len(instances),
                                      room['width'], room['height']))
        for rec in image_records:
            f.write(rec)
        for inst in instances:
            f.write(struct.pack('<IIiiiIii', *inst))
        for blob, _ in blobs:
            f.write(blob)

    print(f'{room_name}: {len(images)} images, {len(instances)} instances -> {out_path} '
          f'({offset} bytes, {raw_total / 1e6:.1f} MB raw)')
    for name, _, width, height, _, _ in images:
        print(f'  image {width}x{height} {name}')
    for i in instances:
        if i[5] or i[7] != 1000:
            print(f'  instance image {i[0]} flags {i[5]} frame {i[6]} speed {i[7]}/1000')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
