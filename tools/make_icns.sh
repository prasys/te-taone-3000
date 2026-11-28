#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 <input.png> <output.icns>" >&2
    exit 2
fi

IN="$1"
OUT="$2"

if [[ ! -f "$IN" ]]; then
    echo "make_icns.sh: input not found: $IN" >&2
    exit 1
fi

for tool in sips iconutil; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "make_icns.sh: required macOS tool not found: $tool" >&2
        exit 1
    fi
done

TMPDIR="$(mktemp -d)"
trap 'rm -rf "$TMPDIR"' EXIT

ICONSET="$TMPDIR/AppIcon.iconset"
mkdir -p "$ICONSET"
mkdir -p "$(dirname "$OUT")"

SRC_PNG="$TMPDIR/source.png"
cp "$IN" "$SRC_PNG"

# Apply a continuous macOS squircle alpha mask only if the input corners are opaque,
# while preserving existing transparency if the artwork already has a transparent margin.
if command -v swift >/dev/null 2>&1; then
    swift - "$SRC_PNG" "$TMPDIR/masked.png" <<'SWIFT' 2>/dev/null && mv "$TMPDIR/masked.png" "$SRC_PNG" || true
import AppKit
import CoreGraphics
import Foundation

let args = CommandLine.arguments
guard args.count == 3,
      let srcImg = NSImage(contentsOfFile: args[1]),
      var rect = Optional(NSRect(x: 0, y: 0, width: 1024, height: 1024)),
      let cgSrc = srcImg.cgImage(forProposedRect: &rect, context: nil, hints: nil) else {
    exit(1)
}

let w = 1024, h = 1024
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let info = CGImageAlphaInfo.premultipliedLast.rawValue
guard let ctx = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                          space: cs, bitmapInfo: info),
      let data = ctx.data else {
    exit(1)
}
ctx.draw(cgSrc, in: CGRect(x: 0, y: 0, width: w, height: h))
let ptr = data.assumingMemoryBound(to: UInt8.self)
let tlAlpha = ptr[3]
if tlAlpha < 245 {
    // Already masked with transparent corners; keep original alpha.
    exit(1)
}

// Re-draw into clean canvas clipped to Apple HIG 824x824 continuous squircle (inset 100px, corner radius ~185px).
guard let out = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                          space: cs, bitmapInfo: info) else {
    exit(1)
}
let iconRect = CGRect(x: 100, y: 100, width: 824, height: 824)
let path = CGPath(roundedRect: iconRect, cornerWidth: 185, cornerHeight: 185, transform: nil)
out.saveGState()
out.setShadow(offset: CGSize(width: 0, height: -12), blur: 24,
              color: CGColor(red: 0, green: 0, blue: 0, alpha: 0.34))
out.setFillColor(CGColor(red: 0, green: 0, blue: 0, alpha: 1))
out.addPath(path)
out.fillPath()
out.restoreGState()

out.saveGState()
out.addPath(path)
out.clip()
out.draw(cgSrc, in: iconRect)
out.setStrokeColor(CGColor(red: 1, green: 1, blue: 1, alpha: 0.16))
out.setLineWidth(4)
out.addPath(path)
out.strokePath()
out.restoreGState()

guard let masked = out.makeImage() else { exit(1) }
let rep = NSBitmapImageRep(cgImage: masked)
guard let pngData = rep.representation(using: .png, properties: [:]) else { exit(1) }
try pngData.write(to: URL(fileURLWithPath: args[2]))
SWIFT
fi

make_entry() {
    local px="$1"
    local name="$2"
    sips -s format png -z "$px" "$px" "$SRC_PNG" --out "$ICONSET/$name" >/dev/null
}

make_entry 16 "icon_16x16.png"
make_entry 32 "icon_16x16@2x.png"
make_entry 32 "icon_32x32.png"
make_entry 64 "icon_32x32@2x.png"
make_entry 128 "icon_128x128.png"
make_entry 256 "icon_128x128@2x.png"
make_entry 256 "icon_256x256.png"
make_entry 512 "icon_256x256@2x.png"
make_entry 512 "icon_512x512.png"
make_entry 1024 "icon_512x512@2x.png"

iconutil -c icns "$ICONSET" -o "$OUT"
echo "[icns] built $OUT"
