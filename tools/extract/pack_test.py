"""Build the small test pack for the first Switch texture test.

Usage:
    python tools/extract/pack_test.py extracted build/sd/switch/fnia_nx/stage1.bin [sprite]

It reads one extracted sprite PNG and writes it as bare RGBA pixels:

    "FNIA" | u32 width | u32 height | u32 format (1 = RGBA8) | pixels

Copy the result to sdmc:/switch/fnia_nx/stage1.bin on the SD card.
"""

import json
import os
import struct
import sys
import zlib


def read_png(path):
    data = open(path, 'rb').read()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('not a PNG: ' + path)
    pos = 8
    width = height = 0
    idat = bytearray()
    while pos < len(data):
        length = struct.unpack('>I', data[pos:pos + 4])[0]
        tag = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if tag == b'IHDR':
            width, height, depth, colour, _, _, interlace = struct.unpack('>IIBBBBB', body)
            if depth != 8 or colour != 6 or interlace != 0:
                raise ValueError('PNG must be 8-bit RGBA, no interlace')
        elif tag == b'IDAT':
            idat += body
        elif tag == b'IEND':
            break

    raw = zlib.decompress(bytes(idat))
    stride = width * 4
    out = bytearray(height * stride)
    prev = bytearray(stride)
    pos = 0
    for y in range(height):
        f = raw[pos]
        pos += 1
        line = bytearray(raw[pos:pos + stride])
        pos += stride
        if f == 1:
            for i in range(4, stride):
                line[i] = (line[i] + line[i - 4]) & 0xFF
        elif f == 2:
            for i in range(stride):
                line[i] = (line[i] + prev[i]) & 0xFF
        elif f == 3:
            for i in range(stride):
                left = line[i - 4] if i >= 4 else 0
                line[i] = (line[i] + ((left + prev[i]) >> 1)) & 0xFF
        elif f == 4:
            for i in range(stride):
                a = line[i - 4] if i >= 4 else 0
                b = prev[i]
                c = prev[i - 4] if i >= 4 else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 0xFF
        elif f != 0:
            raise ValueError('bad PNG filter ' + str(f))
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return width, height, bytes(out)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    extracted, out_path = argv[1], argv[2]
    sprite = argv[3] if len(argv) > 3 else 'spr_area_1a'

    manifest = json.load(open(os.path.join(extracted, 'manifest.json')))
    entry = next((s for s in manifest['sprites'] if s['name'] == sprite), None)
    if entry is None or not entry['frames']:
        print('sprite not found or has no frames:', sprite)
        return 1

    png = os.path.join(extracted, entry['frames'][0]['file'])
    width, height, rgba = read_png(png)
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, 'wb') as f:
        f.write(b'FNIA' + struct.pack('<III', width, height, 1) + rgba)
    print(f'{sprite} {width}x{height} -> {out_path} ({16 + len(rgba)} bytes)')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
