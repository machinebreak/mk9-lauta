"""Draws the Android touch controls' art (docs/android/plan.md, 8.2): original MK-style buttons, made here from shapes
and light, no picture taken from anywhere. Each control: an aged bronze ring with rivets around a sunken blood-red
disc, with the number or icon engraved in gold; a "pressed" twin that glows. Output: one atlas PNG and its JSON
(names -> rectangles) that the game draws its overlay from, and with --preview a mock-up over a game screenshot.

    python tools/android/make_touch_assets.py [--preview <screenshot.png> <out.png>]
"""
import json
import math
import pathlib
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[2]
OUT_DIR = ROOT / 'app' / 'src' / 'touch'
FONT = ROOT / 'app' / 'thirdparty' / 'barlow' / 'BarlowCondensed-Bold.ttf'
SIZE = 256          # each control's cell in the atlas
SS = 2              # supersampling
LIGHT = np.array([-0.55, -0.65, 0.75])
LIGHT = LIGHT / np.linalg.norm(LIGHT)

BRONZE_DARK = np.array([46, 30, 16], np.float32)
BRONZE_MID = np.array([132, 94, 48], np.float32)
BRONZE_HI = np.array([236, 200, 132], np.float32)
RED_CORE = np.array([176, 22, 26], np.float32)
RED_EDGE = np.array([58, 6, 8], np.float32)
GOLD_LO = np.array([150, 104, 36], np.float32)
GOLD_HI = np.array([255, 226, 150], np.float32)


def grid(n):
    c = (n - 1) / 2.0
    y, x = np.mgrid[0:n, 0:n].astype(np.float32)
    return (x - c) / (n / 2.0), (y - c) / (n / 2.0)


def shade(normal_x, normal_y, normal_z, base_lo, base_mid, base_hi, shininess=24.0, spec_k=0.55):
    n = np.stack([normal_x, normal_y, normal_z], -1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True) + 1e-6
    diffuse = np.clip((n * LIGHT).sum(-1), 0.0, 1.0)
    half = LIGHT + np.array([0.0, 0.0, 1.0])
    half /= np.linalg.norm(half)
    spec = np.clip((n * half).sum(-1), 0.0, 1.0) ** shininess
    color = base_lo + (base_mid - base_lo) * diffuse[..., None] * 1.25
    color += (base_hi - base_mid) * spec[..., None] * spec_k * 2.0
    return np.clip(color, 0, 255)


