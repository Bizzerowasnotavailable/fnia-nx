"""Reader for GameMaker 8.0 executables.

The runner exe holds a small Delphi program (the "runner") and, after its PE
sections, the game data. The game data is obfuscated in two steps by GameMaker
itself: a byte-substitution pass and a byte-swap pass. This module removes both
steps, then reads every asset list.

Format notes live in docs/format.md.
"""

import struct
import zlib

# File offsets of the GM8.0 runner's loading sequence. They come from the
# runner build that GameMaker 8.0 writes into every game exe.
GM80_CHECK_OFFSET = 0xA49BE
GM80_CHECK_SIG = bytes([0x8B, 0x45, 0xF4, 0xE8, 0x2A, 0xBD, 0xFD, 0xFF])
GM80_HEADER_PTR = 0x144AC0

EMPTY_CHUNK = bytes([0x78, 0x9C, 0x63, 0x60, 0x60, 0x60, 0x00, 0x00, 0x00, 0x04, 0x00, 0x01])


class FormatError(Exception):
    pass


def inflate(blob):
    return zlib.decompressobj(15).decompress(blob)


class Reader:
    """Little-endian cursor over a bytes object."""

    def __init__(self, data, pos=0):
        self.data = data
        self.pos = pos

    def u32(self):
        v = struct.unpack_from('<I', self.data, self.pos)[0]
        self.pos += 4
        return v

    def i32(self):
        v = struct.unpack_from('<i', self.data, self.pos)[0]
        self.pos += 4
        return v

    def u64_bytes(self):
        v = self.data[self.pos:self.pos + 8]
        self.pos += 8
        return v

    def f64(self):
        v = struct.unpack_from('<d', self.data, self.pos)[0]
        self.pos += 4 + 4
        return v

    def raw(self, n):
        v = self.data[self.pos:self.pos + n]
        if len(v) != n:
            raise FormatError(f'read past end of data at {self.pos:#x}')
        self.pos += n
        return v

    def string(self):
        n = self.u32()
        return self.raw(n).decode('latin-1')

    def skip(self, n):
        self.pos += n


def find_header(exe):
    """Return (data_start, header_start) for a GM8.0 exe."""
    if len(exe) < GM80_CHECK_OFFSET + 16:
        raise FormatError('file too small for GameMaker 8.0')
    if bytes(exe[GM80_CHECK_OFFSET:GM80_CHECK_OFFSET + 8]) != GM80_CHECK_SIG:
        raise FormatError('not a GameMaker 8.0 executable (loading sequence not found)')
    magic = struct.unpack_from('<I', exe, GM80_CHECK_OFFSET + 9)[0]
    header_start = struct.unpack_from('<I', exe, GM80_HEADER_PTR)[0]
    pos = header_start
    while pos + 4 <= len(exe):
        if struct.unpack_from('<I', exe, pos)[0] == magic:
            return header_start, magic
        pos += 10000
    raise FormatError('game data header not found')


def decrypt(data):
    """Undo the two GM8.0 obfuscation passes in place.

    `data` is a bytearray of the whole exe. Returns the offset where the
    decrypted game data starts.
    """
    header_start, magic = find_header(data)
    r = Reader(data, header_start + 4)
    if r.u32() != 0x320:
        raise FormatError('unexpected game data version')
    r.skip(8)

    settings_len = r.u32()
    r.skip(settings_len)

    dll_name_len = r.u32()
    r.skip(dll_name_len)
    dll_len = r.u32()
    r.skip(dll_len)

    garbage1 = r.u32() * 4
    garbage2 = r.u32() * 4
    r.skip(garbage1)
    swap_table = bytes(r.raw(256))
    r.skip(garbage2)
    length = r.u32()
    start = r.pos
    if start + length > len(data):
        raise FormatError('game data length runs past end of file')

    reverse = bytearray(256)
    for i in range(256):
        reverse[swap_table[i]] = i

    # Pass 1: undo the position dependent subtraction, from the end backwards.
    buf = data
    for i in range(start + length, start + 1, -1):
        k = i - start - 1
        buf[i - 1] = (reverse[buf[i - 1]] - (buf[i - 2] + k)) & 0xFF

    # Pass 2: undo the byte swaps, also from the end backwards.
    for i in range(start + length - 1, start - 1, -1):
        b = i - swap_table[(i - start) & 0xFF]
        if b < start:
            b = start
        buf[i], buf[b] = buf[b], buf[i]
    return start


