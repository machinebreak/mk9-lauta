"""Makes the Android launcher icons (app/android/app/src/main/res/mipmap-*/ic_launcher.png) from app/icon.jpg,
the same picture as the PC build's window icon: centre square crop, rounded corners, one PNG per screen density.

    python tools/android/make_icons.py
"""
import pathlib

from PIL import Image, ImageDraw

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'app' / 'icon.jpg'
RES = ROOT / 'app' / 'android' / 'app' / 'src' / 'main' / 'res'
DENSITIES = {'mdpi': 48, 'hdpi': 72, 'xhdpi': 96, 'xxhdpi': 144, 'xxxhdpi': 192}


def main():
    image = Image.open(SOURCE).convert('RGBA')
    side = min(image.size)
    left = (image.width - side) // 2
    top = (image.height - side) // 2
    square = image.crop((left, top, left + side, top + side))
    for name, size in DENSITIES.items():
        icon = square.resize((size, size), Image.LANCZOS)
        # rounded corners (radius 18 % of the side), drawn at 4x and scaled down for smooth edges
        mask = Image.new('L', (size * 4, size * 4), 0)
        ImageDraw.Draw(mask).rounded_rectangle((0, 0, size * 4 - 1, size * 4 - 1), radius=int(size * 4 * 0.18),
                                               fill=255)
        icon.putalpha(mask.resize((size, size), Image.LANCZOS))
        folder = RES / f'mipmap-{name}'
        folder.mkdir(parents=True, exist_ok=True)
        icon.save(folder / 'ic_launcher.png', optimize=True)
        print(folder / 'ic_launcher.png', size)


if __name__ == '__main__':
    main()
