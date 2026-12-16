#!/usr/bin/env python3
"""The Android beta's logs read as the numbers the port is judged by (docs/android/plan.md, docs/android/probadores.md):
which phone and GPU, which driver (the system's or Turnip) and preset, the game's and the picture's rate minute by minute
with the phone's heat ("[perf]" lines), crashes and hangs, and the online sessions (network, frames whose sync was
checked, frames out of sync, the deepest rollback).

    python tools/android/beta_report.py <logs folder or .log files>...

A folder is searched for mk9_*.log (each one a run of the game) and crash_*/hang_* reports. Testers send them with the
"MK9 logs" icon.
"""
import os
import re
import sys

LINE = re.compile(r'^\[(?P<time>[\d-]+ [\d:.]+)\] \[(?P<level>\w+)\] \[\w+\] \[t\d+\] (?P<text>.*)$')
PHONE = re.compile(r'\[hardware\] phone: (.*)')
GPU = re.compile(r'\[hardware\] (.+?) \(vendor ([0-9A-F]{4}), \d+ MB of its own\), (\d+) MB of RAM, (\d+) threads')
VULKAN = re.compile(r'\[hardware\] Vulkan (\S+) there, \w+ memory, driver (.*)')
PRESET = re.compile(r'first start: quality preset "(.+?)"')
RENDERER = re.compile(r'Renderer: (.*)')
NO_DEVICE = re.compile(r'No device: (.*)')
TURNIP = re.compile(r"\[gpu\] Mesa's Turnip loaded|Turnip on (.*?):")
PERF = re.compile(r'\[perf\] minute (\d+): game ([\d.]+) fps \(slowest second (\d+)\), picture ([\d.]+) fps '
                  r'\(slowest (\d+)\), (\d+) % of the frames drawn(?:; thermal (\d+) \((\w+)\))?'
                  r'(?:, headroom ([\d.]+))?(?:, battery ([\d.]+) C)?')
UPDATE = re.compile(r'\[update\] newest release \S+ \(.*?\), this program (\S+)')
NET_START = re.compile(r'\[net\] session started')
NET_NETWORK = re.compile(r"\[net\] this phone's network: (\w+)")
NET_PEER = re.compile(r'\[net\] player (\d+) has mk9-lauta (\S+)')
NET_CHECKED = re.compile(r'(\d+) frames\' sync checked(?:; (\d+) frame\(s\) out of sync)?')
NET_ROLLBACK = re.compile(r'rollback: (\d+) rollbacks \((\d+) frames run again, deepest (\d+)\)')
NET_END = re.compile(r'\[net\] session ended: (.*)')
DESYNC = re.compile(r'DESYNC|out of sync, the first')
CRASH = re.compile(r'\[crash\]')
HANG = re.compile(r'\[hang\] no frame presented')


def read_log(path):
    run = {'path': path, 'perf': [], 'sessions': [], 'crashes': [], 'hangs': [], 'renderer': None, 'turnip': False}
    session = None
    peers = []  # "player N has ..." comes as the session is being set up, before its "session started"
    with open(path, encoding='utf-8', errors='replace') as f:
        for raw in f:
            m = LINE.match(raw.rstrip('\n'))
            text = m.group('text') if m else raw.strip()
            if (g := PHONE.search(text)):
                run['phone'] = g.group(1)
            elif (g := GPU.search(text)):
                run['gpu'], run['ram_mb'] = g.group(1), int(g.group(3))
            elif (g := VULKAN.search(text)):
                run['vulkan'] = f'Vulkan {g.group(1)}, driver {g.group(2)}'
            elif (g := PRESET.search(text)):
                run['preset'] = g.group(1)
            elif (g := NO_DEVICE.search(text)):
                run['no_device'] = g.group(1)
            elif (g := RENDERER.search(text)):
                run['renderer'] = g.group(1)
            elif TURNIP.search(text):
                run['turnip'] = True
            elif (g := UPDATE.search(text)):
                run['version'] = g.group(1)
            elif (g := PERF.search(text)):
                run['perf'].append({
                    'minute': int(g.group(1)), 'game': float(g.group(2)), 'game_min': int(g.group(3)),
                    'picture': float(g.group(4)), 'picture_min': int(g.group(5)), 'drawn': int(g.group(6)),
                    'thermal': int(g.group(7)) if g.group(7) else None, 'thermal_name': g.group(8),
                    'headroom': float(g.group(9)) if g.group(9) else None,
                    'battery': float(g.group(10)) if g.group(10) else None})
            elif NET_START.search(text):
                session = {'network': None, 'peers': peers, 'checked': 0, 'out_of_sync': 0, 'deepest': 0,
                           'rollbacks': 0, 'end': None, 'desync_lines': 0}
                peers = []
                run['sessions'].append(session)
            elif session is not None and (g := NET_NETWORK.search(text)):
                session['network'] = g.group(1)
            elif (g := NET_PEER.search(text)):
                (session['peers'] if session is not None else peers).append(f'player {g.group(1)} {g.group(2)}')
            elif (g := NET_END.search(text)) and session is not None:
                session['end'] = g.group(1)
                session = None
            if session is not None:
                if (g := NET_CHECKED.search(text)):
                    session['checked'] = max(session['checked'], int(g.group(1)))
                    if g.group(2):
                        session['out_of_sync'] = max(session['out_of_sync'], int(g.group(2)))
                if (g := NET_ROLLBACK.search(text)):
                    session['rollbacks'] = max(session['rollbacks'], int(g.group(1)))
                    session['deepest'] = max(session['deepest'], int(g.group(3)))
                if DESYNC.search(text):
                    session['desync_lines'] += 1
            if CRASH.search(text):
                run['crashes'].append(text[:200])
            if HANG.search(text):
                run['hangs'].append(text[:200])
    return run


