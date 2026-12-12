"""Turn the game exe icon into the 256x256 JPEG that elf2nro wants.

Usage:
    python tools/extract/pack_icon.py icon.png icon.jpg

The exe icon is small (32x32 here), so it is scaled up and put on black.
"""

import sys

from PIL import Image


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    image = Image.open(argv[1]).convert('RGBA')
    image = image.resize((256, 256), Image.LANCZOS)
    background = Image.new('RGB', (256, 256), (0, 0, 0))
    background.paste(image, (0, 0), image)
    background.save(argv[2], quality=95)
    print(f'{argv[2]}: 256x256')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
