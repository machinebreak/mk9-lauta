#!/usr/bin/env python3
"""mk9-lauta (2026-12-25): choosing the disc's image in Android's picker, tried on the emulator the ways it goes wrong on
players' phones: nothing special; with "Don't keep activities" (what a phone short of memory does by itself to what is
behind another screen); and with the game's process gone while the picker is in front.

    python tools/android/pick_test/pick_test.py [plain] [activities] [process] [--shots folder]

The image it chooses is made here: a disc of an Xbox 360 with two small files that are nobody's game, which the installer
must open and refuse with its message, still on the screen. The installed game is put aside during the test (renamed)
and back at its end. The emulator must be rooted, with the app installed.
"""
import argparse
import os
import re
import struct
import subprocess
import sys
import time

PACKAGE = "site.lauta.mk9"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"
IMAGE = "mk9_pick_test.iso"
SECTOR = 2048


def adb(*args, data=None):
    r = subprocess.run(["adb", *args], input=data, capture_output=True)
    return r.stdout.decode("utf-8", "replace")


def shell(command):
    return adb("shell", command)


def image():
    """A disc with default.xex and readme.txt, none of them anybody's."""
    files = [("default.xex", b"XEX2" + bytes(4092)), ("readme.txt", b"mk9-lauta: a test of the picker\n" * 64)]
    data = bytearray(64 * SECTOR)
    at, entries = 34, []
    for name, content in files:
        data[at * SECTOR:at * SECTOR + len(content)] = content
        entries.append((name.encode(), at, len(content)))
        at += (len(content) + SECTOR - 1) // SECTOR
    table = bytearray()
    first_size = (14 + len(entries[0][0]) + 3) & ~3
    for i, (name, sector, size) in enumerate(entries):
        right = first_size // 4 if i == 0 else 0  # a tree: the second file to the right of the first
        entry = struct.pack("<HHIIBB", 0, right, sector, size, 0x80, len(name)) + name
        table += entry + b"\xff" * (-len(entry) % 4)
    data[33 * SECTOR:33 * SECTOR + len(table)] = table
    head = b"MICROSOFT*XBOX*MEDIA" + struct.pack("<II", 33, SECTOR)
    data[32 * SECTOR:32 * SECTOR + len(head)] = head
    return bytes(data[:max(at, 64) * SECTOR])


def top():
    m = re.search(r"(?:topResumedActivity=|mResumedActivity: ).*?\s(\S+/\S+)", shell("dumpsys activity activities | grep ResumedActivity"))
    return m.group(1) if m else "?"


def wait(what, seconds, step=0.5):
    until = time.time() + seconds
    while time.time() < until:
        got = what()
        if got:
            return got
        time.sleep(step)
    return None


def find(text):
    """The middle of the view that says 'text', of Android's own screens."""
    shell("uiautomator dump /data/local/tmp/ui.xml")
    xml = shell("cat /data/local/tmp/ui.xml")
    m = re.search(r'text="' + re.escape(text) + r'[^"]*"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', xml)
    return ((int(m[1]) + int(m[3])) // 2, (int(m[2]) + int(m[4])) // 2) if m else None


def shot(folder, name):
    if folder:
        with open(f"{folder}/{name}.png", "wb") as f:
            f.write(subprocess.run(["adb", "exec-out", "screencap", "-p"], capture_output=True).stdout)


def run(kind, shots):
    print(f"== {kind}")
    shell(f"am force-stop {PACKAGE}")
    for picker in ("com.google.android.documentsui", "com.android.documentsui"):
        shell(f"am force-stop {picker}")  # (one that a failed test left open)
    shell(f"rm -f {FILES}/logs/mk9_install.log")
    shell("settings put global always_finish_activities " + ("1" if kind == "activities" else "0"))
    shell(f"am start -n {PACKAGE}/.MK9Activity")
    if not wait(lambda: "GameActivity" in top(), 20):
        print("  BAD: the installer did not open:", top())
        return False
    time.sleep(6)
    shot(shots, kind + "_1")
    size = re.search(r"(\d+)x(\d+)", shell("wm size").splitlines()[-1])
    w, h = sorted((int(size[1]), int(size[2])), reverse=True)
    before = shell(f"pidof {PACKAGE}").strip()
    # Android's notice of the first full screen, when it is there
    notice = find("Got it")
    if notice:
        shell(f"input tap {notice[0]} {notice[1]}")
        time.sleep(1)
    # the installer's big button (CHOOSE THE ISO); the picker opens over it
    for x, y in ((0.83, 0.81), (0.80, 0.78), (0.83, 0.86)):
        shell(f"input tap {int(w * x)} {int(h * y)}")
        if wait(lambda: "documentsui" in top().lower() or "Picker" in top(), 3):
            break
    else:
        print("  BAD: the picker did not open:", top())
        shot(shots, kind + "_nopicker")
        return False
    time.sleep(2)
    if kind == "process":
        shell(f"kill -9 {before}")
        time.sleep(1)
        print("  the game's process is gone; on the screen:", top())
    place = wait(lambda: find(IMAGE), 15, 1)
    shot(shots, kind + "_2")
    if not place:
        print("  BAD: the image is not in the picker")
        return False
    shell(f"input tap {place[0]} {place[1]}")
    if not wait(lambda: "documentsui" not in top().lower() and "Picker" not in top(), 4):
        for pressed in ("1", "0"):  # Android 11's picker takes a finger only, and "input tap" does not say it is one
            adb("emu", "event", "mouse", str(place[0]), str(place[1]), "0", pressed)
            time.sleep(0.1)
    said = wait(lambda: [l for l in shell(f"cat {FILES}/logs/mk9_install.log").splitlines() if "the image:" in l], 25)
    time.sleep(3)
    shot(shots, kind + "_3")
    after = shell(f"pidof {PACKAGE}").strip()
    ok = bool(said) and "GameActivity" in top()
    print(f"  {'ok' if ok else 'BAD'}: {'opened' if said else 'never opened'}; on the screen: {top()}; "
          f"process {before} -> {after}")
    for line in shell(f"grep -a installer {FILES}/logs/mk9_install.log").splitlines()[-6:]:
        print("    " + re.sub(r"^.*?(\[installer\])", r"\1", line))
    return ok


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tests", nargs="*", default=[])
    parser.add_argument("--shots", help="a folder for pictures of each step")
    args = parser.parse_args()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    adb("root")
    time.sleep(1)
    adb("wait-for-device")
    adb("shell", f"cat > /sdcard/Download/{IMAGE}", data=image())
    shell(f"am broadcast -a android.intent.action.MEDIA_SCANNER_SCAN_FILE -d file:///sdcard/Download/{IMAGE}")
    shell(f"am force-stop {PACKAGE}")
    installed = "game_root" in shell(f"ls {FILES}").split()
    if installed:
        shell(f"mv {FILES}/game_root {FILES}/game_root.aside")
    try:
        bad = [kind for kind in (args.tests or ["plain", "activities", "process"]) if not run(kind, args.shots)]
    finally:
        shell(f"am force-stop {PACKAGE}")
        shell("settings put global always_finish_activities 0")
        shell(f"rm -f /sdcard/Download/{IMAGE}")
        if installed:
            shell(f"mv {FILES}/game_root.aside {FILES}/game_root")
    print("all ok" if not bad else "failed: " + ", ".join(bad))
    sys.exit(1 if bad else 0)


main()
