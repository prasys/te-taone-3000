#!/usr/bin/env python3
"""Verify or extract SimCity 3000 Unlimited (GOG 2.0.949(a)) into work/game/."""

import argparse
import glob
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_OUT = os.path.join(ROOT, "work", "game")
DOWNLOADS = "/Users/pradeesh/Downloads"
INSTALLER_PATTERN = "setup_simcity_3000_unlimited*.exe"
EXPECTED_EXE_SHA256 = "42e30ce0e3188c4b92058d97a3e2ec571aada0b23de4a8797330b82bab862f4e"
REQUIRED_FILES = [
    "Apps/SC3U.exe",
    "Apps/GZGraphicD.dll",
    "Apps/GZWIND.DLL",
    "Apps/UV.DLL",
    "Apps/MSVCRT.DLL",
]


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def find_installer():
    """Pick the shortest matching GOG installer name in Downloads (read-only scan)."""
    matches = sorted(glob.glob(os.path.join(DOWNLOADS, INSTALLER_PATTERN)), key=len)
    return matches[0] if matches else None


def verify_output(out_dir):
    """Check the extracted tree and the SC3U.exe identity; print mismatch details."""
    missing = [name for name in REQUIRED_FILES if not os.path.isfile(os.path.join(out_dir, name))]
    if missing:
        return False
    exe_path = os.path.join(out_dir, "Apps/SC3U.exe")
    actual = sha256_file(exe_path)
    if actual != EXPECTED_EXE_SHA256:
        print(f"ERROR: SC3U.exe SHA-256 mismatch: got {actual}, expected {EXPECTED_EXE_SHA256}", file=sys.stderr)
        return False
    return True


def guard_output(out_dir):
    """Refuse output locations that would write into the read-only Downloads tree."""
    real = os.path.realpath(out_dir)
    downloads = os.path.realpath(DOWNLOADS)
    if real == os.sep or real == downloads or real.startswith(downloads + os.sep):
        raise SystemExit(f"ERROR: refusing to write game files to {real}")


def merge_tree(source_root, out_dir):
    """Move fresh extractions into place, merging directories on --force reruns."""
    os.makedirs(out_dir, exist_ok=True)
    for entry in os.listdir(source_root):
        src = os.path.join(source_root, entry)
        dst = os.path.join(out_dir, entry)
        if not os.path.exists(dst):
            shutil.move(src, dst)
        elif os.path.isdir(src):
            shutil.copytree(src, dst, dirs_exist_ok=True)
        else:
            shutil.copy2(src, dst)


def extract_installer(installer, out_dir):
    """Extract into a sibling staging dir, then merge; the installer stays untouched."""
    tool = shutil.which("innoextract")
    if not tool:
        print("ERROR: innoextract not found (brew install innoextract)", file=sys.stderr)
        return False
    parent = os.path.dirname(out_dir) or "."
    os.makedirs(parent, exist_ok=True)
    staging = tempfile.mkdtemp(prefix=".sc3k-setup-", dir=parent)
    try:
        print(f"[setup_game] Extracting {installer} -> {staging} ...")
        result = subprocess.run([tool, "-s", "-d", staging, installer], check=False)
        if result.returncode != 0:
            print(f"ERROR: innoextract exited with {result.returncode}", file=sys.stderr)
            return False
        source_root = staging
        if not os.path.isdir(os.path.join(staging, "Apps")) and os.path.isdir(
            os.path.join(staging, "app", "Apps")
        ):
            source_root = os.path.join(staging, "app")
        merge_tree(source_root, out_dir)
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    return True


def main():
    parser = argparse.ArgumentParser(description="Extract GOG SimCity 3000 Unlimited files into work/game/")
    parser.add_argument(
        "--installer",
        help="Path to the GOG setup exe (read-only); default: auto-detect in Downloads",
    )
    parser.add_argument("--out", default=DEFAULT_OUT, help=f"Destination game dir (default: {DEFAULT_OUT})")
    parser.add_argument("--force", action="store_true", help="Re-extract even if the existing tree verifies")
    args = parser.parse_args()

    out_dir = os.path.abspath(args.out)
    guard_output(out_dir)

    if not args.force and verify_output(out_dir):
        print(f"[setup_game] Verified existing extraction in {out_dir}")
    else:
        installer = os.path.abspath(args.installer) if args.installer else find_installer()
        if not installer or not os.path.isfile(installer):
            print(
                "ERROR: GOG installer not found. Pass --installer or place "
                f"{INSTALLER_PATTERN} in {DOWNLOADS}.",
                file=sys.stderr,
            )
            return 1
        if not extract_installer(installer, out_dir):
            return 1

    if not verify_output(out_dir):
        print(
            f"ERROR: extracted tree in {out_dir} is incomplete or has the wrong SC3U.exe",
            file=sys.stderr,
        )
        return 1

    exe_path = os.path.join(out_dir, "Apps/SC3U.exe")
    apps_dir = os.path.join(out_dir, "Apps")
    dll_count = sum(1 for name in os.listdir(apps_dir) if name.lower().endswith(".dll"))
    print("[setup_game] Game files ready:")
    print(f"  Apps/SC3U.exe  {os.path.getsize(exe_path):,} bytes  sha256 {EXPECTED_EXE_SHA256} (MATCH)")
    print(f"  Apps/*.dll     {dll_count} modules")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
