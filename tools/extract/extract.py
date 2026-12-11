"""Extract the assets of a GameMaker 8.0 game into a folder.

Usage:
    python tools/extract/extract.py <game.exe> <output folder>

The game exe is never copied and never written to. The folder gets a
manifest.json plus one file per asset.
"""

import json
import os
import struct
import sys
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gm8  # noqa: E402


def png_bytes(width, height, rgba, bgra=True):
    """Return a PNG file as bytes. `rgba` holds 4 bytes per pixel."""
    if bgra:
        swapped = bytearray(len(rgba))
        swapped[0::4] = rgba[2::4]
        swapped[1::4] = rgba[1::4]
        swapped[2::4] = rgba[0::4]
        swapped[3::4] = rgba[3::4]
        rgba = bytes(swapped)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw += rgba[y * stride:(y + 1) * stride]

    def chunk(tag, payload):
        return (struct.pack('>I', len(payload)) + tag + payload
                + struct.pack('>I', zlib.crc32(tag + payload) & 0xFFFFFFFF))

    header = struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n'
            + chunk(b'IHDR', header)
            + chunk(b'IDAT', zlib.compress(bytes(raw), 6))
            + chunk(b'IEND', b''))


def safe(name):
    return ''.join(c if c.isalnum() or c in '._-' else '_' for c in name)


def alpha_png(width, height, alpha):
    """Write a greyscale PNG from 8-bit alpha values."""
    raw = bytearray()
    for y in range(height):
        raw.append(0)
        raw += alpha[y * width:(y + 1) * width]

    def chunk(tag, payload):
        return (struct.pack('>I', len(payload)) + tag + payload
                + struct.pack('>I', zlib.crc32(tag + payload) & 0xFFFFFFFF))

    header = struct.pack('>IIBBBBB', width, height, 8, 0, 0, 0, 0)
    return (b'\x89PNG\r\n\x1a\n'
            + chunk(b'IHDR', header)
            + chunk(b'IDAT', zlib.compress(bytes(raw), 6))
            + chunk(b'IEND', b''))


def write_json(path, value):
    with open(path, 'w', encoding='utf-8') as f:
        json.dump(value, f, indent=1)


def strip_binary(value):
    """Copy a structure, replacing byte strings with their length."""
    if isinstance(value, (bytes, bytearray)):
        return {'bytes': len(value)}
    if isinstance(value, dict):
        return {k: strip_binary(v) for k, v in value.items()}
    if isinstance(value, list):
        return [strip_binary(v) for v in value]
    return value


