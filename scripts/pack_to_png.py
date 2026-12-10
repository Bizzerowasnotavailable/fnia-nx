"""Debug: turn a stage1.bin pack back into a PNG so the pixels can be eyeballed."""

import struct
import sys
import zlib


def main(argv):
    src, dst = argv[1], argv[2]
    data = open(src, 'rb').read()
    assert data[:4] == b'FNIA'
    w, h, fmt = struct.unpack('<III', data[4:16])
    assert fmt == 1
    pixels = data[16:16 + w * h * 4]
    stride = w * 4
    raw = b''.join(b'\x00' + pixels[y * stride:(y + 1) * stride] for y in range(h))

    def chunk(tag, body):
        return (struct.pack('>I', len(body)) + tag + body
                + struct.pack('>I', zlib.crc32(tag + body) & 0xFFFFFFFF))

    png = b'\x89PNG\r\n\x1a\n'
    png += chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 6))
    png += chunk(b'IEND', b'')
    open(dst, 'wb').write(png)
    print(w, h, '->', dst)


if __name__ == '__main__':
    main(sys.argv)
