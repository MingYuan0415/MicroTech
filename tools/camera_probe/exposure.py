#!/usr/bin/env python3
"""Measure exposure statistics of local PNG images (Pillow + stdlib only)."""

import argparse
import json
import math
import sys

from PIL import Image, ImageChops


def _validate_roi(roi, size):
    width, height = size
    x, y, w, h = roi
    if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > width or y + h > height:
        raise ValueError(f"ROI {tuple(roi)} outside image bounds {width}x{height}")


def _percentile(hist, total, pct):
    # Nearest-rank: smallest bin whose cumulative count reaches ceil(pct * N).
    target = max(1, math.ceil(pct * total / 100.0))
    cumulative = 0
    for value, count in enumerate(hist):
        cumulative += count
        if cumulative >= target:
            return value
    return 255


def measure(image, roi=None):
    """Return exposure metrics for a PIL image, optionally inside ROI (x, y, w, h)."""
    if roi is not None:
        _validate_roi(roi, image.size)
        region = image.crop((roi[0], roi[1], roi[0] + roi[2], roi[1] + roi[3]))
    else:
        region = image

    rgb = region.convert("RGB")
    r, g, b = rgb.split()
    total = rgb.width * rgb.height
    if total == 0:
        raise ValueError("Image or ROI has zero pixels")

    hists = [ch.histogram() for ch in (r, g, b)]
    mean_rgb = [round(sum(i * c for i, c in enumerate(h)) / total, 6) for h in hists]
    clip_rgb_pct = [round(h[255] * 100.0 / total, 6) for h in hists]

    # The smallest channel reaches 255 only at white, the largest reaches 0 only at black.
    whites = ImageChops.darker(ImageChops.darker(r, g), b).histogram()[255]
    blacks = ImageChops.lighter(ImageChops.lighter(r, g), b).histogram()[0]
    luma_hist = rgb.convert("L").histogram()
    return {
        "roi": list(roi) if roi is not None else None,
        "pixels": total,
        "mean_rgb": mean_rgb,
        "clip_rgb_pct": clip_rgb_pct,
        "white_pct": round(whites * 100 / total, 6),
        "black_pct": round(blacks * 100 / total, 6),
        "p05": _percentile(luma_hist, total, 5),
        "p50": _percentile(luma_hist, total, 50),
        "p95": _percentile(luma_hist, total, 95),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs="+", help="PNG paths to measure")
    parser.add_argument(
        "--roi", nargs=4, type=int, metavar=("X", "Y", "WIDTH", "HEIGHT"),
        help="Crop region strictly inside each image",
    )
    args = parser.parse_args(argv)

    try:
        for path in args.paths:
            with Image.open(path) as im:
                im.load()
                result = measure(im, roi=tuple(args.roi) if args.roi else None)
            result["path"] = path
            print(json.dumps(result))
    except (OSError, ValueError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