class Game:
    """Everything the game data holds, as plain Python values."""

    def __init__(self):
        self.pro = False
        self.game_id = 0
        self.guid = b''
        self.settings_raw = b''
        self.extensions = []
        self.triggers = []
        self.constants = []
        self.sounds = []
        self.sprites = []
        self.backgrounds = []
        self.paths = []
        self.scripts = []
        self.fonts = []
        self.timelines = []
        self.objects = []
        self.rooms = []
        self.last_instance_id = 0
        self.last_tile_id = 0
        self.included_files = []
        self.help = {}
        self.library_init = []
        self.room_order = []


def _asset_chunk(blob):
    """Return the asset bytes of one chunk, or None for a deleted asset."""
    if blob == EMPTY_CHUNK:
        return None
    data = inflate(blob)
    if len(data) < 4 or struct.unpack_from('<I', data, 0)[0] == 0:
        return None
    return data[4:]


def _read_refs(r):
    count = r.u32()
    out = []
    for _ in range(count):
        n = r.u32()
        out.append(bytes(r.raw(n)))
    return out


# Asset tables have holes for removed entries. Keep the table index with every
# entry, because rooms refer to objects, sprites and backgrounds by index.
def _indexed(read, index, body):
    entry = read(body)
    entry['index'] = index
    return entry


def _assets(r):
    return [_asset_chunk(b) for b in _read_refs(r)]


def _expect(r, value, what):
    got = r.u32()
    if got != value:
        raise FormatError(f'{what}: expected {value}, found {got}')
    return got


def _read_settings(blob):
    cfg = inflate(blob)
    s = Reader(cfg)
    out = {}
    out['fullscreen'] = bool(s.u32())
    out['interpolate_pixels'] = bool(s.u32())
    out['no_border'] = bool(s.u32())
    out['show_cursor'] = bool(s.u32())
    out['scaling'] = s.i32()
    out['allow_resize'] = bool(s.u32())
    out['always_on_top'] = bool(s.u32())
    out['clear_colour'] = s.u32()
    out['set_resolution'] = bool(s.u32())
    out['colour_depth'] = s.u32()
    out['resolution'] = s.u32()
    out['frequency'] = s.u32()
    out['no_buttons'] = bool(s.u32())
    out['vsync'] = bool(s.u32())
    out['disable_screensaver'] = bool(s.u32())
    out['f4_fullscreen'] = bool(s.u32())
    out['f1_help'] = bool(s.u32())
    out['esc_ends_game'] = bool(s.u32())
    out['f5_f6_saveload'] = bool(s.u32())
    out['f9_screenshot'] = bool(s.u32())
    out['treat_close_as_esc'] = bool(s.u32())
    out['priority'] = s.u32()
    out['freeze_on_focus_loss'] = bool(s.u32())
    out['loading_bar'] = s.u32()
    out['transparent'] = bool(s.u32())
    out['translucency'] = s.u32()
    out['scale_progress_bar'] = bool(s.u32())
    out['show_errors'] = bool(s.u32())
    out['log_errors'] = bool(s.u32())
    out['always_abort'] = bool(s.u32())
    out['zero_uninit_vars'] = bool(s.u32())
    return out