def noise(n, seed, scale):
    rng = np.random.default_rng(seed)
    small = rng.random((max(2, n // scale), max(2, n // scale))).astype(np.float32)
    return np.asarray(Image.fromarray((small * 255).astype(np.uint8)).resize((n, n), Image.BICUBIC),
                      np.float32) / 255.0


def control(glyph_mask=None, pressed=False, ring_width=0.13, rivets=8, seed=1, square=False):
    """One round (or rounded-square) control: RGBA float array, SIZE*SS square."""
    n = SIZE * SS
    x, y = grid(n)
    if square:
        r = np.maximum(np.abs(x), np.abs(y)) * 0.92 + 0.08 * np.hypot(x, y)  # a rounded square's "radius"
    else:
        r = np.hypot(x, y)
    theta = np.arctan2(y, x)
    outer, inner = 0.96, 0.96 - ring_width * 2
    rgba = np.zeros((n, n, 4), np.float32)

    # --- the ring: a bevel lit from the top left, brushed in circles, darker where it is worn -------------------------
    ring = (r <= outer) & (r >= inner)
    t = np.clip((r - inner) / (outer - inner), 0, 1)
    height_slope = np.cos(np.pi * t)  # rising, flat, falling
    nx = -np.cos(theta) * height_slope * 0.9
    ny = -np.sin(theta) * height_slope * 0.9
    nz = np.sin(np.pi * t) * 0.8 + 0.25
    metal = shade(nx, ny, nz, BRONZE_DARK, BRONZE_MID, BRONZE_HI)
    brushed = noise(n, seed, 3) * 0.5 + noise(n, seed + 7, 40) * 0.5
    streaks = 0.85 + 0.3 * (np.sin(theta * 90 + noise(n, seed + 3, 8) * 6) * 0.5 + 0.5) * brushed
    metal *= streaks[..., None]
    wear = noise(n, seed + 11, 24)
    metal = metal * (0.75 + 0.25 * wear[..., None])
    rgba[ring, :3] = metal[ring]
    rgba[ring, 3] = 1.0

    # rivets: small domes on the ring's middle line
    for k in range(rivets):
        a = (k + 0.5) * 2 * np.pi / rivets
        cx, cy = math.cos(a) * (outer + inner) / 2, math.sin(a) * (outer + inner) / 2
        rr = np.hypot(x - cx, y - cy) / (ring_width * 0.42)
        dome = rr <= 1.0
        dz = np.sqrt(np.clip(1 - rr ** 2, 0, 1))
        rivet = shade((x - cx) / (ring_width * 0.42), (y - cy) / (ring_width * 0.42), dz + 0.05,
                      BRONZE_DARK * 0.8, BRONZE_MID * 1.1, BRONZE_HI, shininess=40, spec_k=0.9)
        rgba[dome, :3] = rivet[dome]

    # --- the sunken disc: blood red, lit from inside, a shadow under the ring's inner lip -----------------------------
    disc = r < inner
    d = r / inner
    core = RED_CORE * (1.35 if pressed else 1.0)
    red = core + (RED_EDGE - core) * np.clip(d ** 1.6, 0, 1)[..., None]
    grain = 0.82 + 0.18 * noise(n, seed + 21, 5) + 0.12 * (noise(n, seed + 23, 18) - 0.5)
    red *= grain[..., None]
    lip = np.clip((d - 0.82) / 0.18, 0, 1) ** 2  # the inner shadow
    red *= (1 - 0.65 * lip)[..., None]
    rgba[disc, :3] = np.clip(red[disc], 0, 255)
    rgba[disc, 3] = 1.0

    # --- the engraved glyph: a dark cut, then gold lit from above ----------------------------------------------------
    if glyph_mask is not None:
        m = np.asarray(glyph_mask.resize((n, n), Image.LANCZOS), np.float32) / 255.0
        shadow = np.asarray(glyph_mask.resize((n, n), Image.LANCZOS).filter(ImageFilter.GaussianBlur(n * 0.012)),
                            np.float32) / 255.0
        sh = np.roll(np.roll(shadow, int(n * 0.012), 0), int(n * 0.008), 1)
        rgba[..., :3] *= (1 - 0.7 * sh * disc)[..., None]
        gold_t = np.clip((y + 0.6) / 1.2, 0, 1)
        gold = GOLD_HI + (GOLD_LO - GOLD_HI) * gold_t[..., None]
        gold *= (0.9 + 0.1 * noise(n, seed + 31, 4))[..., None]
        if pressed:
            gold = np.clip(gold * 1.15 + 20, 0, 255)
        rgba[..., :3] = rgba[..., :3] * (1 - m[..., None]) + gold * m[..., None]

    # --- pressed: a fire-orange glow around the ring -----------------------------------------------------------------
    if pressed:
        glow = np.clip(1 - np.abs(r - outer) / 0.12, 0, 1) ** 2 * (r > outer * 0.97)
        add = np.array([255, 120, 30], np.float32)
        rgba[..., :3] = np.where(glow[..., None] > rgba[..., 3:4] * 0,
                                 rgba[..., :3] * (1 - glow[..., None] * (1 - rgba[..., 3:4])) + add * glow[..., None]
                                 * (1 - rgba[..., 3:4]), rgba[..., :3])
        rgba[..., 3] = np.maximum(rgba[..., 3], glow * 0.85)

    # antialiased edge
    edge = np.clip((outer - r) * n / 2.0, 0, 1) if not pressed else np.ones_like(r)
    rgba[..., 3] *= np.where(r <= outer, edge, 1.0 if pressed else 0.0)
    return rgba


def to_image(rgba):
    img = Image.fromarray(np.clip(rgba * [1, 1, 1, 255], 0, 255).astype(np.uint8), 'RGBA')
    return img.resize((SIZE, SIZE), Image.LANCZOS)


# --- glyphs (white on black masks, SIZE*4 to stay smooth) ----------------------------------------------------------
G = SIZE * 4


def mask():
    return Image.new('L', (G, G), 0)


def text_glyph(text, size=0.5):
    m = mask()
    d = ImageDraw.Draw(m)
    font = ImageFont.truetype(str(FONT), int(G * size))
    box = d.textbbox((0, 0), text, font=font)
    w, h = box[2] - box[0], box[3] - box[1]
    d.text(((G - w) / 2 - box[0], (G - h) / 2 - box[1]), text, fill=255, font=font)
    return m


def shield():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    pts = [(c - G * .2, c - G * .2), (c, c - G * .26), (c + G * .2, c - G * .2), (c + G * .19, c + G * .02),
           (c, c + G * .25), (c - G * .19, c + G * .02)]
    d.polygon(pts, fill=255)
    inner = [(c - G * .13, c - G * .15), (c, c - G * .19), (c + G * .13, c - G * .15), (c + G * .12, c + G * .01),
             (c, c + G * .17), (c - G * .12, c + G * .01)]
    d.polygon(inner, fill=0)
    d.line([(c, c - G * .15), (c, c + G * .13)], fill=255, width=int(G * .035))
    return m


def arrow_arc(d, c, radius, start, end, width, head_at_end=True):
    d.arc([c - radius, c - radius, c + radius, c + radius], start, end, fill=255, width=width)
    a = math.radians(end if head_at_end else start)
    tip = (c + math.cos(a) * radius, c + math.sin(a) * radius)
    tangent = a + (math.pi / 2 if head_at_end else -math.pi / 2)
    s = width * 1.8
    p1 = (tip[0] + math.cos(tangent) * s, tip[1] + math.sin(tangent) * s)
    p2 = (tip[0] + math.cos(a) * s * 0.8 - math.cos(tangent) * s * 0.2, tip[1] + math.sin(a) * s * 0.8
          - math.sin(tangent) * s * 0.2)
    p3 = (tip[0] - math.cos(a) * s * 0.8 - math.cos(tangent) * s * 0.2, tip[1] - math.sin(a) * s * 0.8
          - math.sin(tangent) * s * 0.2)
    d.polygon([p1, p2, p3], fill=255)


def flip():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    arrow_arc(d, c, G * .2, 200, 340, int(G * .045))
    arrow_arc(d, c, G * .2, 20, 160, int(G * .045))
    return m


def grab():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    w = int(G * .05)
    # two claws closing on a centre: hooks
    for sx in (-1, 1):
        d.arc([c + sx * G * .05 - G * .2, c - G * .2, c + sx * G * .05 + G * .2, c + G * .2],
              90 + (0 if sx < 0 else 180) - 60, 90 + (0 if sx < 0 else 180) + 60, fill=255, width=w)
    d.ellipse([c - G * .06, c - G * .06, c + G * .06, c + G * .06], fill=255)
    return m


def skull():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    d.ellipse([c - G * .2, c - G * .23, c + G * .2, c + G * .12], fill=255)
    d.rounded_rectangle([c - G * .12, c + G * .02, c + G * .12, c + G * .22], radius=G * .03, fill=255)
    for sx in (-1, 1):
        d.ellipse([c + sx * G * .085 - G * .065, c - G * .09, c + sx * G * .085 + G * .065, c + G * .03], fill=0)
    d.polygon([(c, c + G * .03), (c - G * .03, c + G * .09), (c + G * .03, c + G * .09)], fill=0)
    for k in range(-2, 3):
        d.line([(c + k * G * .045, c + G * .14), (c + k * G * .045, c + G * .22)], fill=0, width=int(G * .018))
    return m


def tag():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    w = int(G * .045)
    for sy, direction in ((-1, 1), (1, -1)):
        yy = c + sy * G * .08
        d.line([(c - G * .2, yy), (c + G * .2, yy)], fill=255, width=w)
        tip = c + direction * G * .23
        d.polygon([(tip, yy), (tip - direction * G * .09, yy - G * .07), (tip - direction * G * .09, yy + G * .07)],
                  fill=255)
    return m


def pause():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    for sx in (-1, 1):
        d.rounded_rectangle([c + sx * G * .08 - G * .045, c - G * .17, c + sx * G * .08 + G * .045, c + G * .17],
                            radius=G * .02, fill=255)
    return m


def menu():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    for k in (-1, 0, 1):
        d.rounded_rectangle([c - G * .17, c + k * G * .1 - G * .03, c + G * .17, c + k * G * .1 + G * .03],
                            radius=G * .02, fill=255)
    return m


def bubble():
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    d.rounded_rectangle([c - G * .22, c - G * .19, c + G * .22, c + G * .10], radius=G * .06, fill=255)
    d.polygon([(c - G * .13, c + G * .08), (c + G * .01, c + G * .08), (c - G * .13, c + G * .22)], fill=255)
    for k in (-1, 0, 1):
        x = c + k * G * .11
        d.ellipse([x - G * .032, c - G * .077, x + G * .032, c - G * .013], fill=0)
    return m


def chevron(direction):
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    pts = [(c - G * .16, c + G * .08), (c, c - G * .1), (c + G * .16, c + G * .08), (c + G * .1, c + G * .13),
           (c, c + G * .02), (c - G * .1, c + G * .13)]
    d.polygon(pts, fill=255)
    return m.rotate({'up': 0, 'right': -90, 'down': 180, 'left': 90}[direction])


def emblem():
    """The stick's knob: an original four-pointed star in a ring (not any game's logo)."""
    m = mask()
    d = ImageDraw.Draw(m)
    c = G / 2
    pts = []
    for k in range(8):
        a = k * math.pi / 4 - math.pi / 2
        rad = G * (.24 if k % 2 == 0 else .07)
        pts.append((c + math.cos(a) * rad, c + math.sin(a) * rad))
    d.polygon(pts, fill=255)
    d.ellipse([c - G * .045, c - G * .045, c + G * .045, c + G * .045], fill=0)
    return m


CONTROLS = {
    'fp': lambda: text_glyph('1', .52), 'bp': lambda: text_glyph('2', .52), 'fk': lambda: text_glyph('3', .52),
    'bk': lambda: text_glyph('4', .52), 'block': shield, 'throw': grab, 'flip': flip, 'xray': skull, 'tag': tag,
    'pause': pause, 'menu': menu, 'stick': emblem,
    'up': lambda: chevron('up'), 'down': lambda: chevron('down'), 'left': lambda: chevron('left'),
    'right': lambda: chevron('right'),
}


def build():
    cells = []
    for i, (name, glyph) in enumerate(CONTROLS.items()):
        square = name in ('up', 'down', 'left', 'right')
        ring = .10 if name in ('pause', 'menu') else .13
        for pressed in (False, True):
            img = to_image(control(glyph(), pressed=pressed, ring_width=ring, rivets=0 if square else 8, seed=i * 13 + 5,
                                   square=square))
            cells.append((f'{name}{"_on" if pressed else ""}', img))
    # the stick's base: a wide bronze ring with notches, no disc fill (the field shows through, half-dark)
    base = control(None, ring_width=.07, rivets=12, seed=99)
    n = SIZE * SS
    x, y = grid(n)
    r = np.hypot(x, y)
    inside = r < 0.96 - .14
    base[inside, :3] = base[inside, :3] * 0.35
    base[inside, 3] = 0.35
    cells.append(('stick_base', to_image(base)))
    # the session's chat (after the rest: the cells' order is mk9_touch.cpp's)
    for pressed in (False, True):
        cells.append(('chat_on' if pressed else 'chat',
                      to_image(control(bubble(), pressed=pressed, ring_width=.10, rivets=8, seed=213))))
    cols = 8
    rows = math.ceil(len(cells) / cols)
    atlas = Image.new('RGBA', (cols * SIZE, rows * SIZE), (0, 0, 0, 0))
    rects = {}
    for k, (name, img) in enumerate(cells):
        x0, y0 = (k % cols) * SIZE, (k // cols) * SIZE
        atlas.paste(img, (x0, y0))
        rects[name] = [x0, y0, SIZE, SIZE]
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    atlas.save(OUT_DIR / 'touch_controls.png', optimize=True)
    (OUT_DIR / 'touch_controls.json').write_text(json.dumps({'cell': SIZE, 'rects': rects}, indent=1), 'utf-8')
    print(OUT_DIR / 'touch_controls.png', atlas.size, len(cells), 'cells')
    return dict(cells)


def preview(cells, shot_path, out_path):
    shot = Image.open(shot_path).convert('RGBA')
    W, H = shot.size
    u = H / 1080.0
    layer = Image.new('RGBA', shot.size, (0, 0, 0, 0))
    font = ImageFont.truetype(str(FONT), int(26 * u))

    def put(name, cx, cy, size, label=None):
        img = cells[name].resize((int(size * u), int(size * u)), Image.LANCZOS)
        layer.alpha_composite(img, (int(cx * u - img.width / 2), int(cy * u - img.height / 2)))
        if label:
            d = ImageDraw.Draw(layer)
            box = d.textbbox((0, 0), label, font=font)
            tx, ty = cx * u - (box[2] - box[0]) / 2, cy * u + img.height / 2 + 2 * u
            d.text((tx + 2, ty + 2), label, font=font, fill=(0, 0, 0, 200))
            d.text((tx, ty), label, font=font, fill=(236, 214, 160, 255))

    x_right = W / u
    # the stick, bottom left
    put('stick_base', 250, 840, 330)
    put('stick', 250, 840, 150)
    # the four attacks: a diamond, bottom right
    put('fp', x_right - 430, 620, 150, 'GOLPE ADELANTE')
    put('bp', x_right - 250, 520, 150, 'GOLPE ATRÁS')
    put('fk', x_right - 430, 860, 150, 'PATADA ADELANTE')
    put('bk', x_right - 250, 760, 150, 'PATADA ATRÁS')
    put('block', x_right - 110, 620, 130, 'BLOQUEO')
    put('throw', x_right - 110, 400, 110, 'AGARRE')
    put('flip', x_right - 250, 320, 100, 'POSTURA')
    put('xray', x_right - 430, 410, 110, 'X-RAY')
    put('tag', x_right - 110, 830, 100, 'PAREJA')
    put('pause', W / u / 2 + 90, 120, 90)
    put('menu', W / u / 2 - 90, 120, 90)
    out = shot.copy()
    faded = layer.copy()
    faded.putalpha(faded.getchannel('A').point(lambda a: int(a * 0.88)))
    out.alpha_composite(faded)
    out.convert('RGB').save(out_path, quality=92)
    print(out_path)


if __name__ == '__main__':
    cells = build()
    if len(sys.argv) == 4 and sys.argv[1] == '--preview':
        preview(cells, sys.argv[2], sys.argv[3])
