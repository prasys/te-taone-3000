#!/usr/bin/env python3
"""Inspect SC3K_DUMP_FRAMES PPM dumps to prove frames contain rendered content."""

import argparse
import glob
import json
import os
import sys

from ppm_to_png import read_ppm

DEFAULT_DIRECTORY = os.path.join("work", "user", "frames")
_HEADERS = ("frame", "size", "non_black_%", "mean_luma", "colors", "bbox")


def collect_frames(paths, pattern):
    """Expand directories/files into a deterministic list of PPM paths."""
    frames = []
    for path in paths:
        if os.path.isdir(path):
            frames.extend(sorted(glob.glob(os.path.join(path, pattern))))
        elif os.path.isfile(path):
            frames.append(path)
        else:
            raise OSError(f"no such file or directory: {path}")
    return frames


def analyze(width, height, pixels, min_nonblack_pct):
    """Return a stats dict; quantization is 4 bits per channel (4096 buckets)."""
    count = width * height
    if count <= 0 or len(pixels) != count * 3:
        raise ValueError("pixel buffer does not match the requested dimensions")

    non_black = 0
    luma_sum = 0
    colors = set()
    x0, y0 = width, height
    x1 = y1 = -1
    for index in range(0, len(pixels), 3):
        red, green, blue = pixels[index], pixels[index + 1], pixels[index + 2]
        luma_sum += 54 * red + 183 * green + 19 * blue
        colors.add(((red >> 4) << 8) | ((green >> 4) << 4) | (blue >> 4))
        if red or green or blue:
            non_black += 1
            pixel = index // 3
            x, y = pixel % width, pixel // width
            if x < x0:
                x0 = x
            if x > x1:
                x1 = x
            if y < y0:
                y0 = y
            if y > y1:
                y1 = y
    non_black_pct = 100.0 * non_black / count
    return {
        "width": width,
        "height": height,
        "non_black_pct": round(non_black_pct, 4),
        "mean_luma": round(luma_sum / (count * 256.0), 3),
        "unique_colors": len(colors),
        "bbox": [x0, y0, x1, y1] if non_black else None,
        "blank": non_black_pct < min_nonblack_pct,
    }


def _print_table(rows):
    widths = [len(header) for header in _HEADERS]
    for row in rows:
        for index, cell in enumerate(row):
            widths[index] = max(widths[index], len(str(cell)))

    def format_row(row):
        return "  ".join(
            str(cell).ljust(widths[index]) for index, cell in enumerate(row)
        ).rstrip()

    print(format_row(_HEADERS))
    print("  ".join("-" * width for width in widths).rstrip())
    for row in rows:
        print(format_row(row))


def inspect_frames(paths, pattern="*.ppm", min_nonblack_pct=0.01, emit_table=True):
    """Print per-frame statistics and return (failed, blank_frames, results)."""
    rows = []
    results = []
    failed = False

    for ppm_path in collect_frames(paths, pattern):
        frame = os.path.splitext(os.path.basename(ppm_path))[0]
        try:
            width, height, pixels = read_ppm(ppm_path)
            stats = analyze(width, height, pixels, min_nonblack_pct)
        except (OSError, ValueError) as exc:
            print(f"error: {exc}", file=sys.stderr)
            rows.append((frame, "ERROR", "-", "-", "-", "-"))
            failed = True
            continue

        stats["path"] = ppm_path
        stats["frame"] = frame
        results.append(stats)
        bbox = "-" if stats["bbox"] is None else ",".join(str(v) for v in stats["bbox"])
        rows.append(
            (
                frame,
                f'{width}x{height}',
                f'{stats["non_black_pct"]:.2f}',
                f'{stats["mean_luma"]:.1f}',
                stats["unique_colors"],
                bbox,
            )
        )

    if not rows:
        print(f"No PPM files matched {pattern!r} in {', '.join(paths)}", file=sys.stderr)
    elif emit_table:
        _print_table(rows)
    blank = [stats["path"] for stats in results if stats["blank"]]
    return failed, blank, results


def main():
    parser = argparse.ArgumentParser(
        description="Inspect SC3K_DUMP_FRAMES PPM dumps and report whether they are blank."
    )
    parser.add_argument(
        "paths",
        nargs="*",
        default=[DEFAULT_DIRECTORY],
        help=f"PPM files or directories (default: {DEFAULT_DIRECTORY})",
    )
    parser.add_argument(
        "--pattern", default="*.ppm", help="Directory glob for PPM files (default: *.ppm)"
    )
    parser.add_argument(
        "--min-nonblack-pct",
        type=float,
        default=0.01,
        help="Non-black percentage below which a frame counts as blank (default: 0.01)",
    )
    parser.add_argument("--fail-blank", action="store_true", help="Exit 1 if any frame is blank")
    parser.add_argument("--json", action="store_true", help="Emit machine-readable JSON")
    args = parser.parse_args()

    try:
        failed, blank, results = inspect_frames(
            args.paths, args.pattern, args.min_nonblack_pct, emit_table=not args.json
        )
    except OSError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    if args.json:
        print(json.dumps(results, indent=2))
    if blank and args.fail_blank:
        print(f"blank frames: {', '.join(blank)}", file=sys.stderr)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
