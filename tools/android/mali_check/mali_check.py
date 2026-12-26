#!/usr/bin/env python3
"""The phones' shaders through Arm's own compiler (docs/android/gpus.md): what each Mali's driver makes of the shaders of
the APK's pipelines, whether it takes them at all and what they cost.

    spirv_check.exe <shader_cache.cpp> <SPIR-V cache> --write out/pc/pipeline_list_phone.bin <folder> <kind>
    python3 mali_check.py <folder> --cores Mali-G52,Mali-G57 [--every 8] [--malioc ~/malioc/malioc] [--out costs.json]

<folder> is one written by spirv_check (tools/android/spirv_check). The compiler is the Mali Offline Compiler, part of
Arm Performance Studio (Linux; free, no account: https://developer.arm.com/Tools%20and%20Software/Arm%20Performance%20Studio).
It carries the drivers' compilers themselves (r51p0 for the GPUs up to the G78, r55p0 for the later ones), so a shader it
refuses is one those phones refuse. --every N: one of each N pixel shaders (all the vertex ones), for a quick look.
"""
import argparse
import collections
import concurrent.futures
import glob
import json
import os
import subprocess
import sys


def compile_one(malioc, core, path):
    try:
        run = subprocess.run([malioc, "--vulkan", "--format", "json", "-c", core, path], capture_output=True, text=True,
                             timeout=120)
    except subprocess.TimeoutExpired:
        return core, path, "more than two minutes", None
    try:
        shader = json.loads(run.stdout)["shaders"][0]
    except (ValueError, KeyError, IndexError):
        return core, path, "exit %d: %s" % (run.returncode, (run.stderr or run.stdout).strip()[-200:]), None
    if shader.get("errors"):
        return core, path, "; ".join(shader["errors"])[:200], None
    # cycles of the longest path by unit, and how many registers it works with, for each variant
    costs = {}
    for variant in shader.get("variants", []):
        names = [unit for unit in variant["performance"]["pipelines"]]
        cycles = variant["performance"]["longest_path_cycles"]["cycle_count"]
        properties = {p["name"]: p["value"] for p in variant.get("properties", [])}
        costs[variant["name"]] = {"cycles": dict(zip(names, cycles)), "registers": properties.get("work_registers_used"),
                                  "stack": properties.get("stack_spill_bytes") or 0}
    return core, path, None, costs


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("folder")
    p.add_argument("--cores", default="Mali-G52,Mali-G57,Mali-G710,Mali-G720")
    p.add_argument("--every", type=int, default=1)
    p.add_argument("--malioc", default=os.path.expanduser("~/malioc/malioc"))
    p.add_argument("--jobs", type=int, default=6)
    p.add_argument("--out", default="")
    a = p.parse_args()
    files = sorted(glob.glob(os.path.join(a.folder, "*.vert.spv")))
    files += sorted(glob.glob(os.path.join(a.folder, "*.frag.spv")))[::a.every]
    if not files:
        sys.exit("%s: no shaders" % a.folder)
    work = [(core, f) for core in a.cores.split(",") for f in files]
    results = collections.defaultdict(dict)
    problems = collections.defaultdict(lambda: collections.defaultdict(list))
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for core, path, problem, costs in pool.map(lambda w: compile_one(a.malioc, *w), work):
            name = os.path.basename(path)
            if problem:
                problems[core][problem].append(name)
            else:
                results[core][name] = costs
    for core in a.cores.split(","):
        good = results[core]
        print("%s: %d shaders, %d taken" % (core, len(files), len(good)))
        for problem, names in sorted(problems[core].items(), key=lambda i: -len(i[1])):
            print("  %d x %s (%s)" % (len(names), problem, names[0]))
        spilled = [n for n, c in good.items() if any(v["stack"] for v in c.values())]
        if spilled:
            print("  %d keep registers in memory (%s)" % (len(spilled), spilled[0]))
        for stage in ("vert", "frag"):
            costs = sorted((max(x or 0 for v in c.values() for x in v["cycles"].values()), n)
                           for n, c in good.items() if ".%s." % stage in n)
            if costs:
                half, most = costs[len(costs) // 2], costs[-1]
                print("  %s: cycles of the unit that limits it: %.2f the middle one, %.2f the most (%s)" %
                      (stage, half[0], most[0], most[1]))
    if a.out:
        json.dump(results, open(a.out, "w"))
    return 1 if any(problems.values()) else 0


if __name__ == "__main__":
    sys.exit(main())
