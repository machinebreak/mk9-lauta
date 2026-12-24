#!/usr/bin/env python3
"""The pieces a costume's script names (meshes, materials, FX groups) that its package does not have.

    python tools/costumes/check_pieces.py <game>/Asset <folder with the costumes' packages> [costume ...]
        e.g. python tools/costumes/check_pieces.py assets/game_root/Asset out/vita_mk3 Reptile_E

A renamed object whose name stayed the same in the script is a piece without a mesh: the pack's v1 had one, the mask
Reptile takes off when he wins in his MK3 costume (issue #45). Prints one line per costume; exit code 1 if any lacks a
piece. A name of the original's that is not a piece (the fighter's own, "Mileena") can come out: look at it.
"""
import os
import re
import sys

from transplant import Model

# what each costume is built from (the others: the fighter's default package)
BUILT_FROM = {
    'Scorpion_D': 'Scorpion_C', 'SubZero_D': 'SubZero_C', 'Reptile_D': 'Reptile_C', 'Ermac_D': 'Ermac_C',
    'Scorpion_E': 'Scorpion_C', 'SubZero_E': 'SubZero_C', 'Reptile_E': 'Reptile_C', 'Ermac_E': 'Ermac_C',
    'Smoke_E': 'Smoke_D', 'Noob_E': 'Noob_D',
}


def read(path):
    """The strings of the package's script and the names of its objects (its own and the ones it imports)."""
    t = Model.load(path)
    t.build_index()
    objects = set()
    for ref in list(range(1, len(t.exports) + 1)) + [-i for i in range(1, len(t.imports) + 1)]:
        parts = t.path(ref).lower().split('.')
        objects.update((parts[0], parts[-1]))
    strings = set()
    for x in t.exports:
        if b'.mko' in x['data'][:64]:
            strings.update(m.group()[:-1].decode() for m in re.finditer(rb'[\x20-\x7e]{4,64}\0', x['data']))
    return strings, objects


def missing(game, folder, costume):
    original = BUILT_FROM.get(costume, costume.split('_')[0])
    strings0, objects0 = read(os.path.join(game, 'CHAR_%s.xxx' % original))
    strings, objects = read(os.path.join(folder, 'CHAR_%s.xxx' % costume))
    pieces = {s for s in strings0 if s.lower() in objects0}
    return sorted(s for s in strings if s.lower() not in objects and (s in pieces or re.search(r'_(sk|st|mic)$', s, re.I)))


def main():
    game, folder = sys.argv[1:3]
    costumes = sys.argv[3:] or sorted(f[5:-4] for f in os.listdir(folder) if re.fullmatch(r'CHAR_\w+\.xxx', f))
    bad = 0
    for costume in costumes:
        lost = missing(game, folder, costume)
        bad += bool(lost)
        print('%-12s %s' % (costume, 'MISSING: ' + ', '.join(lost) if lost else 'ok'))
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
