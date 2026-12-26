#!/usr/bin/env python3
"""mk9-lauta (2026-12-25): a phone's start that fails, tried on the emulator (app/src/mk9_start_guard.h).

    python tools/android/guard_test/guard_test.py [test ...] [--seconds N] [--keep]

Each test makes the game fail in one way (mk9_test_guard, written to the app's mk9.toml) with the first one or two of the
ways to use the GPU, opens the app as its icon does, and follows it: the game must close by itself, StartActivity must
open it again, and the start that no longer fails must play. What it prints is what the log says of each start, how long
the player looked at each thing, and the way the game ended up on. The emulator must be rooted (Google APIs images are)
with the game installed in it.

"options", "first" and "reset" (2026-12-26, issue #50) are an option of F2 that closes the game on every start: the second
start must play with it undone, in mk9.toml too, and with the same way to use the GPU. "options": this phone had drawn with
others, which come back; "first": it had not, and the first start's do; "reset": the player asks for them ("MK9 logs").
"""
import argparse
import re
import subprocess
import sys
import time

PACKAGE = "site.lauta.mk9"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"
TESTS = {
    # name: (mk9_test_guard, the way it must end on, seconds it may take)
    "device": ("device:1", 2, 150),
    "pictures": ("pictures:1", 2, 150),
    "both": ("pictures:1,2", 3, 200),
    "all": ("pictures:1,2,3", 0, 90),  # nothing works: it ends on StartActivity, which no longer opens it by itself
    "pipeline": ("pipeline:1", None, 150),
    "lost": ("lost:1", 2, 200),
    "black": ("black:1", 2, 230),
    "stuck": ("stuck:1", 2, 300),
}
OPTION, KILLS, GOOD = "renut_shadow_resolution", "4x", "2x"  # (mk9_test_guard's "shadows")
DREW, LENGTH = 1464, 640  # Page::drew (mk9_start_guard.cpp)