def _read_extension(r):
    _expect(r, 700, 'extension')
    name = r.string()
    folder = r.string()
    files = []
    for _ in range(r.u32()):
        _expect(r, 700, 'extension file')
        fname = r.string()
        kind = r.u32()
        init = r.string()
        fini = r.string()
        funcs = []
        for _ in range(r.u32()):
            _expect(r, 700, 'extension function')
            funcs.append({
                'name': r.string(),
                'external_name': r.string(),
                'convention': r.u32(),
                'id': r.u32(),
                'arg_count': r.i32(),
                'arg_types': [r.u32() for _ in range(17)],
                'return_type': r.u32(),
            })
        consts = []
        for _ in range(r.u32()):
            _expect(r, 700, 'extension constant')
            consts.append({'name': r.string(), 'value': r.string()})
        files.append({'name': fname, 'kind': kind, 'init': init, 'fini': fini,
                      'functions': funcs, 'constants': consts, 'contents': b''})

    contents_len = r.u32() - 4
    seed1_raw = r.u32()
    data_pos = r.pos
    r.skip(contents_len)
    end_pos = r.pos
    if contents_len > 0:
        table = bytearray(range(256)) * 2
        seed1 = seed1_raw if seed1_raw < 0x80000000 else seed1_raw - 0x100000000
        seed2 = (seed1 % 0xFA) + 6
        seed1 //= 0xFA
        if seed1 < 0:
            seed1 += 100
        if seed2 < 0:
            seed2 += 100
        for i in range(1, 0x2711):
            idx = (((i * seed2) + seed1) % 0xFE) + 1
            table[idx], table[idx + 1] = table[idx + 1], table[idx]
        for i in range(0x100):
            lo = table[i + 1]
            table[lo + 0x100] = (i + 1) & 0xFF
        # the extension blob is decrypted in place inside the game data
        blob = bytearray(r.data[data_pos:data_pos + contents_len])
        for i in range(1, len(blob)):
            blob[i] = table[blob[i] + 0x100]
        r.data[data_pos:data_pos + contents_len] = blob

        r.pos = data_pos
        for f in files:
            if f['kind'] != 3:  # action libraries carry no data
                n = r.u32()
                f['contents'] = inflate(r.raw(n))
        r.pos = end_pos
    return {'name': name, 'folder': folder, 'files': files}


def _read_trigger(blob):
    r = Reader(blob)
    _expect(r, 800, 'trigger')
    return {'name': r.string(), 'condition': r.string(),
            'moment': r.u32(), 'constant_name': r.string()}


def _read_code_action(r):
    _expect(r, 440, 'action')
    lib_id = r.u32()
    action_id = r.u32()
    kind = r.u32()
    can_be_relative = r.u32()
    is_condition = bool(r.u32())
    applies_to_something = bool(r.u32())
    execution = r.u32()
    fn_name = r.string()
    fn_code = r.string()
    param_count = r.u32()
    r.u32()  # always 8
    param_types = [r.u32() for _ in range(8)]
    applies_to = r.i32()
    is_relative = bool(r.u32())
    r.u32()  # always 8
    params = [r.string() for _ in range(8)]
    invert = bool(r.u32())
    return {'lib_id': lib_id, 'id': action_id, 'kind': kind,
            'can_be_relative': can_be_relative, 'is_condition': is_condition,
            'applies_to_something': applies_to_something, 'execution': execution,
            'fn_name': fn_name, 'fn_code': fn_code, 'param_count': param_count,
            'param_types': param_types, 'applies_to': applies_to,
            'is_relative': is_relative, 'params': params[:param_count],
            'invert': invert}


def _read_sound(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 800, 'sound')
    kind = r.u32()
    ext = r.string()
    source = r.string()
    data = None
    if r.u32():
        data = bytes(r.raw(r.u32()))
    effects = r.u32()
    return {'name': name, 'kind': kind, 'extension': ext, 'source': source,
            'data': data, 'effects': effects, 'volume': None, 'pan': None,
            'preload': False, 'offset': r.pos}


def _read_sound_tail(blob, snd):
    r = Reader(blob, snd['offset'])
    snd['volume'] = r.f64()
    snd['pan'] = r.f64()
    snd['preload'] = bool(r.u32())
    del snd['offset']
    return snd


def _read_sprite(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 800, 'sprite')
    ox = r.i32()
    oy = r.i32()
    frames = []
    for _ in range(r.u32()):
        _expect(r, 800, 'sprite frame')
        w = r.u32()
        h = r.u32()
        frames.append({'width': w, 'height': h, 'data': bytes(r.raw(r.u32()))})
    colliders = []
    per_frame = False
    if frames:
        per_frame = bool(r.u32())
        count = len(frames) if per_frame else 1
        for _ in range(count):
            _expect(r, 800, 'collision map')
            cw = r.u32()
            ch = r.u32()
            bbox = [r.u32() for _ in range(4)]
            pixels = struct.unpack_from(f'<{cw * ch}I', r.data, r.pos)
            r.skip(cw * ch * 4)
            colliders.append({'width': cw, 'height': ch, 'bbox': bbox,
                              'mask': bytes(1 if p else 0 for p in pixels)})
    return {'name': name, 'origin_x': ox, 'origin_y': oy, 'frames': frames,
            'colliders': colliders, 'per_frame_colliders': per_frame}


