"""What a phone's GPU reads and writes back in a frame, from the trace the PC build leaves.

    MK9_TRACE_PASSES=C:/somewhere/passes.txt mk9.exe --renut_gpu_backend=vulkan ...
    python tools/android/pass_report.py passes.txt [--window N] [--list]

Phones' GPUs draw by tiles: at the start of each pass they read the images they draw on from memory into the tiles, and
write them back at its end, needed or not, unless the pass itself clears them (renut_vulkan_tile_passes). The trace has a
tenth of a second of every ten; this takes one window of it (the last by default) and adds up those reads and writes, and
how many of them nothing needed:

  a read of an image that is cleared whole before the first draw of the pass, by a clear inside it;
  a write of an image whose next use is to be cleared whole.

And how many barriers have the vertices of what comes next wait for the pixels of what came before, which keeps such a GPU
from working on both at once (renut_vulkan_exact_stages).

--list prints the passes in order.
"""
import argparse
import collections
import re

# plume's RenderFormat numbers, as in plume_render_interface_types.h: read from it so that they stay right
import os
TYPES = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "app", "thirdparty", "plume",
                     "plume_render_interface_types.h")


def formats():
    text = open(TYPES, encoding="utf-8").read()
    names = re.search(r"enum class RenderFormat \{(.*?)\};", text, re.S).group(1)
    names = [n.strip() for n in re.sub(r"//[^\n]*", "", names).split(",") if n.strip()]
    layouts = re.search(r"enum class RenderTextureLayout \{(.*?)\};", text, re.S).group(1)
    layouts = [n.split("=")[0].strip() for n in re.sub(r"//[^\n]*", "", layouts).split(",") if n.strip()]
    return names, layouts


