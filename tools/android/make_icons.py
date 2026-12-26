"""The Android app's icons (mk9-lauta, 2026-12-26), from the project's own logo (app/src/brand/logo_1024.png): adaptive ones,
which each phone cuts in its own shape, and their one-colour layer for the themed icons of Android 13.

    python -X utf8 tools/android/make_icons.py [--sheet out/icons.png]      # needs Pillow

An adaptive icon is a square of 108 units: the phone shows the middle 72, and only a circle of 66 is always seen.
"""
import os
import sys

from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
RES = os.path.join(ROOT, 'app', 'android', 'app', 'src', 'main', 'res')
SIZE = 432  # xxxhdpi's 108 units; the phone makes the smaller ones of it
UNIT = SIZE / 108


def logo(width):
    im = Image.open(os.path.join(ROOT, 'app', 'src', 'brand', 'logo_1024.png')).convert('RGBA')
    im = im.crop(im.getchannel('A').getbbox())
    w = round(width * UNIT)
    return im.resize((w, round(im.height * w / im.width)), Image.LANCZOS)


def placed(im, middle_y):
    out = Image.new('RGBA', (SIZE, SIZE))
    out.alpha_composite(im, ((SIZE - im.width) // 2, round(middle_y * UNIT - im.height / 2)))
    return out


def shadowed(im):
    """With a soft dark edge, so that the letters stand out of the red behind them."""
    dark = Image.new('RGBA', im.size, (0, 0, 0, 0))
    dark.putalpha(im.getchannel('A').filter(ImageFilter.GaussianBlur(2.2 * UNIT)).point(lambda a: min(255, round(a * 0.9))))
    dark.alpha_composite(im)
    return dark


def one_colour(im):
    """White where the letters are bright: their black outline is left out."""
    r, g, b, a = im.split()
    bright = ImageChops.lighter(ImageChops.lighter(r, g), b).point(lambda v: max(0, min(255, (v - 60) * 4)))
    out = Image.new('RGBA', im.size, (255, 255, 255, 0))
    out.putalpha(ImageChops.multiply(bright, a))
    return out


def caption(text, height, middle_y):
    font = ImageFont.truetype(os.path.join(ROOT, 'app', 'thirdparty', 'barlow', 'BarlowCondensed-Bold.ttf'), round(height * UNIT))
    out = Image.new('RGBA', (SIZE, SIZE))
    ImageDraw.Draw(out).text((SIZE / 2, middle_y * UNIT), text, font=font, anchor='mm', fill=(244, 214, 150, 255),
                             stroke_width=round(0.8 * UNIT), stroke_fill=(10, 4, 3, 255))
    return out


def save(im, name):
    im.save(os.path.join(RES, 'mipmap-xxxhdpi', name + '.png'), optimize=True)


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)


def back(name, middle, edge):
    write(os.path.join(RES, 'drawable', name + '.xml'), f'''<?xml version="1.0" encoding="utf-8"?>
<!-- made by tools/android/make_icons.py -->
<shape xmlns:android="http://schemas.android.com/apk/res/android" android:shape="rectangle">
    <gradient android:type="radial" android:gradientRadius="62%p" android:centerX="0.5" android:centerY="0.46"
        android:startColor="{middle}" android:endColor="{edge}" />
</shape>
''')


def adaptive(name, back_name, front, mono):
    write(os.path.join(RES, 'mipmap-anydpi-v26', name + '.xml'), f'''<?xml version="1.0" encoding="utf-8"?>
<!-- made by tools/android/make_icons.py -->
<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">
    <background android:drawable="@drawable/{back_name}" />
    <foreground android:drawable="@mipmap/{front}" />
    <monochrome android:drawable="@mipmap/{mono}" />
</adaptive-icon>
''')


def sheet(path, icons):
    """How three phones cut them: a circle, a rounded square, a square."""
    def grad(middle, edge):
        im = Image.new('RGB', (SIZE, SIZE))
        px = im.load()
        for y in range(SIZE):
            for x in range(SIZE):
                d = min(1.0, ((x - SIZE * 0.5) ** 2 + (y - SIZE * 0.46) ** 2) ** 0.5 / (SIZE * 0.62))
                px[x, y] = tuple(round(m + (e - m) * d) for m, e in zip(middle, edge))
        return im
    out = Image.new('RGB', (4 * 320, 320 * len(icons)), (200, 205, 210))
    for row, (front, middle, edge) in enumerate(icons):
        whole = grad(middle, edge)
        whole.paste(front, (0, 0), front)
        cut = whole.crop((round(18 * UNIT), round(18 * UNIT), round(90 * UNIT), round(90 * UNIT)))
        for col, (kind, size) in enumerate((('circle', 288), ('round', 288), ('square', 288), ('circle', 96))):
            im = cut.resize((size, size), Image.LANCZOS)
            mask = Image.new('L', (size * 4, size * 4), 0)
            d = ImageDraw.Draw(mask)
            if kind == 'circle':
                d.ellipse((0, 0, size * 4 - 1, size * 4 - 1), fill=255)
            else:
                d.rounded_rectangle((0, 0, size * 4 - 1, size * 4 - 1), size * (1.0 if kind == 'round' else 0.2), fill=255)
            out.paste(im, (col * 320 + (320 - size) // 2, row * 320 + (320 - size) // 2), mask.resize((size, size), Image.LANCZOS))
    out.save(path)


def main():
    game = placed(logo(62), 54)
    logs = placed(logo(52), 47)
    logs_text = caption('LOGS', 17, 67)
    save(shadowed(game), 'ic_launcher_front')
    save(one_colour(game), 'ic_launcher_mono')
    with_text = shadowed(logs)
    with_text.alpha_composite(logs_text)
    save(with_text, 'ic_logs_front')
    mono = one_colour(logs)
    mono.alpha_composite(one_colour(logs_text))
    save(mono, 'ic_logs_mono')
    back('ic_launcher_back', '#FF7A1408', '#FF140504')
    back('ic_logs_back', '#FF4A4E54', '#FF0E0F11')
    adaptive('ic_launcher', 'ic_launcher_back', 'ic_launcher_front', 'ic_launcher_mono')
    adaptive('ic_logs', 'ic_logs_back', 'ic_logs_front', 'ic_logs_mono')
    if '--sheet' in sys.argv:
        sheet(sys.argv[sys.argv.index('--sheet') + 1],
              [(shadowed(game), (0x7A, 0x14, 0x08), (0x14, 0x05, 0x04)), (with_text, (0x4A, 0x4E, 0x54), (0x0E, 0x0F, 0x11)),
               (one_colour(game), (0x35, 0x4A, 0x60), (0x35, 0x4A, 0x60))])


main()