def adb(*args, check=False):
    r = subprocess.run(["adb", *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if check and r.returncode:
        sys.exit(f"adb {' '.join(args)}: {r.stderr.strip()}")
    return r.stdout


def shell(command):
    return adb("shell", command)


def set_option(name, value):
    text = shell(f"cat {FILES}/mk9.toml")
    lines = [line for line in text.splitlines() if line.strip() and not line.startswith(name)]
    if value is not None:
        lines.insert(0, f'{name} = "{value}"')
    body = "\n".join(lines) + "\n"
    subprocess.run(["adb", "shell", f"cat > {FILES}/mk9.toml"], input=body.encode(), check=True)


def top():
    m = re.search(r"(?:topResumedActivity=|mResumedActivity: ).*?\s(\S+/\S+)", shell("dumpsys activity activities | grep ResumedActivity"))
    return m.group(1).split("/")[-1].replace(PACKAGE, "") if m else "?"


def newest_log():
    return shell(f"ls -t {FILES}/logs/mk9_*.log 2>/dev/null | head -1").strip()


def option(name):
    m = re.search(rf'^{name} *= *"?([^"\r\n]*)', shell(f"cat {FILES}/mk9.toml"), re.M)
    return m.group(1) if m else None


def drew():
    page = subprocess.run(["adb", "exec-out", f"cat /data/data/{PACKAGE}/files/start_guard"], capture_output=True).stdout
    return page[DREW:DREW + LENGTH].split(b"\0")[0].decode("ascii", "replace")


def plays(seconds):
    """Waits until the game plays; its phase and its way, from 1."""
    start = time.time()
    while time.time() - start < seconds:
        page = shell(f"od -An -v -tu4 -N 36 /data/data/{PACKAGE}/files/start_guard").split()
        if len(page) == 9 and page[1] == "4":
            return True, int(page[8]) + 1
        time.sleep(0.5)
    return False, 0


def run_options(name):
    print(f"== {name}: {OPTION} = {KILLS} closes the game")
    shell(f"am force-stop {PACKAGE}")
    shell(f"rm -f /data/data/{PACKAGE}/files/start_guard")
    kept = option(OPTION)
    args, good = "", GOOD
    if name == "options":
        set_option("mk9_test_guard", None)
        set_option(OPTION, GOOD)
        shell(f"am start -n {PACKAGE}/.MK9Activity")
        start = time.time()
        while f"{OPTION}={GOOD};" not in drew() and time.time() - start < 120:
            time.sleep(1)
        print(f"  {time.time() - start:5.1f} s  known to draw: {drew()}")
        shell(f"am force-stop {PACKAGE}")
    set_option("mk9_test_guard", "shadows")
    set_option(OPTION, KILLS)
    if name == "reset":
        args = f" --esa {PACKAGE}.ARGS --mk9_reset_graphics=true"
    before = newest_log()
    shell(f"am start -n {PACKAGE}/.MK9Activity{args}")
    time.sleep(6)
    played, way = plays(90)
    time.sleep(12)  # (what the first start left is read; another failure would show)
    played, way = plays(30) if played else (False, 0)
    logs = [f for f in shell(f"ls -tr {FILES}/logs/mk9_*.log").split()]
    logs = logs[logs.index(before) + 1:] if before in logs else logs
    for line in shell(f"grep -h '\\[guard\\]' {' '.join(logs)}").splitlines():
        print("  " + re.sub(r"^.*?(\[guard\])", r"\1", line))
    now = option(OPTION)
    if name != "options":
        good = None  # the preset's, whatever it is here
    ok = (played and way == 1 and len(logs) == (1 if name == "reset" else 2) and now != KILLS and good in (None, now))
    print(f"  {'ok' if ok else 'BAD'}: {len(logs)} starts, way {way}, {OPTION} is {now} in mk9.toml")
    shell(f"am force-stop {PACKAGE}")
    set_option(OPTION, kept)
    return ok


def run(name, seconds):
    if name in ("options", "first", "reset"):
        return run_options(name)
    guard, way, limit = TESTS[name]
    limit = seconds or limit
    print(f"== {name}: mk9_test_guard = {guard}")
    shell(f"am force-stop {PACKAGE}")
    shell(f"rm -f /data/data/{PACKAGE}/files/start_guard")
    set_option("mk9_test_guard", guard)
    before = newest_log()
    adb("logcat", "-c")
    # a black picture counts while the game draws a scene: that test goes into a fight (arcade.txt, "<second> <button>"
    # lines, is put there by hand)
    script = f" --esa {PACKAGE}.ARGS --mk9_input_script_file={FILES}/arcade.txt" if name == "black" else ""
    shell(f"am start -n {PACKAGE}/.MK9Activity{script}")
    start, seen, logs, last = time.time(), None, [], ""
    ended = None
    while time.time() - start < limit:
        now = top()
        if now != seen:
            print(f"  {time.time() - start:5.1f} s  on the screen: {now}")
            seen = now
        log = newest_log()
        if log and log != before and log not in logs:
            logs.append(log)
        if logs:
            lines = shell(f"grep -h '\\[guard\\]' {logs[-1]}")
            if lines != last:
                for line in lines[len(last):].splitlines() if lines.startswith(last) else lines.splitlines():
                    print(f"  {time.time() - start:5.1f} s  {re.sub(r'^.*?(\[guard\])', r'\1', line)}")
                last = lines
            # done: the newest start plays (the phase in the page) and none of its failures is left
            page = shell(f"od -An -v -tu4 -N 36 /data/data/{PACKAGE}/files/start_guard").split()
            if (len(logs) > 1 and len(page) == 9 and page[1] == "4" and "dies here" not in lines
                    and "starts again" not in lines):
                if ended is None:
                    ended = time.time()
                elif time.time() - ended > 25:
                    break
            else:
                ended = None
        time.sleep(0.5)
    page = shell(f"od -An -v -tu4 -N 36 /data/data/{PACKAGE}/files/start_guard").split()
    if way == 0:
        ok = top() == ".MK9Activity" and len(logs) == 6
    else:
        ok = len(page) == 9 and page[1] == "4" and (way is None or int(page[8]) + 1 == way)
    print(f"  {'ok' if ok else 'BAD'}: {len(logs)} starts, phase {page[1] if len(page) > 1 else '?'}, "
          f"way {int(page[8]) + 1 if len(page) == 9 else '?'}, {time.time() - start:.0f} s")
    return ok


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tests", nargs="*", default=[])
    parser.add_argument("--seconds", type=int, default=0)
    parser.add_argument("--keep", action="store_true", help="leave the game running at the end")
    args = parser.parse_args()
    adb("root")
    time.sleep(1)
    adb("wait-for-device")
    bad = [name for name in (args.tests or [*TESTS, "options", "first", "reset"]) if not run(name, args.seconds)]
    set_option("mk9_test_guard", None)
    if not args.keep:
        shell(f"am force-stop {PACKAGE}")
    print("all ok" if not bad else "failed: " + ", ".join(bad))
    sys.exit(1 if bad else 0)


main()