def bytes_of(name):
    if name == "D32_FLOAT_S8_UINT":
        return 5
    bits = sum(int(n) for n in re.findall(r"[RGBADSX](\d+)", name.split("_")[0] if not name.startswith("D") else name))
    return max(1, bits // 8)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("trace")
    parser.add_argument("--window", type=int, default=-1)
    parser.add_argument("--list", action="store_true")
    options = parser.parse_args()
    names, layouts = formats()
    windows = [w for w in open(options.trace, encoding="utf-8", errors="replace").read().split("window ends\n") if "pass " in w]
    window = windows[options.window]
    # the first and the last list may be cut by the window: the whole ones between them are the frames
    lists = re.findall(r"begin (\S+)\n(.*?)end \1\n", window, re.S)
    lists = [text for _, text in lists if "pass " in text]
    window = "".join(lists)
    frames = max(1, len(lists))
    waits = [(int(a, 16), int(b, 16)) for a, b in re.findall(r"stages \S+ ([0-9A-F]+) to ([0-9A-F]+)", window)]
    pixels, vertices = 0x80 | 0x100 | 0x200 | 0x400 | 0x1000, 0x2 | 0x4 | 0x8  # VkPipelineStageFlagBits; copies too
    held = sum(1 for a, b in waits if a & pixels and b & vertices)
    events = []  # (kind, ...) in order
    current = {}
    images = {}  # handle -> (name, format, w, h)

    def image(handle, fmt=None, w=0, h=0, depth=False):
        if handle not in images:
            images[handle] = [("D" if depth else "C") + str(len(images)), fmt, w, h]
        return handle

    for line in window.splitlines():
        t = line.split()
        if not t:
            continue
        if t[0] == "pass":
            w, h = (int(v) for v in t[2].split("x"))
            p = {"w": w, "h": h, "images": [], "cleared": set(), "unread": set(), "draws": 0, "first": 0, "why": "", "late": 0}
            i = 3
            while i < len(t):
                if t[i] == "colour":
                    p["images"].append(image(t[i + 1], int(t[i + 2]), w, h))
                else:
                    p["images"].append(image(t[i + 1], int(t[i + 2]), w, h, True))
                    p["depth"] = t[i + 1]
                    p["read_only"] = t[i] == "depth-read"
                i += 3
            current[t[1]] = p
            events.append(("pass", p))
        elif t[0] == "clear":
            p = current.get(t[1])
            if not p:
                continue
            m = re.match(r"clear \S+ (colour|depth) (\d+) after (\d+) draws: (-?\d+),(-?\d+) (\d+)x(\d+)", line)
            whole = int(m.group(4)) <= 0 and int(m.group(5)) <= 0 and int(m.group(6)) >= p["w"] and int(m.group(7)) >= p["h"]
            target = p["images"][int(m.group(2))] if m.group(1) == "colour" else p.get("depth")
            if whole and m.group(3) == "0":
                p["cleared"].add(target)
                if line.endswith("as it begins"):
                    p["unread"].add(target)
            else:
                p["late"] += 1
        elif t[0] == "done":
            p = current.pop(t[1], None)
            if p:
                p["draws"] = int(t[2])
                p["first"] = int(t[7].rstrip(":"))
                p["why"] = " ".join(t[8:])
        elif t[0] == "barrier":
            if t[3] in images:
                events.append(("barrier", t[3], layouts[int(t[4])], layouts[int(t[6])]))
        elif t[0] == "copy":
            events.append(("copy", t[3], t[5]))
    # what comes next for each image after each event
    size = lambda h, p: p["w"] * p["h"] * bytes_of(names[images[h][1]])
    loads = stores = wasted_loads = wasted_stores = 0
    passes = [e[1] for e in events if e[0] == "pass"]
    number = 0
    lines = []
    for n, event in enumerate(events):
        if event[0] == "copy":
            who = [images[h][0] if h in images else "?" for h in event[1:3]]
            lines.append("      copy %s <- %s" % tuple(who))
            continue
        if event[0] == "barrier":
            lines.append("      %s: %s -> %s" % (images[event[1]][0], event[2], event[3]))
            continue
        p = event[1]
        number += 1
        text = []
        for h in p["images"]:
            name, fmt = images[h][0], names[images[h][1]]
            mb = size(h, p) / 1e6
            read_only = h == p.get("depth") and p.get("read_only")
            note = ""
            if h not in p["unread"]:
                loads += mb
            if h in p["cleared"]:
                wasted_loads += mb if h not in p["unread"] else 0
                note += " cleared"
            if not read_only:
                stores += mb
                nxt = "end of the trace"
                for later in events[n + 1:]:
                    if later[0] == "pass" and h in later[1]["images"]:
                        nxt = "cleared" if h in later[1]["cleared"] else "drawn on"
                        break
                    if later[0] == "copy" and h == later[2]:
                        nxt = "copied"
                        break
                    if later[0] == "copy" and h == later[1]:
                        nxt = "written"
                        break
                    if later[0] == "barrier" and later[1] == h and "READ" in later[3] and "DEPTH" not in later[3]:
                        nxt = "sampled"
                        break
                if nxt == "cleared":
                    wasted_stores += mb
                note += " then " + nxt
            text.append("%s %s%s" % (name, fmt, note))
        lines.append("%4d  %dx%d  %d draws%s%s  [%s]  ends: %s" % (
            number, p["w"], p["h"], p["draws"], " (a rectangle first)" if 3 <= p["first"] <= 6 else "",
            " (%d clears later or in part)" % p["late"] if p["late"] else "",
            "; ".join(text), p["why"]))
    if options.list:
        print("\n".join(lines))
    print("window %d of %d, %d frames. A frame: %.1f passes, reads %.1f MB (%.1f of them of images cleared at once), "
          "writes %.1f MB (%.1f never read)" % (options.window % len(windows) + 1, len(windows), frames, len(passes) / frames,
                                                loads / frames, wasted_loads / frames, stores / frames, wasted_stores / frames))
    why = collections.Counter(p["why"] for p in passes)
    print("passes end by: " + ", ".join("%s %d" % (k, v) for k, v in why.most_common()))
    print("barriers: %.1f a frame, %.1f of them with vertices that wait for pixels" % (len(waits) / frames, held / frames))


if __name__ == "__main__":
    main()