def _read_background(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 710, 'background')
    _expect(r, 800, 'background')
    w = r.u32()
    h = r.u32()
    data = None
    if w and h:
        n = r.u32()
        if n != w * h * 4:
            raise FormatError(f'background {name}: bad pixel length')
        data = bytes(r.raw(n))
    return {'name': name, 'width': w, 'height': h, 'data': data}


def _read_path(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 530, 'path')
    return {'name': name, 'connection': r.u32(), 'closed': bool(r.u32()),
            'precision': r.u32(),
            'points': [{'x': r.f64(), 'y': r.f64(), 'speed': r.f64()}
                       for _ in range(r.u32())]}


def _read_script(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 800, 'script')
    return {'name': name, 'source': r.string()}


def _read_font(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 800, 'font')
    sys_name = r.string()
    size = r.u32()
    bold = bool(r.u32())
    italic = bool(r.u32())
    range_start = r.u32()
    range_end = r.u32()
    dmap = [r.u32() for _ in range(0x600)]
    w = r.u32()
    h = r.u32()
    pixels = bytes(r.raw(r.u32()))
    return {'name': name, 'sys_name': sys_name, 'size': size, 'bold': bold,
            'italic': italic, 'range_start': range_start, 'range_end': range_end,
            'dmap': dmap, 'map_width': w, 'map_height': h, 'pixels': pixels}


def _read_timeline(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 500, 'timeline')
    moments = []
    for _ in range(r.u32()):
        index = r.u32()
        _expect(r, 400, 'timeline moment')
        moments.append({'step': index,
                        'actions': [_read_code_action(r) for _ in range(r.u32())]})
    return {'name': name, 'moments': moments}


def _read_object(blob):
    r = Reader(blob)
    name = r.string()
    _expect(r, 430, 'object')
    obj = {'name': name, 'sprite_index': r.i32(), 'solid': bool(r.u32()),
           'visible': bool(r.u32()), 'depth': r.i32(), 'persistent': bool(r.u32()),
           'parent_index': r.i32(), 'mask_index': r.i32(), 'events': {}}
    lists = r.u32()
    if lists != 11:
        raise FormatError(f'object {name}: unexpected event list count {lists}')
    for list_index in range(lists + 1):
        sub_events = {}
        while True:
            sub = struct.unpack_from('<i', r.data, r.pos)[0]
            r.pos += 4
            if sub < 0:
                break
            _expect(r, 400, 'object event')
            sub_events[sub] = [_read_code_action(r) for _ in range(r.u32())]
        if sub_events:
            obj['events'][list_index] = sub_events
    return obj


def _read_room(blob):
    r = Reader(blob)
    name = r.string()
    entry_version = r.u32()
    room = {'name': name, 'caption': r.string(), 'width': r.u32(),
            'height': r.u32(), 'speed': r.u32(), 'persistent': bool(r.u32()),
            'bg_colour': r.u32(), 'clear_screen': bool(r.u32()),
            'clear_region': True, 'creation_code': r.string()}
    backgrounds = []
    for _ in range(r.u32()):
        backgrounds.append({
            'visible': bool(r.u32()), 'foreground': bool(r.u32()),
            'background_index': r.i32(), 'x': r.i32(), 'y': r.i32(),
            'tile_x': bool(r.u32()), 'tile_y': bool(r.u32()),
            'speed_x': r.i32(), 'speed_y': r.i32(), 'stretch': bool(r.u32())})
    room['backgrounds'] = backgrounds
    room['views_enabled'] = bool(r.u32())
    views = []
    for _ in range(r.u32()):
        views.append({
            'visible': bool(r.u32()), 'x': r.i32(), 'y': r.i32(),
            'width': r.u32(), 'height': r.u32(),
            'port_x': r.i32(), 'port_y': r.i32(), 'port_w': r.u32(),
            'port_h': r.u32(),
            'follow': {'border_x': r.i32(), 'border_y': r.i32(),
                       'speed_x': r.i32(), 'speed_y': r.i32(), 'target': r.i32()}})
    room['views'] = views
    instances = []
    for _ in range(r.u32()):
        instances.append({'x': r.i32(), 'y': r.i32(), 'object': r.i32(),
                          'id': r.i32(), 'code': r.string()})
    room['instances'] = instances
    tiles = []
    for _ in range(r.u32()):
        tiles.append({'x': r.i32(), 'y': r.i32(), 'background_index': r.i32(),
                      'tile_x': r.u32(), 'tile_y': r.u32(), 'width': r.u32(),
                      'height': r.u32(), 'depth': r.i32(), 'id': r.i32()})
    room['tiles'] = tiles
    room['entry_version'] = entry_version
    return room


