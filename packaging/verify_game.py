#!/usr/bin/env python3
"""Check an extracted game tree against the GOG 2.0.949(a) layout the runtime needs.

    python3 packaging/verify_game.py <game_dir>

Every module of the dense runtime graph must exist in Apps/ with its exact name,
Res/ and Sys/ must be populated, and SC3U.exe must have the pinned SHA-256.
"""
import hashlib
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tools'))

from run_catalog import DENSE, MAIN  # noqa: E402
from setup_game import EXPECTED_EXE_SHA256  # noqa: E402


def sha256(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()


def main():
    if len(sys.argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    apps = os.path.join(sys.argv[1], 'Apps')
    if not os.path.isdir(apps):
        print('ERROR: %s is missing' % apps, file=sys.stderr)
        return 1
    present = set(os.listdir(apps))
    errors = ['missing Apps/%s' % n for n, _ in DENSE if n not in present]
    counts = {}
    for sub in ('Res', 'Sys'):
        d = os.path.join(apps, sub)
        counts[sub] = sum(len(fs) for _, _, fs in os.walk(d)) if os.path.isdir(d) else 0
        if not counts[sub]:
            errors.append('Apps/%s is missing or empty' % sub)
    exe = os.path.join(apps, MAIN)
    if os.path.isfile(exe):
        got = sha256(exe)
        if got != EXPECTED_EXE_SHA256:
            errors.append('%s SHA-256 %s, expected %s (not GOG 2.0.949(a))' % (MAIN, got, EXPECTED_EXE_SHA256))
    for e in errors:
        print('ERROR: ' + e, file=sys.stderr)
    if errors:
        return 1
    print('[verify] GOG 2.0.949(a) layout OK: %d runtime modules, Res %d files, Sys %d files, %s %s'
          % (len(DENSE), counts['Res'], counts['Sys'], MAIN, EXPECTED_EXE_SHA256))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
