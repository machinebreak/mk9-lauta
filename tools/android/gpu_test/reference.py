"""The reference of the GPU's test (app/src/renut_engine/gpu/render/gpu_self_test.h): what right drivers draw.

  python -X utf8 tools/android/gpu_test/reference.py out/pc/gpu_test_seeds_A.bin out/pc/gpu_test_seeds_B.bin ...
         [--out out/pc/gpu_test_reference.bin] [--speed MS] [--processor MS]

Each file is one driver's (mk9 --mk9_gpu_test=seeds): every pipeline of the list drawn with 16 sets of made-up constants
and triangles. For each pipeline the reference keeps the set that says most of what its shaders do (it draws on all of the
tile, with several colours) among those all the drivers draw alike; a pipeline without one is marked: a phone that differs
there is not at fault. A set whose picture changes with the data next to the pipeline's own is not used. --speed and --processor: the PC's own times, from a report of its (logs/gpu_test_*.txt), which a
phone's are told next to.
"""
import argparse
import collections
import struct
import sys

SEEDS, REFERENCE = 0x3153474D, 0x3352474D
UNSTEADY = 0x80000000  # of a tile's drawn pixels
CELLS = 16
SPEED = 24
BACKGROUND = (64, 128, 191, 128)  # the tile as it is cleared


class Seeds:
    def __init__(self, path):
        data = open(path, 'rb').read()
        magic, self.count, self.seeds, _, gpu = struct.unpack_from('<4I112s', data, 0)
        if magic != SEEDS:
            sys.exit(f'{path}: not a file of seeds')
        self.path, self.data = path, data
        self.gpu = gpu.split(b'\0')[0].decode()
        self.about = [struct.unpack_from('<QBB', data, 128 + 16 * i) for i in range(self.count)]
        self.place = {hash_: i for i, (hash_, _, _) in enumerate(self.about)}
        self.tiles = 128 + 16 * self.count

    def tile(self, seed, hash_):
        at = self.tiles + 68 * (seed * self.count + self.place[hash_])
        return self.data[at:at + 64], struct.unpack_from('<I', self.data, at + 64)[0]


def difference(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def score(tile, drawn, seed):
    """How much a tile says: all of it drawn on, several colours, neither black nor white; no triangles' edges, where
    drivers may differ by a pixel."""
    spread = ends = 0
    for c in range(3):
        values = tile[c::4]
        spread = max(spread, max(values) - min(values))
        ends += sum(v < 4 or v > 251 for v in values)
    return drawn / 256 + 0.6 * min(1.0, spread / 64) - 0.5 * ends / (3 * CELLS) + (0.0 if seed & 8 else 0.3)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('files', nargs='+')
    parser.add_argument('--out', default='out/pc/gpu_test_reference.bin')
    parser.add_argument('--speed', type=float, default=0.0)
    parser.add_argument('--processor', type=float, default=0.0)
    args = parser.parse_args()
    drivers = [Seeds(path) for path in args.files]
    for d in drivers:
        print(f'{d.path}: {d.gpu}, {d.count} pipelines, {sum(made for _, made, _ in d.about)} made')
    first = drivers[0]
    records, by_seed, histogram = [], collections.Counter(), collections.Counter()
    unstable = blank = speed = 0
    for hash_, made, can_time in first.about:
        others = [d for d in drivers[1:] if hash_ in d.place and d.about[d.place[hash_]][1]]
        best = None
        for seed in range(first.seeds):
            tile, drawn = first.tile(seed, hash_)
            steady = not any(d.tile(seed, hash_)[1] & UNSTEADY for d in [first] + others)
            apart = max((difference(tile, d.tile(seed, hash_)[0]) for d in others), default=0) if steady else 255
            drawn &= ~UNSTEADY
            histogram[min(apart, 40)] += 1
            # alike comes first, then what it says
            key = (0 if apart <= 3 else -1 if apart <= 6 else -2 if apart <= 12 else -3, score(tile, drawn, seed))
            if best is None or key > best[0]:
                best = (key, seed, tile, drawn, apart)
        _, seed, tile, drawn, apart = best
        flags = 1 if apart > 6 else 0
        unstable += flags
        blank += drawn == 0
        if can_time and drawn == 256 and not seed & 8 and not flags and speed < SPEED:
            flags |= 2
            speed += 1
        by_seed[seed] += 1
        records.append(struct.pack('<QBB6x', hash_, seed, flags) + tile)
    gpus = ', '.join(d.gpu for d in drivers).encode()[:111]
    with open(args.out, 'wb') as out:
        out.write(struct.pack('<IIff112s', REFERENCE, len(records), args.speed, args.processor, gpus))
        out.write(b''.join(records))
    print(f'{args.out}: {len(records)} pipelines, {blank} that draw nothing with any set, {unstable} where the drivers differ, '
          f'{speed} to time')
    print('sets:', dict(sorted(by_seed.items())))
    total = sum(histogram.values())
    print('drivers alike (difference: share of all tiles):',
          ', '.join(f'{k}{"+" if k == 40 else ""}: {100 * v / total:.1f} %' for k, v in sorted(histogram.items())[:12]))


if __name__ == '__main__':
    main()
