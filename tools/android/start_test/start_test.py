#!/usr/bin/env python3
"""mk9-lauta (2026-12-25): the game opened again and again on the emulator, to find a start that now and then freezes.

    python tools/android/start_test/start_test.py [starts] [--args=--mk9_graphics_config=2,...] [--play 4] [--shots dir]

Each start must get to its own pictures (the phase in the start guard's page, app/src/mk9_start_guard.h) and go on
drawing for --play seconds. One whose frames stop for 8 seconds is a freeze: every thread's stack goes to the folder
(debuggerd), with the log's end and the screen, and with --stop the test ends there, the game left as it is. The emulator
must be rooted, with the game installed in it.
"""
import argparse
import pathlib
import re
import subprocess
import sys
import time

PACKAGE = "site.lauta.mk9"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"
PAGE = f"/data/data/{PACKAGE}/files/start_guard"


def adb(*args, binary=False):
    r = subprocess.run(["adb", *args], capture_output=True)
    return r.stdout if binary else r.stdout.decode("utf-8", "replace")


def shell(command):
    return adb("shell", command)


def page():
    words = shell(f"od -An -v -tu4 -N 84 {PAGE} 2>/dev/null").split()
    return [int(w) for w in words] if len(words) == 21 else None


def frames(log):
    """What the game's own counters say: the guard's page counts its first frames only."""
    text = shell(f"grep -a 'fps over' {log} | tail -1")
    m = re.search(r"total (\d+)", text)
    return int(m.group(1)) if m else 0


def frozen(folder, name):
    pid = shell(f"pidof {PACKAGE}").strip()
    folder.mkdir(parents=True, exist_ok=True)
    (folder / f"{name}.png").write_bytes(adb("exec-out", "screencap -p", binary=True))
    if pid:
        (folder / f"{name}_stacks.txt").write_text(shell(f"debuggerd -b {pid}"), encoding="utf-8")
        (folder / f"{name}_top.txt").write_text(shell(f"top -H -b -n 1 -p {pid} | head -40"), encoding="utf-8")
    log = shell(f"ls -t {FILES}/logs/mk9_*.log | head -1").strip()
    (folder / f"{name}.log").write_bytes(adb("exec-out", f"cat {log}", binary=True))
    return pid


def start(n, args, play, folder):
    shell(f"am force-stop {PACKAGE}")
    shell(f"rm -f {PAGE}")
    extra = f" --esa {PACKAGE}.ARGS '{args}'" if args else ""
    shell(f"am start -n {PACKAGE}/.MK9Activity{extra}")
    began = time.time()
    seen, moved, plays = None, time.time(), None
    while True:
        time.sleep(0.5)
        now = time.time()
        p = page()
        # its phase and frames (the first seconds'), and the seconds it has played: what says that it goes on
        mark = (p[1], p[10], p[11]) if p else None
        if mark != seen:
            seen, moved = mark, now
        if p and p[1] == 4 and plays is None:
            plays = now
        if plays and now - plays >= play:
            print(f"  {n}: ok, its pictures after {plays - began:.1f} s", flush=True)
            return True
        if now - moved > 8 and now - began > 14:
            pid = frozen(folder, f"start_{n}")
            print(f"  {n}: FROZEN at {seen} after {now - began:.1f} s (pid {pid or 'none'})", flush=True)
            return False


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("starts", nargs="?", type=int, default=20)
    parser.add_argument("--args", default="")
    parser.add_argument("--play", type=float, default=3)
    parser.add_argument("--shots", default="out/emu/starts")
    parser.add_argument("--stop", action="store_true", help="end at the first freeze, the game left as it is")
    args = parser.parse_args()
    adb("root")
    time.sleep(1)
    adb("wait-for-device")
    options = "--mk9_update_check=false,--mk9_lobby_url=off" + ("," + args.args if args.args else "")
    bad = 0
    for n in range(1, args.starts + 1):
        if not start(n, options, args.play, pathlib.Path(args.shots)):
            bad += 1
            if args.stop:
                break
    if not (bad and args.stop):
        shell(f"am force-stop {PACKAGE}")
    print(f"{args.starts} starts, {bad} frozen")
    sys.exit(1 if bad else 0)


main()
