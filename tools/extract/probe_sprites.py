"""Probe the raw sprite chunks of the game exe.

Prints every sprite reference index, the first u32 of its inflated chunk and
its stored name. Sprites that extract.py drops show up here with first != 0.
"""

import struct
import sys

import gm8


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else 'five-nights-in-anime-v5.exe'
    data = bytearray(open(path, 'rb').read())
    start = gm8.decrypt(data)
    r = gm8.Reader(data, start)
    garbage = r.u32()
    r.skip(garbage * 4)
    r.u32()
    r.u32()
    r.skip(16)
    gm8._expect(r, 700, 'extensions')
    for _ in range(r.u32()):
        gm8._read_extension(r)
    gm8._expect(r, 800, 'triggers')
    gm8._read_refs(r)
    gm8._expect(r, 800, 'constants')
    for _ in range(r.u32()):
        r.string()
        r.string()
    gm8._expect(r, 800, 'sounds')
    gm8._read_refs(r)
    gm8._expect(r, 800, 'sprites')
    sprites = gm8._read_refs(r)
    print('sprite refs', len(sprites))
    for i, blob in enumerate(sprites):
        if blob == gm8.EMPTY_CHUNK:
            print(i, 'EMPTY')
            continue
        raw = gm8.inflate(blob)
        first = struct.unpack_from('<I', raw, 0)[0] if len(raw) >= 4 else -1
        body = raw[4:]
        try:
            name = gm8.Reader(body).string()
        except Exception as exc:  # noqa: BLE001
            name = '<%s>' % exc
        if first != 0:
            print(i, 'first', first, 'name', name, 'len', len(raw))
        elif not name.startswith('spr_') and not name.startswith('spri'):
            print(i, 'name', name)


if __name__ == '__main__':
    main()
