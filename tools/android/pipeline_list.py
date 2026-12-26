#!/usr/bin/env python3
"""The APK's pipeline list: the PC's (every pipeline a draw ever asked for, in any mode, stage or setting) cut down to
what fights ask for, the most common first.

    python tools/android/pipeline_list.py <PC list> <folder of runs> <out> [--also <list>]... [--keep-below N]

A phone makes a listed pipeline as soon as the game has loaded its two shaders, with the driver's cache empty on the
first start: with the PC's list a fight had some 1,200 to make and asked for some 100. Each run is a game played with
--mk9_pipeline_use_log=<folder>/<name>.bin: the pipelines its draws asked for, and in <name>.bin.shaders the shaders it
loaded. So for every pipeline: in how many runs it could have been made, and in how many it was asked for. Kept:

  - the ones asked for, in the order of how many runs asked for them;
  - then the ones no run asked for that few runs could have made (another stage's or fighter's): --keep-below, 3;
  - never a generic one whose specialised ones are listed: a draw takes it only until those are made.

--also: a list whose pipelines count as asked for once (a phone's own pipeline_list_2.bin).

It says what the cut leaves out: each run's draws against the list made without that run.

Every pipeline of the list has its draws' alpha test off (PipelineKey::alpha_func 8): so the renderer builds the ones that
do not blend with a pixel shader without the test (render/pipeline.h, OpaqueAlphaFunc), and any other with the whole one.
"""

import argparse
import collections
import glob
import os
import struct
import sys

HEADER = struct.Struct('<4sIII')
KEY = 256                       # render/pipeline.h, PipelineKey (its shaders as their hashes)
BOOLS = 24 + 4 + 16 + 4 + 4 + 4 + 16 + 9 * 4  # bool_mask and bool_values: 64 bytes
ALPHA = BOOLS + 64 + 8          # alpha_func


def records(data, at):
    while at + 4 <= len(data):
        size, = struct.unpack_from('<I', data, at)
        at += 4
        if at + size > len(data):
            return
        yield data[at:at + size]
        at += size


def read_list(path):
    data = open(path, 'rb').read()
    magic, version, key_size, _ = HEADER.unpack_from(data, 0)
    if magic != b'RNPL' or version != 5 or key_size != KEY:
        sys.exit(f'{path}: not a list of version 5 with keys of {KEY} bytes: look at this script again')
    found = {}
    for record in records(data, HEADER.size):
        record = with_test(record, 0)
        found.setdefault(record[:KEY], record)
    return data[:HEADER.size], found


def with_test(record, function):
    """The record with another alpha_func: 0 read by the shader (as the runs and the PC's list have it), 8 no test."""
    if function and not shaders(record)[1]:
        function = 0  # (no pixel shader)
    return record[:ALPHA] + struct.pack('<I', function) + record[ALPHA + 4:]


def shaders(key):
    return struct.unpack_from('<QQ', key, 0)


def generic(key):
    """The key with nothing specialised: what a draw takes until its own is made."""
    k = bytearray(key)
    k[BOOLS:BOOLS + 64] = bytes(64)
    k[ALPHA:ALPHA + 4] = bytes(4)
    return bytes(k)


class Run:
    def __init__(self, path):
        self.name = os.path.basename(path)
        self.asked = {r[:KEY]: r for r in (with_test(r, 0) for r in records(open(path, 'rb').read(), 0))}
        raw = open(path + '.shaders', 'rb').read()
        self.shaders = set(struct.unpack(f'<{len(raw) // 8}Q', raw[:len(raw) // 8 * 8]))

    def could_make(self, key):
        vs, ps = shaders(key)
        return vs in self.shaders and (ps == 0 or ps in self.shaders)


def choose(every, runs, also, keep_below):
    """The kept keys, in their order."""
    could, asked = collections.Counter(), collections.Counter()
    for run in runs:
        for key in every:
            if run.could_make(key):
                could[key] += 1
        for key in run.asked:
            asked[key] += 1
    for key in also:
        asked[key] = max(asked[key], 1)
    fallback = {generic(k) for k in every if generic(k) != k}
    place = {key: i for i, key in enumerate(every)}
    first = [k for k in every if asked[k] and not (k in fallback and k in also and not any(k in r.asked for r in runs))]
    first.sort(key=lambda k: (-asked[k], place[k]))
    unknown = [k for k in every if not asked[k] and could[k] < keep_below and k not in fallback]
    return first, unknown


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('list')
    p.add_argument('runs')
    p.add_argument('out')
    p.add_argument('--also', action='append', default=[])
    p.add_argument('--keep-below', type=int, default=3)
    a = p.parse_args()

    header, every = read_list(a.list)
    listed = len(every)
    runs = [Run(f) for f in sorted(glob.glob(os.path.join(a.runs, '*.bin'))) if os.path.exists(f + '.shaders')]
    if len(runs) < 4:
        sys.exit(f'{a.runs}: {len(runs)} runs; at least 4 are needed to tell the common from the rare')
    also = {}
    for path in a.also:
        also.update(read_list(path)[1])
    for source in [r.asked for r in runs] + [also]:
        for key, record in source.items():
            every.setdefault(key, record)

    print(f'{listed} pipelines in the list, {len(every)} with the runs\' own')
    print(f'{"run":<16}{"asked for":>10}{"to make:":>10}{"PC list":>9}{"cut":>6}{"left out":>10}')
    totals = collections.Counter()
    for run in runs:
        others = [r for r in runs if r is not run]
        first, unknown = choose(every, others, also, a.keep_below)
        kept = set(first) | set(unknown)
        before = sum(run.could_make(k) for k in every)
        after = sum(run.could_make(k) for k in kept)
        missed = sum(k not in kept for k in run.asked)
        print(f'{run.name:<16}{len(run.asked):>10}{"":>10}{before:>9}{after:>6}{missed:>10}')
        totals.update(asked=len(run.asked), before=before, after=after, missed=missed)
    n = len(runs)
    print(f'{"a run":<16}{totals["asked"] / n:>10.0f}{"":>10}{totals["before"] / n:>9.0f}{totals["after"] / n:>6.0f}'
          f'{totals["missed"] / n:>10.1f}')

    first, unknown = choose(every, runs, also, a.keep_below)
    tmp = a.out + '.new'
    with open(tmp, 'wb') as f:
        f.write(header)
        for key in first + unknown:
            f.write(struct.pack('<I', len(every[key])) + with_test(every[key], 8))
    os.replace(tmp, a.out)
    print(f'{a.out}: {len(first)} asked for and {len(unknown)} of stages or fighters no run saw enough of '
          f'({os.path.getsize(a.out) / 1048576:.1f} MB)')


if __name__ == '__main__':
    main()
