#!/usr/bin/env python3
"""The instructions of an arm64 library that a phone's processor may lack.

    python tools/android/isa_check.py <library.so>... [--where N]

The APK is built for ARMv8.0 (a Cortex-A53, A73 or A57 has nothing more), and one instruction of a later version is a
SIGILL there: the game would end as it starts, on those phones alone. Each group found is listed with the functions it is
in, for they have to be the ones that ask the kernel first what the processor has (getauxval: the compiler's helpers for
atomics, __aarch64_*; mbedtls_aesce_*, which mbedtls calls only where the kernel says so). Needs numpy. The functions'
names come from the library's .symtab, or else .dynsym: the build's own out/android-arm64/libmain.so has them all.
"""

import argparse
import bisect
import collections
import struct
import sys

import numpy

# (name, mask, value): the Arm ARM's encodings (C4, "A64 instruction set encoding")
GROUPS = [
    # ARMv8.1 atomics (LSE): cas, casp, ld<op>, swp
    ('LSE cas', 0x3FA07C00, 0x08A07C00),
    ('LSE casp', 0xBFA07C00, 0x08207C00),
    ('LSE ld<op>/swp', 0x3F200C00, 0x38200000),
    # ARMv8.1: sqrdmlah, sqrdmlsh
    ('RDM vector', 0xBF20F400, 0x2E008400),
    ('RDM scalar', 0xFF20F400, 0x7E008400),
    # ARMv8.2: half floats, dot product, SHA-512 and SHA-3
    ('fp16 scalar', 0xFFE00C00, 0x1EE00800),
    ('fp16 vector', 0x9F60C400, 0x0E400400),
    ('dot product', 0x9FA0FC00, 0x0E809400),
    ('dot product by element', 0x9FC0F400, 0x0F80E000),
    ('sha512', 0xFFE0F000, 0xCE608000),
    ('sha3 eor3/bcax', 0xFF808000, 0xCE000000),
    # ARMv8.3: ldapr, fjcvtzs, fcma, pointer authentication with a register (the hints of the others run anywhere)
    ('ldapr', 0x3FFFFC00, 0x38BFC000),
    ('fjcvtzs', 0xFFFFFC00, 0x1E7E0000),
    ('retaa/braa', 0xFEFFF800, 0xD65F0800),
    # ARMv8.4 and later: ldapur/stlur, i8mm, bf16
    ('ldapur/stlur', 0x3F200C00, 0x19000000),
    ('i8mm smmla', 0xFF20FC00, 0x4E80A400),
    # optional in ARMv8.0: a phone has them but for a few old ones
    ('crc32', 0xFFE0E000, 0x1AC04000),
    ('crc32x', 0xFFE0E000, 0x9AC04000),
    ('aes', 0xFFFF0C00, 0x4E280800),
    ('sha1/sha256', 0xFF208C00, 0x5E000000),
    ('pmull 64', 0xBFE0FC00, 0x0EE0E000),
    # SVE as a whole (0010 in bits 28..25)
    ('sve', 0x1E000000, 0x04000000),
    # not for a program: the physical counter (libnx's armGetSystemTick reads it; Android's kernel does not let a program)
    ('mrs cntpct_el0', 0xFFFFFFE0, 0xD53BE020),
]


def sections(data):
    e_shoff, = struct.unpack_from('<Q', data, 0x28)
    size, count, names = struct.unpack_from('<HHH', data, 0x3A)
    raw = [struct.unpack_from('<IIQQQQIIQQ', data, e_shoff + i * size) for i in range(count)]
    strings = raw[names][4]
    for r in raw:
        end = data.index(b'\0', strings + r[0])
        yield data[strings + r[0]:end].decode(), r


def functions(data, found):
    for table, strings in (('.symtab', '.strtab'), ('.dynsym', '.dynstr')):
        if table in found and strings in found:
            break
    else:
        return [], [], None
    at, size = found[table][4], found[table][5]
    syms = numpy.frombuffer(data, dtype=numpy.dtype([('name', '<u4'), ('info', 'u1'), ('other', 'u1'), ('shndx', '<u2'),
                                                     ('value', '<u8'), ('size', '<u8')]), count=size // 24, offset=at)
    code = syms[(syms['info'] & 15) == 2]
    code = code[numpy.argsort(code['value'], kind='stable')]
    return code['value'].tolist(), code['name'].tolist(), found[strings][4]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('library', nargs='+')
    ap.add_argument('--where', type=int, default=12, help='how many functions of each group to name')
    args = ap.parse_args()
    for path in args.library:
        data = open(path, 'rb').read()
        if data[:4] != b'\x7fELF' or data[4] != 2 or struct.unpack_from('<H', data, 18)[0] != 183:
            print(f'{path}: not an arm64 library')
            continue
        found = dict(sections(data))
        starts, names, strings = functions(data, found)
        print(f'{path}: {len(starts)} functions')
        for name, r in found.items():
            if not (r[2] & 4) or r[1] != 1:  # SHF_EXECINSTR, SHT_PROGBITS
                continue
            words = numpy.frombuffer(data, dtype='<u4', count=r[5] // 4, offset=r[4])
            print(f'  {name}: {r[5] / 1e6:.1f} MB')
            for group, mask, value in GROUPS:
                hits = numpy.nonzero((words & numpy.uint32(mask)) == numpy.uint32(value))[0]
                if not len(hits):
                    continue
                where = collections.Counter()
                for h in hits[:200000].tolist():
                    i = bisect.bisect_right(starts, r[3] + 4 * h) - 1
                    if i < 0:
                        where['?'] += 1
                        continue
                    end = data.index(b'\0', strings + names[i])
                    where[data[strings + names[i]:end].decode('utf-8', 'replace')] += 1
                print(f'    {group}: {len(hits)} in {len(where)} functions: ' +
                      ', '.join(f'{n} ({c})' for n, c in where.most_common(args.where)))


if __name__ == '__main__':
    sys.exit(main())
