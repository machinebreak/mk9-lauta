#!/usr/bin/env python3
"""Fetches DXC (the DirectX shader compiler) for building on macOS into XenosRecomp's dxc-bin folder.

The shader package's build runs DXC on the build machine, but its binaries are not kept in this repository. Upstream
XenosRecomp takes them from renderbag/dxc-bin as a submodule; this script downloads that same commit's macOS files
(a universal dxc-macos and libdxcompiler.dylib) and checks them against the hashes below.

Usage:
    python3 tools/fetch_dxc.py            download what is missing or different
    python3 tools/fetch_dxc.py --check    only check the files already there
"""
import argparse
import hashlib
import os
import stat
import sys
import urllib.request

COMMIT = '12395e36295f950361ca842d8cc461492412facc'  # hedge-dev/XenosRecomp's thirdparty/dxc-bin submodule
BASE = f'https://raw.githubusercontent.com/renderbag/dxc-bin/{COMMIT}'
FILES = {
    # path in dxc-bin: (sha256, executable)
    'bin/arm64/dxc-macos': ('558cdf922804ea365835a2a283a19865eee7b7443d74ec8635c3fe62c1e5f01d', True),
    'lib/arm64/libdxcompiler.dylib': ('07f737a4a8d4aea2c58f6b5bdab87a39c1548236a4860a59cfd8df21d0f5978d', False),
}


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true', help='only check the files already there')
    args = parser.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    target = os.path.join(root, 'app', 'thirdparty', 'reblue-XenosRecomp', 'thirdparty', 'dxc-bin')
    failed = False
    for rel, (digest, executable) in FILES.items():
        path = os.path.join(target, rel)
        if os.path.isfile(path) and sha256(path) == digest:
            print(f'{rel}: ok')
            continue
        if args.check:
            print(f'{rel}: missing or different')
            failed = True
            continue
        os.makedirs(os.path.dirname(path), exist_ok=True)
        part = path + '.part'
        print(f'{rel}: downloading')
        with urllib.request.urlopen(f'{BASE}/{rel}') as response, open(part, 'wb') as out:
            while chunk := response.read(1 << 20):
                out.write(chunk)
        got = sha256(part)
        if got != digest:
            os.remove(part)
            sys.exit(f'{rel}: sha256 {got}, expected {digest}')
        os.replace(part, path)
        if executable:
            os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
        print(f'{rel}: ok')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
