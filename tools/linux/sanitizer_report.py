#!/usr/bin/env python3
"""What a sanitizer found in a run (tools/linux/sanitizer_run.sh, sanitizer_room.sh), each pair of places once.

usage: sanitizer_report.py <the run's reports folder> [--symbolizer llvm-symbolizer] [--full N] [--only T] [--skip T]
                           [--all]

The folder is out/linux_?san/reports/<time>: the program and the SDK's libraries two folders above give the names
(the reports carry addresses only when the sanitizer had no symbolizer of its own). --symbolizer: LLVM's, by default the
Android NDK's or the one in PATH.

Threads: a line per pair of places: how many reports, the data's place, and what each thread was doing (R read, W write,
a: atomic) with the first line of the program's own in its stack, the function and the thread's name. --full N: the
first N pairs' whole report too. --only / --skip: the pairs whose text has it (or not). The pairs known to do no harm
(KNOWN below, each with its reason) are only counted: --all shows them. Memory: every report, whole.
"""
import argparse
import collections
import glob
import json
import os
import re
import shutil
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument("folder")
parser.add_argument("--symbolizer", default="")
parser.add_argument("--full", type=int, default=0)
parser.add_argument("--only", action="append", default=[])
parser.add_argument("--skip", action="append", default=[])
parser.add_argument("--all", action="store_true")
args = parser.parse_args()

# What each thread was doing (its stack's first lines), and why it does no harm.
KNOWN = [
    (r"CriticalSection", r"CriticalSection|mk9::quiesce",
     "the game's locks: a thread asks whose one is without taking it, and only its own answer matters to it"),
    (r"libvulkan_lvp|libLLVM|\bllvmpipe", r"libvulkan_lvp|libLLVM|\bllvmpipe", "inside Mesa's software Vulkan"),
    (r"SDL_pulseaudio\.c", r"SDL_pulseaudio\.c", "SDL's PulseAudio driver (Linux)"),
    (r"SDL_InitAudio", r"SDL_UpdateAudio", "SDL's sound starts while the window's thread asks for its lock: it gets it or none"),
    (r"\A(?![\s\S]*(?:basic_string|vector|mem(?:cpy|move)))[\s\S]*mk9::netplay::(?:Info|\(anonymous namespace\)::"
     r"(?:RoundTrip|ForPeers|Quietest))", r"mk9::netplay::",
     "an online session's numbers, copied for the menus as they are: each is read whole"),
    (r"mk9::snapshot::Timeline::(?:Start|Advance|Verify|RollBack)", r"CriticalSection|rex::thread::atomic_",
     "a rollback's copy of pages with the sound's locks in them: those bytes are never put back (sound_memory.h)"),
    (r"InterlockedPopEntrySList", r"rex::thread::atomic_",
     "the console's lists: their head is read whole, and the exchange that takes an entry checks it"),
    (r"PagesClean", r"MarkStoreCards",
     "a page's mark that the game wrote in it: what a draw uses was written, and marked, before its place in the queue"),
    # (barriers of their own, std::atomic_thread_fence, which ThreadSanitizer does not follow)
    (r"FencePending", r"render_thread::.*WriteFence", "the GPU's progress: written and read with its barriers"),
    (r"hidden_draw::RunEmptyLists", r"Store32", "a command in the game's own queue: written before its place moves on"),
]

repo = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
run = os.path.dirname(os.path.dirname(os.path.abspath(args.folder)))
if not args.symbolizer:
    ndk = os.path.join(repo, "..", "_tools", "android-sdk", "ndk", "*", "toolchains", "llvm", "prebuilt", "*", "bin",
                       "llvm-symbolizer*")
    args.symbolizer = shutil.which("llvm-symbolizer") or (sorted(glob.glob(ndk)) or [""])[-1]

text = ""
for path in sorted(glob.glob(os.path.join(args.folder, "*"))):
    if re.search(r"\.\d+$", path):
        with open(path, encoding="utf-8", errors="replace") as f:
            text += f.read()

# the names: every address of the program's own files, asked at once
ADDRESS = re.compile(r"^(    #\d+) .*?\(([^()+\s]+)\+0x([0-9a-f]+)\).*$", re.M)
wanted = collections.defaultdict(set)
for m in ADDRESS.finditer(text):
    wanted[os.path.basename(m.group(2))].add(int(m.group(3), 16))
