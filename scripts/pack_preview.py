"""Render a pack v6 to a PNG, to check what the Switch should draw.

Usage:
    python scripts/pack_preview.py build/sd/switch/fnia_nx/pack.bin out.png
"""

import struct
import sys
import zlib


def load(path):
    d = open(path, 'rb').read()
    if d[:4] != b'FNIA':
        raise SystemExit('not a pack')
    version, count, inst_count, room_w, room_h = struct.unpack('<IIIII', d[4:24])
    if version != 6:
        raise SystemExit('need pack version 6, got %d' % version)

    images = []
    pos = 24
    for _ in range(count):
        rec = d[pos:pos + 68]
        pos += 68
        name = rec[:44].split(b'\0')[0].decode('ascii', 'replace')
        w, h, off, csize, ox, oy = struct.unpack('<IIIIII', rec[44:68])
        blob = d[off:off + csize] if csize else d[off:off + w * h * 4]
        pixels = zlib.decompress(blob) if csize else blob
        if len(pixels) != w * h * 4:
            raise SystemExit(f'{name}: bad pixel count {len(pixels)}')
        images.append({'name': name, 'w': w, 'h': h, 'ox': ox, 'oy': oy,
                       'pixels': pixels})

    instances = []
    for _ in range(inst_count):
        rec = d[pos:pos + 32]
        pos += 32
        first, frames, x, y, depth, flags, initial, speed = struct.unpack('<IIiiiIii', rec)
        instances.append({'image': first + initial, 'x': x, 'y': y, 'depth': depth,
                          'mirror': bool(flags & 1)})

    return room_w, room_h, images, instances


def blit(canvas, cw, ch, img, dx, dy, mirror=False):
    w, h = img['w'], img['h']
    src = img['pixels']
    for y in range(h):
        ty = dy + y
        if ty < 0 or ty >= ch:
            continue
        row = y * w * 4
        for x in range(w):
            tx = dx + x
            if tx < 0 or tx >= cw:
                continue
            i = row + (w - 1 - x if mirror else x) * 4
            a = src[i + 3]
            if a == 0:
                continue
            o = (ty * cw + tx) * 4
            if a == 255:
                canvas[o:o + 4] = src[i:i + 4]
            else:
                inv = 255 - a
                for c in range(3):
                    canvas[o + c] = (src[i + c] * a + canvas[o + c] * inv) // 255
                canvas[o + 3] = 255


def write_png(path, w, h, pixels):
    raw = b''.join(b'\x00' + bytes(pixels[y * w * 4:(y + 1) * w * 4]) for y in range(h))

    def chunk(tag, body):
        return (struct.pack('>I', len(body)) + tag + body
                + struct.pack('>I', zlib.crc32(tag + body) & 0xFFFFFFFF))

    png = b'\x89PNG\r\n\x1a\n'
    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 6))
    png += chunk(b'IEND', b'')
    open(path, 'wb').write(png)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    room_w, room_h, images, instances = load(argv[1])
    canvas = bytearray(room_w * room_h * 4)
    blit(canvas, room_w, room_h, images[0], 0, 0)
    for inst in instances:
        img = images[inst['image']]
        # GameMaker mirrors around the origin: the left edge is x - (width - ox).
        if inst['mirror']:
            dx = inst['x'] - (img['w'] - img['ox'])
        else:
            dx = inst['x'] - img['ox']
        blit(canvas, room_w, room_h, img, dx, inst['y'] - img['oy'], inst['mirror'])
    write_png(argv[2], room_w, room_h, canvas)
    print(f'{room_w}x{room_h}, {len(images)} images, {len(instances)} instances -> {argv[2]}')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
