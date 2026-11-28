#!/usr/bin/env python3
"""Convert binary P6 PPM frames to PNG with only the Python standard library."""

import argparse
import os
import struct
import sys
import zlib

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
_WHITESPACE = b" \t\r\n\v\f"
_COMMENT = ord("#")


def _next_token(data, offset, path):
    """Return one header token, skipping whitespace and # comments."""
    while offset < len(data):
        while offset < len(data) and data[offset] in _WHITESPACE:
            offset += 1
        if offset < len(data) and data[offset] == _COMMENT:
            while offset < len(data) and data[offset] not in (10, 13):
                offset += 1
            continue
        break

    start = offset
    while (
        offset < len(data)
        and data[offset] not in _WHITESPACE
        and data[offset] != _COMMENT
    ):
        offset += 1
    if start == offset:
        raise ValueError(f"{path}: incomplete PPM header")
    return data[start:offset], offset


def _header_int(token, field, path):
    if not token.isdigit():
        raise ValueError(f"{path}: invalid PPM {field} {token!r}")
    return int(token)


def read_ppm(path):
    """Return (width, height, RGB bytes) from a binary P6 PPM file."""
    with open(path, "rb") as handle:
        data = handle.read()

    magic, offset = _next_token(data, 0, path)
    if magic != b"P6":
        raise ValueError(f"{path}: expected binary P6 PPM, got {magic!r}")

    values = []
    for field in ("width", "height", "maxval"):
        token, offset = _next_token(data, offset, path)
        values.append(_header_int(token, field, path))
    width, height, maxval = values

    if width <= 0 or height <= 0:
        raise ValueError(f"{path}: width and height must be positive")
    if maxval != 255:
        raise ValueError(f"{path}: maxval must be 255, got {maxval}")

    # Exactly one whitespace byte separates the header from the raster; further
    # whitespace would be pixel data and must not be skipped.
    if offset >= len(data) or data[offset] not in _WHITESPACE:
        raise ValueError(f"{path}: missing whitespace before PPM raster")
    if data[offset] == 13 and offset + 1 < len(data) and data[offset + 1] == 10:
        offset += 2
    else:
        offset += 1

    pixels = data[offset:]
    expected = width * height * 3
    if len(pixels) != expected:
        raise ValueError(
            f"{path}: expected {expected} raster bytes for {width}x{height}, "
            f"got {len(pixels)}"
        )
    return width, height, pixels


def pixel_stats(width, height, pixels):
    """Return (non-black percentage, (mean R, mean G, mean B))."""
    count = width * height
    if count <= 0 or len(pixels) != count * 3:
        raise ValueError("pixel buffer does not match the requested dimensions")

    non_black = total_r = total_g = total_b = 0
    for index in range(0, len(pixels), 3):
        red, green, blue = pixels[index], pixels[index + 1], pixels[index + 2]
        if red or green or blue:
            non_black += 1
        total_r += red
        total_g += green
        total_b += blue
    return 100.0 * non_black / count, (total_r / count, total_g / count, total_b / count)


def _png_chunk(kind, payload):
    checksum = zlib.crc32(kind + payload) & 0xFFFFFFFF
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", checksum)


def write_png(path, width, height, pixels):
    """Write RGB bytes as a truecolor, non-interlaced PNG."""
    row_bytes = width * 3
    if width <= 0 or height <= 0 or len(pixels) != row_bytes * height:
        raise ValueError("pixel buffer does not match the requested dimensions")

    # Every PNG scanline starts with filter type 0 (None).
    raster = bytearray()
    for row in range(height):
        raster.append(0)
        start = row * row_bytes
        raster.extend(pixels[start : start + row_bytes])

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    with open(path, "wb") as handle:
        handle.write(PNG_SIGNATURE)
        handle.write(_png_chunk(b"IHDR", header))
        handle.write(_png_chunk(b"IDAT", zlib.compress(bytes(raster), 9)))
        handle.write(_png_chunk(b"IEND", b""))


def convert_file(ppm_path, png_path=None):
    """Convert one PPM and return (width, height, non_black_pct, mean_rgb, png_path)."""
    if png_path is None:
        png_path = os.path.splitext(ppm_path)[0] + ".png"
    width, height, pixels = read_ppm(ppm_path)
    write_png(png_path, width, height, pixels)
    non_black_pct, mean_rgb = pixel_stats(width, height, pixels)
    return width, height, non_black_pct, mean_rgb, png_path


def _blit_scaled(canvas, canvas_width, width, height, scale, pixels, x0, y0):
    """Copy one frame into the collage, duplicating pixels `scale` times."""
    for row in range(height):
        start = row * width * 3
        row_pixels = pixels[start : start + width * 3]
        if scale == 1:
            expanded = row_pixels
        else:
            expanded = bytearray()
            for index in range(0, len(row_pixels), 3):
                expanded.extend(row_pixels[index : index + 3] * scale)
        dest_row = y0 + row * scale
        for dy in range(scale):
            base = ((dest_row + dy) * canvas_width + x0) * 3
            canvas[base : base + len(expanded)] = expanded


def build_grid(paths, cols=0, scale=1):
    """Render frames into a black contact sheet and return (width, height, RGB)."""
    frames = []
    for path in paths:
        frames.append(read_ppm(path))
    if not frames:
        raise ValueError("no input frames for --grid")

    if scale < 1:
        raise ValueError("--scale must be >= 1")
    cell_w = max(width for width, _, _ in frames)
    cell_h = max(height for _, height, _ in frames)
    if cols <= 0:
        cols = max(1, int(len(frames) ** 0.5 + 0.999))
    cols = min(cols, len(frames))
    rows = (len(frames) + cols - 1) // cols

    grid_w = cell_w * cols * scale
    grid_h = cell_h * rows * scale
    canvas = bytearray(grid_w * grid_h * 3)
    for index, (width, height, pixels) in enumerate(frames):
        col = index % cols
        row = index // cols
        _blit_scaled(canvas, grid_w, width, height, scale, pixels, col * cell_w * scale, row * cell_h * scale)
    return grid_w, grid_h, bytes(canvas)


def main():
    parser = argparse.ArgumentParser(
        description="Convert binary P6 PPM frames to PNG using only the standard library."
    )
    parser.add_argument("inputs", nargs="+", help="Input P6 PPM file(s)")
    parser.add_argument(
        "--out", help="Output PNG path (single input, default: .ppm -> .png)"
    )
    parser.add_argument("--grid", help="Write a contact sheet of all inputs to this PNG path")
    parser.add_argument(
        "--cols", type=int, default=0, help="Collage columns (default: near-square grid)"
    )
    parser.add_argument("--scale", type=int, default=1, help="Integer collage upscale (default: 1)")
    args = parser.parse_args()

    try:
        if args.grid:
            width, height, pixels = build_grid(args.inputs, args.cols, args.scale)
            write_png(args.grid, width, height, pixels)
            print(f"grid: {width}x{height} from {len(args.inputs)} frame(s) -> {args.grid}")
            return 0

        if args.out and len(args.inputs) != 1:
            parser.error("--out accepts exactly one input; use --grid for collages")
        for path in args.inputs:
            width, height, non_black_pct, mean_rgb, png_path = convert_file(path, args.out)
            print(f"width x height: {width} x {height}")
            print(f"non_black_pct: {non_black_pct:.2f}")
            print(f"mean R, G, B: {mean_rgb[0]:.2f}, {mean_rgb[1]:.2f}, {mean_rgb[2]:.2f}")
            print(f"png_path: {png_path}")
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
