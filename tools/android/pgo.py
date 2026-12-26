"""The Android version's profile: what a build that counts saw in the emulator, as out/pgo/mk9.profdata (docs/android/
building.md, "The profile").

    python -X utf8 tools/android/pgo.py            # the counts in the emulator, merged
    python -X utf8 tools/android/pgo.py --add      # with those of the profile there is (an online guest's, for one)
    python -X utf8 tools/android/pgo.py --show     # only say what the profile there is has

The counts come from the translated game: the profile stays in out/, like app/generated.
"""
import glob
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SDK = os.path.join(os.path.dirname(ROOT), '_tools', 'android-sdk')
ADB = os.path.join(SDK, 'platform-tools', 'adb.exe')
FILES = '/sdcard/Android/data/site.lauta.mk9/files'
OUT = os.path.join(ROOT, 'out', 'pgo')
PROFILE = os.path.join(OUT, 'mk9.profdata')


def tool(name):
    found = glob.glob(os.path.join(SDK, 'ndk', '*', 'toolchains', 'llvm', 'prebuilt', '*', 'bin', name + '.exe'))
    if not found:
        sys.exit(f'no {name} in {SDK}')
    return found[-1]


def show():
    out = subprocess.run([tool('llvm-profdata'), 'show', '--topn=15', PROFILE], capture_output=True, text=True).stdout
    print(out)


def main():
    if '--show' in sys.argv:
        return show()
    os.makedirs(OUT, exist_ok=True)
    listed = subprocess.run([ADB, 'shell', f'ls {FILES}/*.profraw'], capture_output=True, text=True).stdout.split()
    if not listed:
        sys.exit('no counts in the phone: run the build made with -Pgo make for over a minute')
    pulled = []
    for path in listed:
        here = os.path.join(OUT, os.path.basename(path))
        subprocess.run([ADB, 'pull', path, here], check=True, stdout=subprocess.DEVNULL)
        print(f'{os.path.basename(path)}: {os.path.getsize(here) / 1e6:.0f} MB')
        pulled.append(here)
    if '--add' in sys.argv and os.path.exists(PROFILE):
        pulled.append(PROFILE)
    subprocess.run([tool('llvm-profdata'), 'merge', '-o', PROFILE + '.new', *pulled], check=True)
    os.replace(PROFILE + '.new', PROFILE)
    print(f'{PROFILE}: {os.path.getsize(PROFILE) / 1e6:.1f} MB')
    show()


if __name__ == '__main__':
    main()