def action_text(action):
    """Return the GML of one drag-and-drop action."""
    parts = []
    if action['fn_code']:
        parts.append(action['fn_code'])
    for a in action['params']:
        if isinstance(a, str) and ('.' in a or '(' in a or ' ' in a):
            pass
    if action['execution'] == 2 and action['params']:
        parts = [p for p in action['params'] if p]
    text = '\n'.join(parts)
    if action['invert']:
        text = 'not (' + text + ')'
    return text


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    exe_path, out_dir = argv[1], argv[2]
    if not os.path.isfile(exe_path):
        print('no such file:', exe_path)
        return 2

    game, settings = gm8.read_exe(exe_path)
    os.makedirs(out_dir, exist_ok=True)

    manifest = {
        'format': 1,
        'engine': 'GameMaker 8.0',
        'game_id': game.game_id,
        'guid': game.guid.hex(),
        'pro': game.pro,
        'settings': settings,
        'constants': game.constants,
        'room_order': game.room_order,
        'last_instance_id': game.last_instance_id,
        'last_tile_id': game.last_tile_id,
        'help_caption': game.help.get('caption', ''),
        'library_init': game.library_init,
        'sprites': [],
        'backgrounds': [],
        'sounds': [],
        'scripts': [],
        'fonts': [],
        'objects': [],
        'rooms': [],
        'paths': [],
        'timelines': [],
        'triggers': [],
        'included_files': [],
        'extensions': [],
    }

    sprites_dir = os.path.join(out_dir, 'sprites')
    for sprite in game.sprites:
        # The sprite table has duplicate names (spr_night2, spr_newgame, ...):
        # keep the table index in the folder so the files never overwrite each
        # other.
        folder = os.path.join(sprites_dir, f"{safe(sprite['name'])}_{sprite['index']}")
        os.makedirs(folder, exist_ok=True)
        frames = []
        for i, frame in enumerate(sprite['frames']):
            data = frame['data']
            if len(data) != frame['width'] * frame['height'] * 4:
                print('skip frame', sprite['name'], i, 'bad size', len(data))
                continue
            path = os.path.join(folder, f'{i}.png')
            with open(path, 'wb') as f:
                f.write(png_bytes(frame['width'], frame['height'], data))
            frames.append({'file': os.path.relpath(path, out_dir),
                           'width': frame['width'], 'height': frame['height']})
        manifest['sprites'].append({
            'name': sprite['name'], 'index': sprite['index'],
            'origin_x': sprite['origin_x'],
            'origin_y': sprite['origin_y'], 'frames': frames,
            'per_frame_colliders': sprite['per_frame_colliders'],
            'colliders': [{'width': c['width'], 'height': c['height'],
                           'bbox': c['bbox'],
                           'file': os.path.relpath(
                               os.path.join(folder, 'mask.png'), out_dir)}
                          for c in sprite['colliders']],
        })
        for n, collider in enumerate(sprite['colliders']):
            mask = collider['mask']
            if len(mask) == collider['width'] * collider['height']:
                path = os.path.join(folder, 'mask.png' if len(sprite['colliders']) == 1
                                    else f'mask_{n}.png')
                with open(path, 'wb') as f:
                    f.write(alpha_png(collider['width'], collider['height'],
                                      bytes(v * 255 for v in mask)))
        print(f'sprite {sprite["name"]}: {len(frames)} frame(s)')

    backgrounds_dir = os.path.join(out_dir, 'backgrounds')
    os.makedirs(backgrounds_dir, exist_ok=True)
    for bg in game.backgrounds:
        entry = {'name': bg['name'], 'index': bg['index'],
                 'width': bg['width'], 'height': bg['height']}
        if bg['data'] and len(bg['data']) == bg['width'] * bg['height'] * 4:
            path = os.path.join(backgrounds_dir, safe(bg['name']) + '.png')
            with open(path, 'wb') as f:
                f.write(png_bytes(bg['width'], bg['height'], bg['data']))
            entry['file'] = os.path.relpath(path, out_dir)
        manifest['backgrounds'].append(entry)
    print(f'backgrounds: {len(game.backgrounds)}')

    sounds_dir = os.path.join(out_dir, 'sounds')
    os.makedirs(sounds_dir, exist_ok=True)
    for snd in game.sounds:
        ext = snd['extension'] if snd['extension'].startswith('.') else '.' + snd['extension']
        entry = {'name': snd['name'], 'kind': snd['kind'], 'volume': snd['volume'],
                 'pan': snd['pan'], 'preload': snd['preload'],
                 'effects': snd['effects'], 'source': snd['source']}
        if snd['data']:
            path = os.path.join(sounds_dir, safe(snd['name']) + ext.lower())
            with open(path, 'wb') as f:
                f.write(snd['data'])
            entry['file'] = os.path.relpath(path, out_dir)
        manifest['sounds'].append(entry)
    print(f'sounds: {len(game.sounds)}')

    scripts_dir = os.path.join(out_dir, 'scripts')
    os.makedirs(scripts_dir, exist_ok=True)
    for script in game.scripts:
        path = os.path.join(scripts_dir, safe(script['name']) + '.gml')
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(script['source'])
        manifest['scripts'].append({'name': script['name'],
                                    'file': os.path.relpath(path, out_dir)})

    objects_dir = os.path.join(out_dir, 'objects')
    os.makedirs(objects_dir, exist_ok=True)
    for obj in game.objects:
        entry = {k: obj[k] for k in ('name', 'index', 'sprite_index', 'solid', 'visible',
                                     'depth', 'persistent', 'parent_index',
                                     'mask_index')}
        entry['events'] = {}
        for list_index, subs in obj['events'].items():
            entry['events'][str(list_index)] = {}
            for sub, actions in subs.items():
                entry['events'][str(list_index)][str(sub)] = [
                    {k: v for k, v in a.items() if k != 'params'}
                    | {'params': a['params']}
                    for a in actions]
        path = os.path.join(objects_dir, safe(obj['name']) + '.json')
        write_json(path, entry)
        manifest['objects'].append({'name': obj['name'],
                                    'index': obj['index'],
                                    'file': os.path.relpath(path, out_dir),
                                    'event_count': sum(len(v) for v in entry['events'].values())})

    rooms_dir = os.path.join(out_dir, 'rooms')
    os.makedirs(rooms_dir, exist_ok=True)
    for room in game.rooms:
        path = os.path.join(rooms_dir, safe(room['name']) + '.json')
        write_json(path, room)
        manifest['rooms'].append({'name': room['name'],
                                  'file': os.path.relpath(path, out_dir),
                                  'width': room['width'], 'height': room['height'],
                                  'speed': room['speed'],
                                  'instances': len(room['instances']),
                                  'tiles': len(room['tiles'])})

    fonts_dir = os.path.join(out_dir, 'fonts')
    os.makedirs(fonts_dir, exist_ok=True)
    for font in game.fonts:
        entry = {k: font[k] for k in ('name', 'sys_name', 'size', 'bold', 'italic',
                                      'range_start', 'range_end', 'map_width',
                                      'map_height')}
        if font['pixels'] and len(font['pixels']) == font['map_width'] * font['map_height']:
            path = os.path.join(fonts_dir, safe(font['name']) + '.png')
            with open(path, 'wb') as f:
                f.write(alpha_png(font['map_width'], font['map_height'], font['pixels']))
            entry['file'] = os.path.relpath(path, out_dir)
        entry['dmap'] = font['dmap']
        manifest['fonts'].append(entry)

    for path_asset in game.paths:
        manifest['paths'].append(path_asset)
    for tl in game.timelines:
        manifest['timelines'].append({'name': tl['name'],
                                      'moments': [m['step'] for m in tl['moments']]})
    manifest['triggers'] = game.triggers

    included_dir = os.path.join(out_dir, 'included')
    os.makedirs(included_dir, exist_ok=True)
    for inc in game.included_files:
        entry = {k: v for k, v in inc.items() if k != 'data'}
        if inc['data']:
            path = os.path.join(included_dir, safe(inc['file_name']))
            with open(path, 'wb') as f:
                f.write(inc['data'])
            entry['file'] = os.path.relpath(path, out_dir)
            entry['bytes'] = len(inc['data'])
        manifest['included_files'].append(entry)

    ext_dir = os.path.join(out_dir, 'extensions')
    for ext in game.extensions:
        folder = os.path.join(ext_dir, safe(ext['name']))
        os.makedirs(folder, exist_ok=True)
        entry = {'name': ext['name'], 'folder': ext['folder'], 'files': []}
        for f in ext['files']:
            item = {k: v for k, v in f.items() if k != 'contents'}
            if f['contents']:
                path = os.path.join(folder, safe(f['name']))
                with open(path, 'wb') as fh:
                    fh.write(f['contents'])
                item['file'] = os.path.relpath(path, out_dir)
            entry['files'].append(item)
        manifest['extensions'].append(entry)

    with open(os.path.join(out_dir, 'game_info.rtf'), 'w', encoding='latin-1', newline='') as f:
        f.write(game.help.get('info', ''))

    write_json(os.path.join(out_dir, 'manifest.json'), strip_binary(manifest))
    print('sprites', len(game.sprites), 'sounds', len(game.sounds),
          'scripts', len(game.scripts), 'objects', len(game.objects),
          'rooms', len(game.rooms))
    print('written to', out_dir)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
