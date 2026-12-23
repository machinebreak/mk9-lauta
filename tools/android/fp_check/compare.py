# Lines up the results of fp_check on x86 and on arm64 (run.sh). For each instruction that differs: with which input
# classes, whether only the bits of a NaN differ, how often, how many times the game uses it, and the first case.
#
#   python3 tools/android/fp_check/compare.py out/fp_check [--all]
import os
import re
import struct
import subprocess
import sys

folder = sys.argv[1]
every = '--all' in sys.argv
CLASSES = ['normal', 'extreme', 'denormal', 'infinite', 'nan', 'bits']


def load(path):
    data = open(path, 'rb').read()
    magic, ops, classes, inputs = struct.unpack_from('<4I', data)
    assert magic == 0x46504331
    return ops, classes, inputs, memoryview(data)[16:].cast('I')


ops, classes, inputs, x = load(folder + '/x64.bin')
same = load(folder + '/arm64.bin')
assert same[:3] == (ops, classes, inputs)
a = same[3]
info = re.findall(r'^OP\((\d+), "([^"]+)", (\d+), "([^"]+)", (true|false), (\w+)\)\n\{\n(.*?)\n\}\nOP_END', open(folder + '/ops.inc', encoding='utf-8').read(), re.S | re.M)


def show(op, cls, i):
    out = []
    for cmd in ([folder + '/fp_check_x64'], [os.environ['QEMU'], folder + '/fp_check_arm64']):
        out.append(subprocess.run(cmd + ['--show', str(op), str(cls), str(i)], capture_output=True, text=True).stdout.splitlines())
    fields = lambda line: dict(p.split('=', 1) for p in line.split()[1:])
    before, px, pa = fields(out[0][0]), fields(out[0][1]), fields(out[1][1])
    assert before == fields(out[1][0]), 'the inputs differ'
    text = []
    for k in px:
        if px[k] != pa[k]:
            text.append('%s: x86 %s, arm %s' % (k, px[k], pa[k]))
    used = sorted(set(re.findall(r'ctx\.([rfv]\d+|cr\d+|xer)', info[op][6])))
    flush = {'kFlushOn': True, 'kFlushOff': False}.get(info[op][5], bool(i & 1))
    text.append('inputs ' + ' '.join('%s=%s' % (k, before[k]) for k in used if k in before) + (' (flush mode before)' if flush else ''))
    return text


stride = inputs * 2
clean = 0
rows = []
for op in range(ops):
    real, nan = [0] * classes, [0] * classes
    first_real = first_nan = None
    for cls in range(classes):
        at = (op * classes + cls) * stride
        bx, ba = x[at:at + stride], a[at:at + stride]
        if bx == ba:
            continue
        for i in range(inputs):
            if bx[2 * i + 1] != ba[2 * i + 1]:
                real[cls] += 1
                first_real = first_real or (cls, i)
            elif bx[2 * i] != ba[2 * i]:
                nan[cls] += 1
                first_nan = first_nan or (cls, i)
    if not any(real) and not any(nan):
        clean += 1
        continue
    rows.append((op, real, nan, first_real, first_nan))

print('%d of %d instructions give the same bits with every input (%d inputs of each class: %s)' % (
    clean, ops, inputs, ', '.join(CLASSES)))
only_nan = [r for r in rows if not any(r[1])]
print('%d differ only in the bits of a NaN; %d differ in a value' % (len(only_nan), len(rows) - len(only_nan)))
for title, some in (('A VALUE DIFFERS', [r for r in rows if any(r[1])]), ('ONLY A NAN\'S BITS DIFFER', only_nan)):
    print('\n== ' + title)
    shown = {}
    for op, real, nan, first_real, first_nan in some:
        name, uses = info[op][1], int(info[op][2])
        counts = real if any(real) else nan
        first = first_real or first_nan
        key = (name, tuple(c > 0 for c in counts))
        shown[key] = shown.get(key, 0) + 1
        if shown[key] > 1 and not every:
            continue
        print('%-14s %7d uses, %s: %s' % (name, uses, info[op][3], ', '.join('%s %d' % (CLASSES[c], n) for c, n in enumerate(counts) if n)))
        print('    ' + ' '.join(info[op][6].split())[:230])
        for line in show(op, *first):
            print('    ' + line)
    more = {k: v for k, v in shown.items() if v > 1}
    if more and not every:
        print('(more shapes of the same: %s)' % ', '.join('%s x%d' % (k[0], v) for k, v in more.items()))
