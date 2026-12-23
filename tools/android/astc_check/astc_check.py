"""Measures the DXT textures the phones get as ASTC (render/bc_to_astc.h) against the originals, with ARM's own decoder.

    python tools/android/astc_check/astc_check.py [folder of dumped textures] [--astcenc path] [--worst folder]

The folder is what the game writes with --mk9_dump_textures_dir on a PC (its DXT blocks as they are); without one, only
made-up blocks are measured: every kind the format has, at random. For each format: the decibels between the original's
texels and the converted ones' (colour, alpha; 40 is hard to tell apart, 50 is a unit of difference here and there),
the worst texture and the time a block takes. astcenc is ARM's (https://github.com/ARM-software/astc-encoder), found in
../_tools/astcenc.
"""
import argparse
import collections
import glob
import os
import random
import re
import struct
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
OUT = os.path.join(ROOT, "out", "astc_check")
KINDS = {18: "dxt1", 19: "dxt3", 20: "dxt5", 51: "dxt1", 52: "dxt3", 53: "dxt5"}  # the Xbox 360's formats


def build():
    os.makedirs(OUT, exist_ok=True)
    exe = os.path.join(OUT, "astc_check.exe")
    sources = [os.path.join(HERE, "astc_check.cpp"), os.path.join(ROOT, "app", "src", "renut_engine", "gpu", "render", "bc_to_astc.cpp")]
    if not os.path.exists(exe) or any(os.path.getmtime(s) > os.path.getmtime(exe) for s in sources):
        script = ". '%s'; clang-cl /nologo /O2 /EHsc /std:c++20 /D_CRT_SECURE_NO_WARNINGS '/I%s' %s '/Fe:%s' '/Fo:%s\\'; exit $LASTEXITCODE" % (
            os.path.join(ROOT, "tools", "win", "env.ps1"), os.path.join(ROOT, "app", "src"),
            " ".join("'%s'" % s for s in sources), exe, OUT)
        if subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", script]).returncode:
            sys.exit("astc_check did not build")
    return exe