def report(run):
    out = [f"== {os.path.basename(run['path'])}" + (f" (mk9-lauta {run['version']})" if run.get('version') else '')]
    out.append(f"phone: {run.get('phone', '(not in this log: a build before beta 3)')}")
    if run.get('gpu'):
        out.append(f"GPU: {run['gpu']}, {run.get('vulkan', 'Vulkan ?')}; {run.get('ram_mb', 0)} MB of RAM")
    if run.get('no_device'):
        out.append(f"NO RENDERER: {run['no_device']}")
    out.append(f"renderer: {run['renderer'] or '(none)'}{' [Turnip]' if run['turnip'] else ''}"
               + (f"; first start preset: {run['preset']}" if run.get('preset') else ''))
    perf = run['perf']
    if perf:
        game_avg = sum(p['game'] for p in perf) / len(perf)
        pic_avg = sum(p['picture'] for p in perf) / len(perf)
        game_low = min(p['game'] for p in perf)
        worst_second = min(p['game_min'] for p in perf)
        thermal = [p['thermal'] for p in perf if p['thermal'] is not None]
        battery = [p['battery'] for p in perf if p['battery'] is not None]
        below = sum(1 for p in perf if p['game'] < 59.0)
        out.append(f"perf: {len(perf)} minutes; game {game_avg:.1f} fps on average, lowest minute {game_low:.1f}, "
                   f"slowest second {worst_second}; {below} minute(s) under 59; picture {pic_avg:.1f} fps on average"
                   + (f"; thermal up to {max(thermal)}" if thermal else '')
                   + (f"; battery {min(battery):.1f}-{max(battery):.1f} C" if battery else ''))
    else:
        out.append('perf: no [perf] lines (a build before beta 3, or under a minute of play)')
    out.append(f"crashes: {len(run['crashes'])}; hangs: {len(run['hangs'])}")
    for line in run['crashes'][:3] + run['hangs'][:3]:
        out.append(f"    {line}")
    for i, s in enumerate(run['sessions'], 1):
        out.append(f"online session {i}: network {s['network'] or '?'}; {', '.join(s['peers']) or 'peers ?'}; "
                   f"{s['checked']} frames' sync checked, {s['out_of_sync']} out of sync"
                   f"{' (DESYNC lines: %d)' % s['desync_lines'] if s['desync_lines'] else ''}; "
                   f"{s['rollbacks']} rollbacks, deepest {s['deepest']}; ended: {s['end'] or '(still on)'}")
    return '\n'.join(out)


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    logs, reports = [], []
    for arg in sys.argv[1:]:
        if os.path.isdir(arg):
            for name in sorted(os.listdir(arg)):
                path = os.path.join(arg, name)
                if name.startswith('mk9_') and name.endswith('.log'):
                    logs.append(path)
                elif name.startswith(('crash_', 'hang_')):
                    reports.append(path)
        else:
            logs.append(arg)
    runs = [read_log(p) for p in logs]
    for run in runs:
        print(report(run))
        print()
    sessions = [s for r in runs for s in r['sessions']]
    print(f"== all: {len(runs)} runs, {sum(len(r['perf']) for r in runs)} minutes measured, "
          f"{sum(len(r['crashes']) for r in runs)} crashes, {sum(len(r['hangs']) for r in runs)} hangs, "
          f"{len(sessions)} online sessions ({sum(s['checked'] for s in sessions)} frames' sync checked, "
          f"{sum(s['out_of_sync'] for s in sessions)} out of sync; networks: "
          f"{', '.join(sorted({s['network'] or '?' for s in sessions})) or '-'})")
    if reports:
        print(f"reports: {', '.join(os.path.basename(r) for r in reports)}")


if __name__ == '__main__':
    main()
