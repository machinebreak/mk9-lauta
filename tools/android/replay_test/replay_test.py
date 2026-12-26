#!/usr/bin/env python3
"""mk9-lauta (2026-12-26): a fight played on a PC, played back on a phone (or the emulator) and compared frame by frame.

    python tools/android/replay_test/replay_test.py out/pc/logs/session_..._p1.mk9net [--args=--mk9_graphics_config=2,...]
                                                    [--minutes 5] [--shots folder]

The recording is one of an online session (mk9_net_record=true: tools/online/pair_test.ps1 makes one). The game plays it
back from its start, the menus fast and the fights at their pace, and compares each frame's state with the one the
recording has: 0 different is what lets a phone play online against a PC. It also says how much of the processor each
thread of the game took for a frame of the fight: always the same fight, so two builds can be compared (alternate them,
two or three times each: between two runs of one there may be 8 %).
"""
import argparse
import os
import pathlib
import re
import subprocess
import sys
import time

PACKAGE = "site.lauta.mk9"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"
RECORDING = "replay_test.mk9net"


def adb(*args, binary=False):
    r = subprocess.run(["adb", *args], capture_output=True)
    return r.stdout if binary else r.stdout.decode("utf-8", "replace").replace("\r", "")


def shell(command):
    return adb("shell", command)


def threads(pid):
    """thread -> (its name, the processor time it has had, ms)"""
    found = {}
    for line in shell(f"cd /proc/{pid}/task && for t in *; do echo $t $(cut -d' ' -f1 $t/schedstat) $(cat $t/comm); done").splitlines():
        part = line.split(" ", 2)
        if len(part) == 3 and part[1].isdigit():
            found[part[0]] = (part[2], int(part[1]) / 1e6)
    return found


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("recording")
    parser.add_argument("--args", default="")
    parser.add_argument("--minutes", type=float, default=5)
    parser.add_argument("--shots")
    options = parser.parse_args()
    if not os.path.isfile(options.recording):
        sys.exit(f"{options.recording} is not there")
    shell(f"am force-stop {PACKAGE}")
    before = set(shell(f"ls {FILES}/logs").split())
    adb("push", os.path.abspath(options.recording).replace("\\", "/"), f"{FILES}/{RECORDING}")
    arguments = ["--mk9_lobby_url=off", "--mk9_update_check=false", f"--mk9_net_replay={FILES}/{RECORDING}"]
    arguments += [a for a in options.args.split(",") if a]
    shell(f"am start -n {PACKAGE}/.MK9Activity --esa {PACKAGE}.ARGS '{','.join(arguments)}'")
    log = at_start = pid = end = None
    since = shot_at = time.time()
    shots = 0
    failed = True
    while time.time() - since < options.minutes * 60:
        time.sleep(1)
        if not log:
            new = sorted(set(shell(f"ls {FILES}/logs").split()) - before)
            log = next((n for n in new if re.fullmatch(r"mk9_\d+\.log", n)), None)
            continue
        text = shell(f"grep -aE '\\[watch\\]|state 8, fighters' {FILES}/logs/{log}")
        if not at_start and "state 8, fighters" in text:
            pid = shell(f"pidof {PACKAGE}").strip()
            at_start, started = threads(pid), time.time()
            shot_at = started + 15
            print("the fight starts, %d s after the game" % (started - since), flush=True)
        if options.shots and at_start and time.time() >= shot_at and shots < 3:
            folder = pathlib.Path(options.shots)
            folder.mkdir(parents=True, exist_ok=True)
            (folder / f"replay_{shots}.png").write_bytes(adb("exec-out", "screencap", "-p", binary=True))
            shots, shot_at = shots + 1, time.time() + 15
        latest = threads(pid) if at_start and shell(f"pidof {PACKAGE}").strip() == pid else None
        if latest:
            end, ended = latest, time.time()
        done = re.search(r"\[watch\] (\d+) of (\d+) frames compared differed.*", text)
        if done or re.search(r"\[error\].*\[watch\]", text) or (at_start and not latest):
            for line in text.splitlines():
                if "[watch]" in line:
                    print(line[:230])
            failed = not done or int(done[1]) != 0 or int(done[2]) == 0
            break
    if at_start and end:
        frames = (ended - started) * 60.0
        spent = sorted(((end[t][1] - at_start.get(t, ("", end[t][1]))[1], end[t][0]) for t in end), reverse=True)
        print("processor, ms a frame of the fight (%d s of it): %.2f in all" % (ended - started, sum(s[0] for s in spent) / frames))
        for ms, name in spent[:9]:
            print("  %6.2f  %s" % (ms / frames, name))
    shell(f"am force-stop {PACKAGE}")
    shell(f"rm -f {FILES}/{RECORDING}")
    print("DIFFERENT, or it did not end" if failed else "the same, frame by frame")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
