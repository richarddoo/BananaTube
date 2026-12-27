#!/usr/bin/env python3
"""Build and run the host-side unit tests for src/player_ui.h.

Uses the Zig toolchain from the BananaTube build cache when BT_BUILD_DIR is set (or a sibling
zig/zig.exe exists), otherwise falls back to zig/g++/clang++ on PATH.
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'tests', 'test_player_ui.cpp')
INCLUDE = os.path.join(ROOT, 'src')


def find_zig():
    cands = []
    bd = os.environ.get('BT_BUILD_DIR')
    if bd:
        cands += [os.path.join(bd, 'zig', 'zig.exe'), os.path.join(bd, 'zig', 'zig')]
    for base in (ROOT, os.path.dirname(ROOT), tempfile.gettempdir()):
        cands += [os.path.join(base, 'bananatube-phase3', 'zig', 'zig.exe'),
                  os.path.join(base, 'zig', 'zig.exe')]
    found = shutil.which('zig')
    if found:
        cands.append(found)
    for c in cands:
        if c and os.path.isfile(c):
            return [c, 'c++']
    return None


def find_cxx():
    for name in ('g++', 'clang++', 'c++'):
        found = shutil.which(name)
        if found:
            return [found]
    return None


def main():
    cmd = find_zig() or find_cxx()
    if not cmd:
        print('No C++ compiler found (set BT_BUILD_DIR or put zig/g++ on PATH).', file=sys.stderr)
        return 2
    outdir = tempfile.mkdtemp(prefix='bananatube-tests-')
    exe = os.path.join(outdir, 'test_player_ui' + ('.exe' if os.name == 'nt' else ''))
    build = cmd + ['-std=c++17', '-O1', '-Wall', '-Wextra', '-I' + INCLUDE, SRC, '-o', exe]
    print('building:', ' '.join(build), flush=True)
    r = subprocess.run(build)
    if r.returncode != 0:
        shutil.rmtree(outdir, ignore_errors=True)
        return r.returncode
    try:
        r = subprocess.run([exe])
        return r.returncode
    finally:
        shutil.rmtree(outdir, ignore_errors=True)


if __name__ == '__main__':
    sys.exit(main())
