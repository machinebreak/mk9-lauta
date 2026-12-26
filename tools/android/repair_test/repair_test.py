#!/usr/bin/env python3
"""mk9-lauta (2026-12-26): the repair of a phone's game (app/src/mk9_installer.h Repair), tried on the emulator.

    python tools/android/repair_test/repair_test.py --game assets/game_root [missing] [damaged] [asked] [gone] [cut] [--shots folder]

  missing  two of the game's files are not there, and a third is cut short: the game must open the repair by itself, take
           the image and start, with the three files right.
  damaged  a file of the right size with other bytes in it: only the look the player asks for ("MK9 logs") finds it.
  asked    nothing is wrong: the look says so, and the game starts.
  gone     the ladder's file goes away while the game runs (after the start's check): the game, which cannot open it, must
           start again with the repair, instead of closing.
  cut      the same with a file that is there but ends too soon, so that reading it is what fails.

The image is made here from the player's own game (--game, on this PC): the disc's folders with every file of the list in
its size, and the bytes of only the files each test needs (the rest is a hole in a sparse file, so it is small). It never
leaves this PC and its emulator, and is removed at the end; so are the changes to the game's files, whatever happens.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import time

PACKAGE = "site.lauta.mk9"
FILES = f"/sdcard/Android/data/{PACKAGE}/files"
IMAGE = "mk9_repair_test.iso"
SECTOR = 2048
MISSING = ["Asset/Skarlet_Ladder.xxx", "Movies/NRIntroLogo.wmv"]
CUT = "Asset/SND_VO_Announcer_Skarlet.xxx"
DAMAGED = "Asset/Smoke_Victory.xxx"
LATER = "Asset/ui_ps_ladder.xxx"  # Arcade's ladder: read once the fighter is chosen
ARCADE = "arcade.txt"            # that script, in the app's folder (out/inputs/arcade_android.txt)


def adb(*args, data=None):
    r = subprocess.run(["adb", *args], input=data, capture_output=True)
    return r.stdout.decode("utf-8", "replace")


def shell(command):
    return adb("shell", command)


def game_files(repo):
    """path -> (size, sha256) of the release's list."""
    files = {}
    with open(os.path.join(repo, "app", "mk9_game_files.txt"), encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                size, sha, path = line.split(" ", 2)
                files[path] = (int(size), sha)
    return files


def image(files, game, whole, out):
    """A disc with every file of the list; only those in `whole` have their bytes."""
    tree = {}
    for path, (size, _) in files.items():
        node = tree
        *folders, name = path.split("/")
        for folder in folders:
            node = node.setdefault(folder, {})
        node[name] = (path, size)
    at = [40]  # the next free sector
    writes = []

    def place(size):
        sector = at[0]
        at[0] += (size + SECTOR - 1) // SECTOR
        return sector

    def folder(node):
        """The folder's table: a tree that is a chain to the right."""
        rows = []
        for name, value in sorted(node.items(), key=lambda x: x[0].upper()):
            if isinstance(value, dict):
                sector, size = folder(value)
                rows.append((name.encode("ascii"), sector, size, 0x10))
            else:
                path, size = value
                sector = place(size)
                if path in whole:
                    writes.append((sector, path))
                rows.append((name.encode("ascii"), sector, size, 0x80))
        # an entry does not cross a sector's end
        offsets, offset = [], 0
        for name, *_ in rows:
            size = (14 + len(name) + 3) & ~3
            if offset // SECTOR != (offset + size - 1) // SECTOR:
                offset = (offset // SECTOR + 1) * SECTOR
            offsets.append(offset)
            offset += size
        table = bytearray(b"\xff" * offset)
        for i, (name, sector, size, attributes) in enumerate(rows):
            right = offsets[i + 1] // 4 if i + 1 < len(rows) else 0
            entry = struct.pack("<HHIIBB", 0, right, sector, size, attributes, len(name)) + name
            table[offsets[i]:offsets[i] + len(entry)] = entry
        sector = place(len(table))
        writes.append((sector, bytes(table)))
        return sector, len(table)

    root, size = folder(tree)
    end = at[0] * SECTOR
    head = b"MICROSOFT*XBOX*MEDIA" + struct.pack("<II", root, size)
    # the parts in one file, by adb push (adb shell's input ends at a 0x1A on Windows), then each one to its place
    parts, places = bytearray(), []
    for sector, what in [(32, head)] + writes:
        data = what if isinstance(what, bytes) else open(os.path.join(game, *what.split("/")), "rb").read()
        if isinstance(what, str) and hashlib.sha256(data).hexdigest() != files[what][1]:
            sys.exit(f"{what} in --game is not the disc's")
        data += bytes(-len(data) % SECTOR)
        places.append((len(parts) // SECTOR, sector, len(data) // SECTOR))
        parts += data
    with tempfile.TemporaryDirectory() as folder_here:
        with open(os.path.join(folder_here, "parts.bin"), "wb") as f:
            f.write(parts)
        adb("push", os.path.join(folder_here, "parts.bin"), "/data/local/tmp/parts.bin")
    shell(f"rm -f {out}; truncate -s {end} {out}")
    for skip, seek, count in places:
        shell(f"dd if=/data/local/tmp/parts.bin of={out} bs={SECTOR} skip={skip} seek={seek} count={count} conv=notrunc 2>/dev/null")
    shell("rm -f /data/local/tmp/parts.bin")
    print(f"the image: {end >> 20} MB, {shell(f'du -m {out}').split()[0]} MB of them written")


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
    m = re.search(r'text="' + re.escape(text) + r'[^"]*"[^>]*bounds="\[(\d+),(\d+)\]\[(\d+),(\d+)\]"', xml, re.I)
    return ((int(m[1]) + int(m[3])) // 2, (int(m[2]) + int(m[4])) // 2) if m else None


def tap(place):
    shell(f"input tap {place[0]} {place[1]}")


def shot(folder, name):
    if folder:
        with open(f"{folder}/{name}.png", "wb") as f:
            f.write(subprocess.run(["adb", "exec-out", "screencap", "-p"], capture_output=True).stdout)


def log(word, since):
    """The lines of the game's logs of this test with that word."""
    names = shell(f"cd {FILES}/logs && ls -t mk9_*.log").split()
    out = []
    for name in reversed(names[:4]):
        for line in shell(f"grep -a '{word}' {FILES}/logs/{name}").splitlines():
            if line[1:20] >= since:
                out.append(line)
    return out


def sha(path):
    return shell(f"sha256sum '{FILES}/game_root/{path}'").split(" ")[0]


def pick():
    """The page's button, then the image in Android's picker."""
    size = re.search(r"(\d+)x(\d+)", shell("wm size").splitlines()[-1])
    w, h = sorted((int(size[1]), int(size[2])), reverse=True)
    for x, y in ((0.83, 0.81), (0.80, 0.78), (0.83, 0.86)):
        tap((int(w * x), int(h * y)))
        if wait(lambda: "documentsui" in top().lower() or "Picker" in top(), 3):
            break
    else:
        return "the picker did not open: " + top()
    time.sleep(2)
    place = wait(lambda: find(IMAGE), 15, 1)
    if not place:
        return "the image is not in the picker"
    tap(place)
    return ""


def run(kind, files, shots):
    print(f"== {kind}")
    shell(f"am force-stop {PACKAGE}")
    since = shell("date '+%Y-%m-%d %H:%M:%S'").strip()
    root = f"{FILES}/game_root"
    touched = []
    if kind == "missing":
        for path in MISSING:
            shell(f"mv '{root}/{path}' '{root}/{path}.aside'")
        shell(f"cp '{root}/{CUT}' '{root}/{CUT}.aside'; truncate -s 1000 '{root}/{CUT}'")
        touched = MISSING + [CUT]
    elif kind == "damaged":
        shell(f"cp '{root}/{DAMAGED}' '{root}/{DAMAGED}.aside'; dd if=/dev/urandom of='{root}/{DAMAGED}' bs=4096 seek=9 count=1 conv=notrunc 2>/dev/null")
        touched = [DAMAGED]
    elif kind in ("gone", "cut"):
        shell(f"cp '{root}/{LATER}' '{root}/{LATER}.aside'")
        touched = [LATER]
    said = []
    try:
        if kind in ("gone", "cut"):
            script = f"/storage/emulated/0/Android/data/{PACKAGE}/files/{ARCADE}"
            shell(f"am start -n {PACKAGE}/.MK9Activity --esa {PACKAGE}.ARGS '--mk9_lobby_url=off,--mk9_update_check=false,"
                  f"--mk9_input_script_frames=true,--mk9_input_script_file={script}'")
            if not wait(lambda: log("sizes checked", since), 40, 1):
                return "the game did not start"
            shell(f"rm '{root}/{LATER}'" if kind == "gone" else f"truncate -s 200000 '{root}/{LATER}'")
            if not wait(lambda: log("could not read one of its files", since), 200, 1):
                shot(shots, kind + "_wrong")
                return "the game never said that it could not read it: " + top()
            shot(shots, kind + "_0")
        elif kind == "missing":
            shell(f"am start -n {PACKAGE}/.MK9Activity --esa {PACKAGE}.ARGS '--mk9_lobby_url=off,--mk9_update_check=false'")
        else:
            # the player's way: "MK9 logs", its button
            shell(f"am start -n {PACKAGE}/.LogsActivity")
            place = wait(lambda: find("Repair the game") or find("Reparar el juego"), 10, 1)
            shot(shots, kind + "_logs")
            if not place:
                return "no such button in MK9 logs"
            tap(place)
        opened = wait(lambda: log("the repair opens", since), 40, 1)
        if not opened:
            return "the repair did not open: " + top()
        time.sleep(4)
        shot(shots, kind + "_1")
        if kind != "missing":  # (the others look inside every file first)
            looked = wait(lambda: log("files looked at", since), 400, 2)
            if not looked:
                return "the look at the files never ended"
            print("  " + looked[-1].split("] ")[-1])
            time.sleep(1.0)
            shot(shots, kind + "_2")
        if kind != "asked":
            time.sleep(2)
            wrong = pick()
            if wrong:
                shot(shots, kind + "_wrong")
                return wrong
            time.sleep(1.5)
            shot(shots, kind + "_3")
        if not wait(lambda: log("repaired: the game starts again", since), 400, 2):
            shot(shots, kind + "_wrong")
            return "it was never repaired"
        for path in touched:
            if sha(path) != files[path][1]:
                said.append(f"{path} is still not the disc's")
        if not wait(lambda: any(", 0 wrong" in line for line in log("sizes checked", since)), 60, 2):
            said.append("the game did not start again with all its files")
        if not wait(lambda: log("\\[fps\\]", since), 60, 2):
            said.append("the game does not draw")
        shot(shots, kind + "_4")
        for line in log("\\[installer\\]", since)[-8:]:
            print("    " + re.sub(r"^.*?(\[installer\])", r"\1", line))
        return "; ".join(said)
    finally:
        shell(f"am force-stop {PACKAGE}")
        for path in touched:
            shell(f"[ -f '{root}/{path}.aside' ] && mv '{root}/{path}.aside' '{root}/{path}'; rm -f '{root}/{path}.partial'")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("tests", nargs="*", default=[])
    parser.add_argument("--game", required=True, help="the player's game_root on this PC")
    parser.add_argument("--shots", help="a folder for pictures of each step")
    args = parser.parse_args()
    if args.shots:
        os.makedirs(args.shots, exist_ok=True)
    repo = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
    files = game_files(repo)
    adb("root")
    time.sleep(1)
    adb("wait-for-device")
    image(files, args.game, set(MISSING + [CUT, DAMAGED, LATER]), f"/sdcard/Download/{IMAGE}")
    shell(f"am broadcast -a android.intent.action.MEDIA_SCANNER_SCAN_FILE -d file:///sdcard/Download/{IMAGE}")
    bad = []
    try:
        for kind in args.tests or ["missing", "damaged", "asked"]:
            wrong = run(kind, files, args.shots)
            print("  " + ("BAD: " + wrong if wrong else "ok"))
            if wrong:
                bad.append(kind)
    finally:
        shell(f"rm -f /sdcard/Download/{IMAGE}")
    print("all ok" if not bad else "failed: " + ", ".join(bad))
    sys.exit(1 if bad else 0)


main()