def made_up(kind, sort, across, down, rng):
    """Blocks of a sort: near and far colours, all the indices or a few, alphas flat ("one alpha") and not."""
    out = bytearray()
    for _ in range(across * down):
        base = [rng.randrange(32), rng.randrange(64), rng.randrange(32)]
        spread = rng.choice((0, 1, 3, 8, 31))
        ends = []
        for _ in range(2):
            c = [min(m, max(0, v + rng.randint(-spread, spread) * (1 + (m == 63)))) for v, m in zip(base, (31, 63, 31))]
            ends.append(c[0] << 11 | c[1] << 5 | c[2])
        few = rng.choice(([0, 1, 2, 3], [0, 1, 2], [0, 1], [2], [0, 3], [1, 2, 3]))
        if kind == "dxt1" and sort == "four colours":
            ends.sort(reverse=True)
            ends[0] += ends[0] == ends[1] and ends[0] < 0xFFFF
        elif kind == "dxt1":
            ends.sort()
            few = [0, 1, 2] if sort == "three colours" else few + [3]
        colour = struct.pack("<HHI", ends[0], ends[1], sum(rng.choice(few) << (2 * i) for i in range(16)))
        if kind == "dxt3":
            flat, a = sort == "one alpha", rng.randrange(16)
            out += bytes((a * 17 if flat else rng.randrange(256)) for _ in range(8))
        elif kind == "dxt5":
            a = [rng.randrange(256), rng.randrange(256)]
            if sort == "one alpha":
                a[1] = a[0]
            top = 6 if sort == "one alpha" else 8  # (6 and 7 are 0 and 255 where the first end is not the greater)
            out += bytes(a) + sum((rng.randrange(top) << (3 * i)) for i in range(16)).to_bytes(6, "little")
        out += colour
    return bytes(out)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", nargs="?")
    parser.add_argument("--astcenc", default=os.path.join(ROOT, "..", "_tools", "astcenc", "bin", "astcenc-avx2.exe"))
    parser.add_argument("--worst", help="writes the worst textures there, the original beside the converted one")
    options = parser.parse_args()
    exe = build()
    folder = tempfile.TemporaryDirectory(prefix="astc_check")  # (it goes with the variable: at the end)
    work = folder.name
    totals = collections.defaultdict(lambda: [0, 0.0, 0.0, 0.0, 0])  # texels, colour's squares, alpha's, ns, blocks
    each = []

    def measure(name, kind, width, height, blocks):
        paths = [os.path.join(work, n) for n in ("in.bin", "out.astc", "out.rgba", "out.tga")]
        open(paths[0], "wb").write(blocks)
        ran = subprocess.run([exe, kind, str(width), str(height)] + paths[:3], capture_output=True, text=True)
        if ran.returncode:
            sys.exit(ran.stderr)
        decoded = subprocess.run([options.astcenc, "-dl", paths[1], paths[3], "-silent"], capture_output=True, text=True)
        if decoded.returncode:
            sys.exit(decoded.stdout + decoded.stderr)
        got = np.asarray(Image.open(paths[3]).convert("RGBA")).astype(int)
        want = np.fromfile(paths[2], np.uint8).reshape(height, width, 4).astype(int)
        squares = (got - want) ** 2
        colour, alpha = float(squares[:, :, :3].sum()), float(squares[:, :, 3].sum())
        total = totals[(kind, name if name.startswith("made up") else "the game's")]
        total[0] += width * height
        total[1] += colour
        total[2] += alpha
        total[3] += float(ran.stdout) * len(blocks) / (8 if kind == "dxt1" else 16)
        total[4] += len(blocks) // (8 if kind == "dxt1" else 16)
        each.append(((colour + alpha) / (width * height * 4), name, kind, got.astype(np.uint8), want.astype(np.uint8)))
        each.sort(key=lambda e: -e[0])
        del each[12:]

    rng = random.Random(9)
    for kind, sorts in (("dxt1", ("four colours", "three colours", "three and transparent")),
                        ("dxt3", ("one alpha", "alphas")), ("dxt5", ("one alpha", "alphas"))):
        for sort in sorts:
            measure("made up, " + sort, kind, 512, 512, made_up(kind, sort, 128, 128, rng))
    for path in sorted(glob.glob(os.path.join(options.folder, "*.bin"))) if options.folder else []:
        m = re.match(r"([0-9A-F]+)_(\d+)x(\d+)_f(\d+)_h\d+_b(\d+)_p(\d+)_d0\.bin$", os.path.basename(path))
        if not m or int(m.group(4)) not in KINDS:
            continue
        width, height, block, pitch = (int(m.group(i)) for i in (2, 3, 5, 6))
        data = np.fromfile(path, np.uint8)
        row = (width + 3) // 4 * block
        blocks = data[:len(data) // pitch * pitch].reshape(-1, pitch)[:(height + 3) // 4, :row].tobytes()
        measure(os.path.basename(path), KINDS[int(m.group(4))], width, height, blocks)

    def decibels(squares, count):
        return "exact" if not squares else "%.1f dB" % (10 * np.log10(255 ** 2 * count / squares))

    for (kind, name), (texels, colour, alpha, ns, blocks) in sorted(totals.items()):
        print("%s, %s: %.1f M texels, colour %s, alpha %s, %.0f ns a block" % (
            kind, name, texels / 1e6, decibels(colour, texels * 3), decibels(alpha, texels), ns / blocks))
    for error, name, kind, got, want in each[:6]:
        print("  worst: %s %s %s" % (name, kind, decibels(error * 4, 4)))
    if options.worst:
        os.makedirs(options.worst, exist_ok=True)
        for i, (error, name, kind, got, want) in enumerate(each):
            for part, pick in (("colour", slice(0, 3)), ("alpha", 3)):
                Image.fromarray(np.hstack([want[:, :, pick], got[:, :, pick]])).save(
                    os.path.join(options.worst, "%02d_%s_%s.png" % (i, os.path.splitext(name)[0].replace(" ", "_"), part)))


if __name__ == "__main__":
    main()
