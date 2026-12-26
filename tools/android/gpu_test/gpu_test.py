"""The GPU's test (app/src/renut_engine/gpu/render/gpu_self_test.h) on the phone or emulator adb sees: the installed app
draws with every pipeline of its list, without the game's files, and what it wrote comes back here.

  python -u -X utf8 tools/android/gpu_test/gpu_test.py [--args=--mk9_graphics_config=2,...] [--out out/emu/gpu_test]
         [--minutes 20]

--args: more options of the game's (mk9_gpu_test_count=200 for a short one, mk9_gpu_test_die=N to see it go on after a
death). The report, the picture and the last log are left in --out.
"""
import argparse
import os
import pathlib
import subprocess
import sys
import time

PACKAGE = 'site.lauta.mk9'
LOGS = f'/sdcard/Android/data/{PACKAGE}/files/logs'
ENV = dict(os.environ, MSYS_NO_PATHCONV='1')


def adb(*args, check=False):
    p = subprocess.run(['adb', *args], capture_output=True, env=ENV)
    if check and p.returncode:
        sys.exit(p.stderr.decode(errors='replace'))
    return p.stdout.decode(errors='replace').replace('\r', '')


def reports():
    return set(adb('shell', f'ls {LOGS}/gpu_test_*.txt 2>/dev/null').split())


def newest_log():
    return adb('shell', f'ls -t {LOGS}/mk9_0*.log {LOGS}/mk9_[1-9]*.log 2>/dev/null | head -1').strip()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--args', default='')
    parser.add_argument('--out', default='out/emu/gpu_test')
    parser.add_argument('--minutes', type=float, default=20)
    args = parser.parse_args()
    out = pathlib.Path(args.out)
    out.mkdir(parents=True, exist_ok=True)
    before = reports()
    adb('shell', 'am', 'force-stop', PACKAGE)
    adb('shell', f'rm -f {LOGS}/gpu_test.progress')
    given = ','.join(['--mk9_gpu_test=auto', *filter(None, [args.args])])
    adb('shell', 'am', 'start', '-n', f'{PACKAGE}/.MK9Activity', '--esa', f'{PACKAGE}.ARGS', f"'{given}'", check=True)
    began = time.time()
    last_pid, starts, said = '', 0, ''
    while time.time() - began < args.minutes * 60:
        time.sleep(1)
        pid = adb('shell', 'pidof', PACKAGE).strip()
        if pid and pid != last_pid:
            last_pid, starts = pid, starts + 1
            print(f'{time.time() - began:7.1f} s  process {pid} (start {starts})')
        log = newest_log()
        lines = adb('shell', f'grep "gpu test" {log} | tail -1').strip().splitlines() if log else []
        if lines and lines[-1] != said and 'gpu test]' in lines[-1]:
            said = lines[-1]
            print(f'{time.time() - began:7.1f} s  {said.split("gpu test]", 1)[-1].strip()[:150]}')
        new = reports() - before
        if new:
            time.sleep(1)
            path = sorted(new)[-1]
            for name in (path, path.replace('.txt', '.png'), newest_log()):
                adb('pull', name, str(out / name.rsplit('/', 1)[-1]))
            print((out / path.rsplit('/', 1)[-1]).read_text(encoding='utf-8', errors='replace')[:3500])
            return
    print('no report in time')
    adb('pull', newest_log(), str(out / 'last.log'))
    adb('shell', 'am', 'force-stop', PACKAGE)
    sys.exit(1)


main()
