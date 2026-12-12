#!/usr/bin/env python3
"""A Windows minidump's crash, unwound: the faulting thread's real call stack (x64 unwind data of mk9.exe's .pdata,
not a scan of the stack), each frame symbolized with the build's PDB (llvm-symbolizer). The players' crash_*.dmp
(mk9_crash_log.cpp) with the mk9.exe and mk9.pdb of the same build.

    python tools/online/dump_unwind.py <crash.dmp> <mk9.exe> [--frames 40] [--thread <id>] [--all]

--thread: another thread's stack (its context at the dump's time); --all: every thread's top frames.
Needs the 'minidump' package (pip install minidump) and llvm-symbolizer (LLVM; set LLVM_SYMBOLIZER to its path).
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys

from minidump.minidumpfile import MinidumpFile

SYMBOLIZER = os.environ.get('LLVM_SYMBOLIZER') or shutil.which('llvm-symbolizer') or \
    r'C:\Users\Usuario\GTASAWebToolchains\emsdk\upstream\bin\llvm-symbolizer.exe'

REGS = ['rax', 'rcx', 'rdx', 'rbx', 'rsp', 'rbp', 'rsi', 'rdi', 'r8', 'r9', 'r10', 'r11', 'r12', 'r13', 'r14', 'r15']


class Image:
    """mk9.exe's sections and .pdata (RUNTIME_FUNCTION: begin, end, unwind info RVAs)."""

    def __init__(self, path):
        self.data = open(path, 'rb').read()
        pe = struct.unpack_from('<I', self.data, 0x3C)[0]
        nsec = struct.unpack_from('<H', self.data, pe + 6)[0]
        opt_size = struct.unpack_from('<H', self.data, pe + 20)[0]
        opt = pe + 24
        self.image_base = struct.unpack_from('<Q', self.data, opt + 24)[0]
        exc_rva, exc_size = struct.unpack_from('<II', self.data, opt + 112 + 3 * 8)
        self.sections = []
        for i in range(nsec):
            s = pe + 24 + opt_size + i * 40
            vsize, va, rawsize, rawptr = struct.unpack_from('<IIII', self.data, s + 8)
            self.sections.append((va, max(vsize, rawsize), rawptr))
        self.functions = []
        for i in range(exc_size // 12):
            b, e, u = struct.unpack_from('<III', self.data, self.off(exc_rva) + i * 12)
            self.functions.append((b, e, u))
        self.functions.sort()
        self.begins = [f[0] for f in self.functions]

    def off(self, rva):
        for va, size, raw in self.sections:
            if va <= rva < va + size:
                return raw + rva - va
        raise ValueError(f'rva {rva:#x} outside the sections')

    def lookup(self, rva):
        import bisect
        i = bisect.bisect_right(self.begins, rva) - 1
        if i >= 0 and self.functions[i][0] <= rva < self.functions[i][1]:
            return self.functions[i]
        return None


def read_context(md, reader, rva):
    """The x64 CONTEXT at a dump RVA: rip and the 16 integer registers."""
    raw = md.file_handle
    raw.seek(rva)
    ctx = raw.read(0x4D0)
    regs = {}
    for i, name in enumerate(REGS):
        regs[name] = struct.unpack_from('<Q', ctx, 0x78 + 8 * i)[0]
    regs['rip'] = struct.unpack_from('<Q', ctx, 0xF8)[0]
    return regs


def read64(reader, address):
    return struct.unpack('<Q', reader.read(address, 8))[0]


def unwind_step(img, base, regs, reader):
    """One frame up: the caller's registers (None when nothing more can be unwound)."""
    rip = regs['rip']
    rva = rip - base
    f = img.lookup(rva) if 0 <= rva < 0x10000000 else None
    regs = dict(regs)
    if f is None:  # a leaf (or outside the image): the return address is at rsp
        regs['rip'] = read64(reader, regs['rsp'])
        regs['rsp'] += 8
        return regs
    begin, _, uinfo = f
    machframe = False
    while True:
        o = img.off(uinfo)
        ver_flags, prolog, count, frame = struct.unpack_from('<BBBB', img.data, o)
        flags = ver_flags >> 3
        frame_reg, frame_off = frame & 0xF, (frame >> 4) * 16
        codes = [struct.unpack_from('<H', img.data, o + 4 + 2 * i)[0] for i in range(count)]
        offset_in = rva - begin
        # the frame pointer, if this function set one (and its prolog got past it)
        i = 0
        frame_base = regs['rsp']
        if frame_reg:
            frame_base = regs[REGS[frame_reg]] - frame_off
        rsp = None
        # walk the codes: each one undone if its prolog offset was reached
        cur = regs['rsp'] if not frame_reg else None
        # without a frame register the stack pointer moves; with one it is fixed from the frame register
        sp = regs['rsp']
        set_fp_seen = False
        while i < len(codes):
            code = codes[i]
            off_in_prolog, op, info = code & 0xFF, (code >> 8) & 0xF, code >> 12
            done = offset_in >= off_in_prolog or uinfo != f[2]  # chained infos are past their prolog
            if op == 0:  # UWOP_PUSH_NONVOL
                if done:
                    regs[REGS[info]] = read64(reader, sp)
                    sp += 8
                i += 1
            elif op == 1:  # UWOP_ALLOC_LARGE
                if info == 0:
                    size = codes[i + 1] * 8
                    i += 2
                else:
                    size = codes[i + 1] | codes[i + 2] << 16
                    i += 3
                if done:
                    sp += size
            elif op == 2:  # UWOP_ALLOC_SMALL
                if done:
                    sp += info * 8 + 8
                i += 1
            elif op == 3:  # UWOP_SET_FPREG
                if done and not set_fp_seen:
                    sp = regs[REGS[frame_reg]] - frame_off
                    set_fp_seen = True
                i += 1
            elif op == 4:  # UWOP_SAVE_NONVOL
                if done:
                    regs[REGS[info]] = read64(reader, sp + codes[i + 1] * 8)
                i += 2
            elif op == 5:  # UWOP_SAVE_NONVOL_FAR
                if done:
                    regs[REGS[info]] = read64(reader, sp + (codes[i + 1] | codes[i + 2] << 16))
                i += 3
            elif op == 8:  # UWOP_SAVE_XMM128
                i += 2
            elif op == 9:  # UWOP_SAVE_XMM128_FAR
                i += 3
            elif op == 10:  # UWOP_PUSH_MACHFRAME
                if done:
                    machframe = True
                    if info:
                        sp += 8
                    regs['rip'] = read64(reader, sp)
                    regs['rsp'] = read64(reader, sp + 24)
                i += 1
            else:
                i += 1
        regs['rsp'] = sp
        if flags & 4:  # UNW_FLAG_CHAININFO: the parent's codes too
            o2 = o + 4 + 2 * (count + (count & 1))
            begin, _, uinfo = struct.unpack_from('<III', img.data, o2)
            continue
        break
    if machframe:
        return regs
    regs['rip'] = read64(reader, regs['rsp'])
    regs['rsp'] += 8
    return regs


def symbolize(exe, rvas):
    if not rvas:
        return []
    inp = '\n'.join(f'{r:#x}' for r in rvas) + '\n'
    out = subprocess.run([SYMBOLIZER, f'--obj={exe}', '--relative-address', '--functions=linkage', '--no-inlines'], input=inp,
                         capture_output=True, text=True).stdout
    blocks = [b for b in out.split('\n\n') if b.strip()]
    names = []
    for b in blocks:
        lines = b.strip().splitlines()
        names.append((lines[0], lines[1] if len(lines) > 1 else ''))
    return names


def stack(md, reader, img, exe, base, size, regs, frames):
    out = []
    for _ in range(frames):
        out.append(dict(regs))
        try:
            nxt = unwind_step(img, base, regs, reader)
        except Exception as e:  # unreadable stack: as far as it goes
            out.append({'rip': 0, 'error': str(e)})
            break
        if nxt['rip'] == 0 or nxt['rsp'] <= regs['rsp']:
            break
        regs = nxt
    rvas = [r['rip'] - base for r in out if r.get('rip') and base <= r['rip'] < base + size]
    names = iter(symbolize(exe, rvas))
    lines = []
    for i, r in enumerate(out):
        if 'error' in r:
            lines.append(f'  #{i:02d} (unwind stopped: {r["error"]})')
            continue
        rip = r['rip']
        if base <= rip < base + size:
            name, where = next(names)
            lines.append(f'  #{i:02d} mk9.exe+{rip - base:#x} {name}  {os.path.basename(where)}')
        else:
            mod = next((m for m in md.modules.modules if m.baseaddress <= rip < m.baseaddress + m.size), None)
            lines.append(f'  #{i:02d} {rip:#x} {os.path.basename(mod.name) + f"+{rip - mod.baseaddress:#x}" if mod else "?"}')
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('dump')
    ap.add_argument('exe')
    ap.add_argument('--frames', type=int, default=40)
    ap.add_argument('--thread', type=int)
    ap.add_argument('--all', action='store_true')
    a = ap.parse_args()
    import logging
    logging.disable(logging.CRITICAL)
    md = MinidumpFile.parse(a.dump)
    reader = md.get_reader()
    img = Image(a.exe)
    mod = next(m for m in md.modules.modules if m.name.lower().endswith('mk9.exe'))
    base, size = mod.baseaddress, mod.size
    threads = {t.ThreadId: t for t in md.threads.threads}
    if md.exception and not a.thread and not a.all:
        exc = md.exception.exception_records[0]
        rec = exc.ExceptionRecord
        code = getattr(rec.ExceptionCode, 'value', rec.ExceptionCode)
        print(f'exception {code:#x} at {rec.ExceptionAddress:#x} on thread {exc.ThreadId}; params '
              + ' '.join(f'{rec.ExceptionInformation[i]:#x}' for i in range(rec.NumberParameters)))
        regs = read_context(md, reader, exc.ThreadContext.Rva)
        print('  ' + ' '.join(f'{k}={regs[k]:#x}' for k in ['rip', 'rsp', 'rbp', 'rax', 'rbx', 'rcx', 'rdx']))
        print('\n'.join(stack(md, reader, img, a.exe, base, size, regs, a.frames)))
        return
    for tid, t in threads.items():
        if a.thread and tid != a.thread:
            continue
        regs = read_context(md, reader, t.ThreadContext.Rva)
        print(f'thread {tid}:')
        print('\n'.join(stack(md, reader, img, a.exe, base, size, regs, a.frames if a.thread else 8)))


if __name__ == '__main__':
    main()