names = {}
for module, offsets in wanted.items():
    file = next((p for p in (os.path.join(run, module), os.path.join(run, "sdk", module)) if os.path.exists(p)), None)
    if not file or not args.symbolizer:
        continue
    # an access's address is the one after it: a byte back is inside
    ask = "\n".join(hex(o - 1) for o in sorted(offsets)) + "\n"
    out = subprocess.run([args.symbolizer, "--obj=" + file, "--output-style=JSON", "--demangle"], input=ask,
                         capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
    for offset, line in zip(sorted(offsets), out.splitlines()):
        names[module, offset] = json.loads(line).get("Symbol") or []


def named(m):
    symbols = names.get((os.path.basename(m.group(2)), int(m.group(3), 16)))
    if not symbols:
        return m.group(0)
    return "\n".join(f"{m.group(1) if i == 0 else '      '} {s['FunctionName'] or '?'} {s['FileName'] or '?'}:{s['Line']}"
                     f" ({os.path.basename(m.group(2))}+0x{m.group(3)})" for i, s in enumerate(symbols))


text = ADDRESS.sub(named, text)

ACCESS = re.compile(r"^  (?:Previous )?(?:atomic )?(?:read|write) of size (\d+) at \S+ by (.*?)(?: \(mutexes: (.*)\))?:$",
                    re.I)
FRAME = re.compile(r"^    (?:#\d+|  ) (.*) (\S+):(\d+)(?::\d+)? \(")
OURS = re.compile(r".*/(?:app/src|sdk/src|sdk/include|app/thirdparty|sdk/thirdparty|out/linux)/.*")


def short(path):
    return re.sub(r".*/(?:app/src/|(sdk/(?:src|include)/)|(?:app|sdk)/(thirdparty/)|(out/linux/))",
                  lambda m: m.group(1) or m.group(2) or m.group(3) or "", path)


def ours(frames):
    """The first frame that is the program's own."""
    for function, file, line in frames:
        if OURS.match(file) and "/libc++" not in file:
            return f"{short(file)}:{line}", re.sub(r"\(.*", "", function)
    return (f"{os.path.basename(frames[0][1])}:{frames[0][2]}", frames[0][0]) if frames else ("?", "?")


if "ERROR: AddressSanitizer" in text:
    print(text)
groups = collections.OrderedDict()
kinds = collections.Counter()
known = collections.Counter()
for report in text.split("==================\n"):
    m = re.match(r"WARNING: ThreadSanitizer: (.*?) \(pid", report)
    if not m:
        continue
    kind = m.group(1)
    kinds[kind] += 1
    threads = dict(re.findall(r"^  Thread (T\d+) '([^']*)'", report, re.M))
    accesses, current, location = [], None, ""
    for line in report.split("\n")[1:]:
        a = ACCESS.match(line)
        if a:
            current = [a, [], []]
            accesses.append(current)
        elif line.startswith("  Location is"):
            location = line.strip()[12:]
            current = None
        elif line.startswith("  ") and not line.startswith("    "):
            current = None
        elif current:
            if "interceptor" not in line:
                current[2].append(line)
            f = FRAME.match(line)
            if f:
                current[1].append(f.groups())
    tops = ["\n".join(a[2][:4]) for a in accesses[:2]]
    if len(tops) == 2 and not args.all:
        why = next((why for one, other, why in KNOWN if re.search(one, tops[0]) and re.search(other, tops[1]) or
                    re.search(one, tops[1]) and re.search(other, tops[0])), None)
        if why:
            known[why] += 1
            continue
    sides = []
    for a, stack, _ in accesses[:2]:
        place, function = ours(stack)
        what = a.group(0).split(" of size")[0].lower()
        kind_of = ("a" if "atomic" in what else "") + ("W" if "write" in what else "R")
        t = re.search(r"T\d+", a.group(2))
        who = threads.get(t.group(0), t.group(0)) if t else "main"
        sides.append((f"{kind_of}{a.group(1)} {place} {function[-70:]} [{who}{' locked' if a.group(3) else ''}]", place))
    if not sides:
        frames = [f.groups() for f in map(FRAME.match, report.split("\n")) if f]
        place, function = ours(frames)
        sides = [(f"{place} {function[-70:]}", place)]
    key = (kind,) + tuple(sorted(s[1] for s in sides))
    if key not in groups:
        g = re.search(r"global '([^']*)' of size (\d+)", location)
        h = re.search(r"heap block of size (\d+)", location)
        where = f"global {g.group(1)} ({g.group(2)})" if g else f"heap {h.group(1)}" if h else location[:60]
        groups[key] = [0, kind, sides, where, report]
    groups[key][0] += 1

if kinds:
    print(f"{sum(kinds.values())} reports: " + ", ".join(f"{v} {k}" for k, v in kinds.items()))
for why, count in known.items():
    print(f"{count:4d} known: {why}")
if kinds:
    print(f"{len(groups)} pairs" + (" more" if known else ""))
shown = 0
for count, kind, sides, where, report in sorted(groups.values(), key=lambda g: g[2][0][1]):
    line = f"{count:4d} {'' if kind == 'data race' else kind + ' '}{where}\n       " + "\n       ".join(s[0] for s in sides)
    if args.only and not any(o in line for o in args.only) or any(s in line for s in args.skip):
        continue
    print(line)
    if shown < args.full:
        print(report)
    shown += 1
