# Lines up what the recompiled game's functions left on x86 and on arm64 (functions.sh) and shows, for the ones that
# differ, the first words that do.
#
#   python3 tools/android/fp_check/functions.py out/fp_check [how many to show, 40]
import os
import re
import struct
import subprocess
import sys

folder = sys.argv[1]
most = int(sys.argv[2]) if len(sys.argv) > 2 else 40
first, end, inputs, processes, step = map(int, open(folder + '/fn_run.txt').read().split())
address = [int(m, 16) for m in re.findall(r'\{ 0x([0-9A-F]{8}), ', open('app/generated/default/mk9_init.cpp').read())]


def load(side):
    data = b''
    for k in range(processes):
        path = '%s/fn_%s_%d.bin' % (folder, side, k)
        if os.path.exists(path):
            data += open(path, 'rb').read()
    return memoryview(data).cast('I')


x, a = load('x64'), load('arm64')
assert len(x) == len(a) == (end - first) * inputs * 4, (len(x), len(a), (end - first) * inputs * 4)
ended = both = only_nan = 0
functions, compared = set(), set()
values, nans, lost, unended = {}, {}, {}, 0
no_reason = []  # a value differs with no invalid operation (fn_check.cpp): not a new NaN's sign
for f in range(end - first):
    for i in range(inputs):
        at = (f * inputs + i) * 4
        if x[at] != 0:
            continue
        ended += 1
        if a[at] != 0:
            unended += 1
            lost.setdefault(first + f, []).append(i)
            continue
        both += 1
        compared.add(f)
        if x[at + 2] != a[at + 2]:
            values.setdefault(first + f, []).append(i)
            if not x[at + 3]:
                no_reason.append((first + f, i))
        elif x[at + 1] != a[at + 1]:
            nans.setdefault(first + f, []).append(i)
print('%d functions run (%d calls ended on both machines; %d ended only on x86)' % (len(compared), both, unended))
print('the same bits: %d functions; only a NaN\'s bits differ: %d; a value differs: %d' % (
    len(compared) - len(set(values) | set(nans)), len(set(nans) - set(values)), len(values)))
print('of the %d calls where a value differs, %d made no invalid operation%s' % (
    sum(map(len, values.values())), len(no_reason), ''.join('; %08X input %d' % (address[f], i) for f, i in no_reason[:20])))


def is_nan(word):
    return word & 0x7FFFFFFF > 0x7F800000


def plain(name, text):
    # A word as fn_check's hash takes it with every NaN made equal
    v = int(text, 16)
    if name[0] == 'f':
        return 'nan' if v & 0x7FFFFFFFFFFFFFFF > 0x7FF0000000000000 else v
    hi, lo = v >> 32, v & 0xFFFFFFFF
    if is_nan(lo) and hi in (0, 0xFFFFFFFF):
        hi = 0
    return ('nan' if is_nan(hi) else hi, 'nan' if is_nan(lo) else lo)


def show(f, i):
    env = dict(os.environ, MK9_TICKS='200')
    sides, ends = [], []
    for cmd in ([folder + '/fn_check_x64'], [os.environ['QEMU'], folder + '/fn_check_arm64']):
        text = subprocess.run(cmd + ['show', str(f), str(i)], capture_output=True, text=True, env=env).stdout
        sides.append(dict(l.split()[1:] for l in text.splitlines() if l.startswith('out ')))
        ends.append('; '.join(l for l in text.splitlines() if l.startswith(('status', 'signal'))))
    lines = [(k, p, sides[1][k], plain(k, p) == plain(k, sides[1][k])) for k, p in sides[0].items()
             if k in sides[1] and p != sides[1][k]]
    return lines, ends


for f in list(values)[:most]:
    i = values[f][0]
    lines = [l for l in show(f, i)[0] if not l[3]]
    print('%08X (function %d, input %d; %d of its inputs): %s%s' % (
        address[f], f, i, len(values[f]),
        '; '.join('%s x86 %s arm %s' % (k, p.lstrip('0') or '0', q.lstrip('0') or '0') for k, p, q, _ in lines[:5]),
        ' ... %d words' % len(lines) if len(lines) > 5 else ''))
if len(values) > most:
    print('and %d more: %s' % (len(values) - most, ' '.join('%08X' % address[f] for f in list(values)[most:most + 200])))
for f in list(lost)[:most // 2]:
    print('%08X (function %d, input %d; %d of its inputs) ends only on x86: %s' % (
        address[f], f, lost[f][0], len(lost[f]), show(f, lost[f][0])[1][1]))