def _read_included_file(blob):
    r = Reader(blob)
    _expect(r, 800, 'included file')
    f = {'file_name': r.string(), 'source_path': r.string(),
         'data_exists': bool(r.u32()), 'source_length': r.u32(),
         'stored_in_gmk': bool(r.u32()), 'data': None}
    if f['stored_in_gmk'] and f['data_exists']:
        f['data'] = bytes(r.raw(r.u32()))
    f['export_flag'] = r.u32()
    f['export_path'] = r.string()
    f['overwrite'] = bool(r.u32())
    f['free_memory'] = bool(r.u32())
    f['remove_at_end'] = bool(r.u32())
    return f


def parse(data, start):
    """Read all asset lists. `data` holds the decrypted exe, `start` the game data."""
    g = Game()
    r = Reader(data, start)
    garbage = r.u32()
    r.skip(garbage * 4)
    g.pro = bool(r.u32())
    g.game_id = r.u32()
    g.guid = bytes(r.raw(16))

    _expect(r, 700, 'extensions')
    for _ in range(r.u32()):
        g.extensions.append(_read_extension(r))

    _expect(r, 800, 'triggers')
    g.triggers = [x for x in map(_asset_chunk, _read_refs(r)) if x]
    g.triggers = [_read_trigger(b) for b in g.triggers]

    _expect(r, 800, 'constants')
    g.constants = [{'name': r.string(), 'value': r.string()} for _ in range(r.u32())]

    _expect(r, 800, 'sounds')
    sounds = [x for x in _assets(r) if x]
    g.sounds = [_read_sound_tail(b, _read_sound(b)) for b in sounds]

    _expect(r, 800, 'sprites')
    g.sprites = [_indexed(_read_sprite, i, b) for i, b in enumerate(_assets(r)) if b]

    _expect(r, 800, 'backgrounds')
    g.backgrounds = [_indexed(_read_background, i, b) for i, b in enumerate(_assets(r)) if b]

    _expect(r, 800, 'paths')
    g.paths = [_read_path(b) for b in _assets(r) if b]

    _expect(r, 800, 'scripts')
    g.scripts = [_read_script(b) for b in _assets(r) if b]

    _expect(r, 800, 'fonts')
    g.fonts = [_read_font(b) for b in _assets(r) if b]

    _expect(r, 800, 'timelines')
    g.timelines = [_read_timeline(b) for b in _assets(r) if b]

    _expect(r, 800, 'objects')
    g.objects = [_indexed(_read_object, i, b) for i, b in enumerate(_assets(r)) if b]

    _expect(r, 800, 'rooms')
    g.rooms = [_read_room(b) for b in _assets(r) if b]

    g.last_instance_id = r.i32()
    g.last_tile_id = r.i32()

    _expect(r, 800, 'included files')
    g.included_files = [_read_included_file(inflate(b)) for b in _read_refs(r)]

    _expect(r, 800, 'help dialog')
    help_blob = inflate(r.raw(r.u32()))
    h = Reader(help_blob)
    g.help = {'bg_colour': h.u32(), 'new_window': bool(h.u32()),
              'caption': h.string(), 'left': h.i32(), 'top': h.i32(),
              'width': h.u32(), 'height': h.u32(), 'border': bool(h.u32()),
              'resizable': bool(h.u32()), 'on_top': bool(h.u32()),
              'freeze': bool(h.u32()), 'info': h.string()}

    _expect(r, 500, 'library init code')
    g.library_init = [r.string() for _ in range(r.u32())]

    _expect(r, 700, 'room order')
    g.room_order = [r.i32() for _ in range(r.u32())]

    g.settings_raw = data[start:]  # unused, kept for size checks
    return g


def read_exe(path):
    """Return (game, settings dict) for a GM8.0 executable."""
    data = bytearray(open(path, 'rb').read())
    start = decrypt(data)
    # the settings blob sits right after the game data header
    header_start, magic = find_header(bytearray(data))
    s = Reader(data, header_start + 16)
    settings_len = s.u32()
    settings = _read_settings(bytes(data[s.pos:s.pos + settings_len]))
    return parse(data, start), settings
