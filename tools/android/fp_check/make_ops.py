# Writes one test function for every distinct instruction shape of the recompiled game (tools/android/fp_check):
#
#   python tools/android/fp_check/make_ops.py <ops.inc to write>
#
# The recompiled sources (app/generated/default, made from the player's own game: neither they nor what this writes
# goes to the repository) carry a comment with each PowerPC instruction, followed by the C++ that replaces it. The
# same C++ is compiled for the PC and for the phones, so an instruction can only give another result on ARM through
# what its C++ leaves to the processor: conversions out of range, NaN, denormals, shifts. This takes the C++ of every
# instruction, renames its registers by order of appearance, and keeps one of each: vector and float instructions
# with every immediate that is used, integer ones with up to four immediates of each shape. Memory accesses are kept
# with their displacement fixed. Control flow, calls, locks and traps are left out.
import collections
import glob
import re
import sys

REGISTER = re.compile(r'(?<![A-Za-z0-9_.])(?:ctx\.)?(cr|v|f|r)(\d+)\b(?=\.| = )')
SPECIAL = re.compile(r'(?<![A-Za-z0-9_.])(?:ctx\.)?(xer|ctr|reserved|lr|vscr_sat|msr)\b')
SKIP = re.compile(r'goto |return|\(ctx, base\)|REX_CALL|REX_LOOKUP|REX_GUEST_CAS|setjmp|longjmp|TIMEBASE|__builtin_trap'
                  r'|ppc_trap|switch|case |REX_RO_|REX_MM_|GLOBAL_LOCK|throw|REX_UNIMPLEMENTED|std::atomic|__sync'
                  r'|__atomic|REX_LOOP_BARRIER|while|for \(')
DISPLACEMENT = re.compile(r'(REX_(?:LOAD|STORE)_D_\w+\([^,()]*(?:\([^()]*\))?[^,()]*, )-?\d+')
EA = re.compile(r'\bea = -?\d+ \+')
NUMBER = re.compile(r'(?<![A-Za-z0-9_])-?(?:0x[0-9A-Fa-f]+|\d+)(?:U|u|ull|ULL|LL|ll)?\b')
BASE = {'r': 3, 'f': 0, 'v': 0, 'cr': 0}


def mode(mnemonic, text):
    # The flush mode an instruction finds: the recompiler leaves its switch out when the function already is in the one
    # it needs (on for the vector unit's, off for the rest). With the switch, or working in any mode, both are tried.
    if 'FlushMode' in text or 'AnyMode' in text:
        return 'kAnyMode'
    return 'kFlushOn' if mnemonic[0] == 'v' else 'kFlushOff'


def rename(text):
    names = {}
    count = collections.Counter()

    def sub(m):
        key = m.groups()
        if key not in names:
            names[key] = 'ctx.%s%d' % (key[0], BASE[key[0]] + count[key[0]])
            count[key[0]] += 1
        return names[key]

    text = REGISTER.sub(sub, text)
    return SPECIAL.sub(r'ctx.\1', text), max(count.values() or [0]), count['cr']


def main():
    out = sys.argv[1]
    kept = collections.OrderedDict()   # text -> [mnemonic, uses, where]
    variants = collections.Counter()
    skipped = collections.Counter()
    total = 0

    def take(comment, body, where):
        nonlocal total
        if not body:
            return
        total += 1
        mnemonic = comment.split()[0] if comment.split() else '?'
        text = '\n'.join(body)
        if SKIP.search(text):
            skipped[mnemonic] += 1
            return
        text, registers, crs = rename(text)
        if registers > 12 or crs > 8:
            skipped[mnemonic] += 1
            return
        text = EA.sub('ea = 4 +', DISPLACEMENT.sub(r'\g<1>4', text))
        if text in kept:
            kept[text][1] += 1
            return
        if not re.search(r'simde|\.f64|\.f32|vTemp|\bctx\.v\d', text):
            shape = NUMBER.sub('#', re.sub(r'ctx\.(r|cr|f|v)(\d+)', lambda m: m.group(0).replace(m.group(2), chr(97 + int(m.group(2)))), text))
            variants[(mnemonic, shape)] += 1
            if variants[(mnemonic, shape)] > 4:
                return
        kept[text] = [mnemonic, 1, where]

    for path in sorted(glob.glob('app/generated/default/mk9_recomp.*.cpp')):
        name = path.replace('\\', '/').split('/')[-1]
        comment, body, start = '', [], 0
        with open(path, encoding='utf-8', errors='replace') as f:
            for number, line in enumerate(f, 1):
                line = line.rstrip('\r\n')
                if line.startswith('\t// '):
                    take(comment, body, '%s:%d' % (name, start))
                    comment, body, start = line[4:].strip(), [], number
                elif not line.startswith('\t'):
                    take(comment, body, '%s:%d' % (name, start))
                    comment, body = '', []
                elif comment and line.strip() and not line.strip().startswith('//'):
                    body.append(line)
        take(comment, body, '%s:%d' % (name, start))

    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        f.write('// made by tools/android/fp_check/make_ops.py from the recompiled game: do not publish\n')
        for i, (text, (mnemonic, uses, where)) in enumerate(kept.items()):
            memory = 'REX_LOAD' in text or 'REX_STORE' in text or 'REX_RAW' in text or 'REX_ST' in text or 'base' in text
            f.write('OP(%d, "%s", %d, "%s", %s, %s)\n{\n%s\n}\nOP_END\n' % (
                i, mnemonic, uses, where, 'true' if memory else 'false', mode(mnemonic, text), text))
    print('%d instructions with C++ of their own, %d shapes kept, %d left out (%s)' % (
        total, len(kept), sum(skipped.values()), ', '.join('%s %d' % x for x in skipped.most_common(12))))


main()
