#!/usr/bin/env python3
"""Rasterize one design-owned SVG into an RGBA PNG for the LVGLImage step.

SVG sources are the single editable truth for image assets: colors must be
baked into the file (no ``currentColor``). The build supplies the resolved
pixel box. Fit the artwork uniformly before downsampling the 4x canvas.
"""

import argparse
import importlib.util
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

import fitz
from PIL import Image

SUPERSCAN = 4


def rasterize(svg_path: str, png_path: str, width: int, height: int,
              mode: str = "contain", canvas_height: int = 0, top: int = 0,
              canvas_width: int = 0, left: int = 0, mirror: bool = False) -> int:
    canvas_width = canvas_width or width
    canvas_height = canvas_height or height
    if (width < 1 or height < 1 or top < 0 or top + height > canvas_height or
            left < 0 or left + width > canvas_width):
        raise ValueError("export region must fit inside a positive canvas")
    with open(svg_path, "r", encoding="utf-8") as handle:
        text = handle.read()
    if "currentColor" in text:
        print(
            f"{svg_path}: currentColor must be replaced with an explicit hex color",
            file=sys.stderr,
        )
        return 1
    target_w = canvas_width * SUPERSCAN
    target_h = canvas_height * SUPERSCAN
    with fitz.open("svg", text.encode("utf-8")) as document:
        page = document[0]
        rect = page.rect
        if rect.width <= 0 or rect.height <= 0:
            print(f"{svg_path}: empty viewBox", file=sys.stderr)
            return 1
        choose = max if mode == "cover" else min
        scale = choose(target_w / rect.width, target_h / rect.height)
        pixmap = page.get_pixmap(matrix=fitz.Matrix(scale, scale), alpha=True)
    image = Image.frombytes("RGBA", (pixmap.width, pixmap.height), pixmap.samples)
    # A crop outside the image adds transparent margins in contain mode.
    start = (image.width - target_w) // 2
    upper = (image.height - target_h) // 2
    image = image.crop((start, upper, start + target_w, upper + target_h))
    # Pixel art uses whole grid cells. Sampling their centers preserves the
    # authored palette and avoids blending adjacent sprites in the same atlas.
    crisp = ET.fromstring(text).get("shape-rendering") == "crispEdges"
    image = image.resize((canvas_width, canvas_height), Image.NEAREST if crisp else Image.LANCZOS)
    if height != canvas_height or width != canvas_width:
        image = image.crop((left, top, left + width, top + height))
    if mirror:
        image = image.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    image.save(png_path)
    return 0


def write_bin(converter: str, png_path: str, opaque: bool) -> None:
    """Pack an SVG export with the pinned LVGL converter in the same process."""
    spec = importlib.util.spec_from_file_location("LVGLImage", converter)
    lvgl = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(lvgl)
    # The direct RGB565 encoder premultiplies even full opacity by 255/256.
    # Keep the exact color plane used for alpha images and omit the redundant
    # A8 plane only for fully opaque backgrounds.
    image = lvgl.LVGLImage().from_png(png_path, lvgl.ColorFormat.RGB565A8)
    if opaque:
        end = image.stride * image.h
        if min(image.data[end:]) != 255:
            raise ValueError(f"{png_path}: RGB565 background contains transparent pixels")
        image.set_data(lvgl.ColorFormat.RGB565, image.w, image.h, image.data[:end], image.stride)
    image.to_bin(str(Path(png_path).with_suffix(".bin")))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--width", type=int, required=True)
    parser.add_argument("--height", type=int, required=True)
    parser.add_argument("--mode", choices=("contain", "cover"), default="contain")
    parser.add_argument("--canvas-height", type=int, default=0)
    parser.add_argument("--top", type=int, default=0)
    parser.add_argument("--canvas-width", type=int, default=0)
    parser.add_argument("--left", type=int, default=0)
    parser.add_argument("--mirror", action="store_true")
    parser.add_argument("--converter", help="LVGLImage.py path to also emit a sibling BIN")
    parser.add_argument("--format", choices=("RGB565A8", "RGB565"), default="RGB565A8")
    parser.add_argument("--output", required=True)
    parser.add_argument("source")
    args = parser.parse_args()
    if args.width < 1 or args.height < 1:
        print("width/height must be positive", file=sys.stderr)
        return 1
    result = rasterize(args.source, args.output, args.width, args.height,
                       args.mode, args.canvas_height, args.top,
                       args.canvas_width, args.left, args.mirror)
    if result == 0 and args.converter:
        write_bin(args.converter, args.output, args.format == "RGB565")
    return result


if __name__ == "__main__":
    sys.exit(main())
