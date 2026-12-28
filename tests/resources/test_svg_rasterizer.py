"""Check native SVG exports, aspect ratios and background strip seams."""

import importlib.util
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from PIL import Image

PROJECT_ROOT = Path(__file__).resolve().parents[2]
CONVERTER = PROJECT_ROOT / "managed_components/lvgl__lvgl/scripts/LVGLImage.py"
SPEC = importlib.util.spec_from_file_location(
    "svg2png", PROJECT_ROOT / "tools" / "asset_pipeline" / "svg2png.py"
)
svg2png = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(svg2png)


class RasterizeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def render(self, svg, name="out", **kwargs):
        svg_path = self.dir / (name + ".svg")
        png_path = self.dir / (name + ".png")
        svg_path.write_text(svg, encoding="utf-8")
        params = dict(width=20, height=20)
        params.update(kwargs)
        self.assertEqual(svg2png.rasterize(str(svg_path), str(png_path), **params), 0)
        with Image.open(png_path) as image:
            return image.convert("RGBA")

    def test_contain_non_square_output_has_centered_transparent_margins(self):
        svg = (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 20 20">'
            '<rect width="20" height="20" fill="#ff0000"/></svg>'
        )
        image = self.render(svg, width=40, height=20)
        self.assertEqual(image.size, (40, 20))
        alpha = image.getchannel("A")
        # Exclude the three pixels on each side of the Lanczos transition.
        self.assertEqual(alpha.crop((0, 0, 7, 20)).getextrema(), (0, 0))
        self.assertEqual(alpha.crop((33, 0, 40, 20)).getextrema(), (0, 0))
        self.assertEqual(alpha.point(lambda a: 255 if a >= 128 else 0).getbbox(),
                         (10, 0, 30, 20))
        self.assertEqual(image.getpixel((20, 10)), (255, 0, 0, 255))

    def test_cover_crops_center_without_distortion(self):
        svg = (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 20">'
            '<rect width="40" height="20" fill="#ff0000"/>'
            '<rect x="15" y="5" width="10" height="10" fill="#0000ff"/></svg>'
        )
        image = self.render(svg, width=20, height=20, mode="cover")
        self.assertEqual(image.getpixel((0, 0)), (255, 0, 0, 255))
        self.assertEqual(image.getpixel((19, 19)), (255, 0, 0, 255))
        blue = [
            (x, y)
            for y in range(20)
            for x in range(20)
            if image.getpixel((x, y))[2] > 200 and image.getpixel((x, y))[0] < 50
        ]
        xs = [p[0] for p in blue]
        ys = [p[1] for p in blue]
        box_w = max(xs) - min(xs) + 1
        box_h = max(ys) - min(ys) + 1
        self.assertEqual(box_w, box_h)
        self.assertAlmostEqual(box_w, 10, delta=1)
        self.assertAlmostEqual((min(xs) + max(xs)) / 2, 9.5, delta=1)

    def test_strips_reassemble_full_image(self):
        base = '<rect width="40" height="40" fill="#00ff00"/>'
        overlay = '<circle cx="17" cy="13" r="9" fill="#0000ff"/>'
        heights = [17, 17, 6]
        for crisp in (False, True):
            attr = ' shape-rendering="crispEdges"' if crisp else ""
            svg = f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 40"{attr}>{base}{overlay}</svg>'
            full = self.render(svg, name=f"full-{crisp}", width=24, height=40, mode="cover")
            chunks = []
            top = 0
            for index, strip_h in enumerate(heights):
                strip = self.render(
                    svg,
                    name=f"strip-{crisp}-{index}",
                    width=24,
                    height=strip_h,
                    mode="cover",
                    canvas_height=40,
                    top=top,
                )
                self.assertEqual(strip.size, (24, strip_h))
                chunks.append(strip.tobytes())
                top += strip_h
            self.assertEqual(b"".join(chunks), full.tobytes())

    def test_mirror_only_the_selected_native_atlas_region(self):
        svg = (PROJECT_ROOT / "layers/apps/home_app/assets/fish.svg").read_text()
        atlas = self.render(svg, width=352, height=72)
        for left, width in ((88, 20), (108, 68)):
            native = self.render(svg, width=width, height=72, canvas_width=352, left=left)
            flipped = self.render(svg, width=width, height=72, canvas_width=352, left=left,
                                  mirror=True)
            self.assertEqual(native.tobytes(), atlas.crop((left, 0, left + width, 72)).tobytes())
            self.assertEqual(flipped.tobytes(),
                             native.transpose(Image.Transpose.FLIP_LEFT_RIGHT).tobytes())

    def test_crisp_edges_preserves_authored_palette(self):
        svg = (
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 8 8" '
            'shape-rendering="crispEdges">'
            '<rect width="4" height="8" fill="#ff0000"/>'
            '<rect x="4" width="4" height="8" fill="#0000ff"/></svg>'
        )
        image = self.render(svg, width=32, height=32)
        palette = {(255, 0, 0, 255), (0, 0, 255, 255)}
        self.assertEqual({color for count, color in image.getcolors()}, palette)
        self.assertEqual(image.getpixel((8, 16)), (255, 0, 0, 255))
        self.assertEqual(image.getpixel((24, 16)), (0, 0, 255, 255))

    @unittest.skipUnless(CONVERTER.is_file(), "requires the firmware LVGL converter")
    def test_opaque_export_removes_only_alpha_and_preserves_quantization(self):
        # Each color lies exactly on a 565 quantization boundary. A spurious
        # premultiply by 255/256 changes the visible color by one step.
        svg = self.dir / "background.svg"
        svg.write_text(
            '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 4 3">'
            '<rect width="4" height="3" fill="#204060"/></svg>', encoding="utf-8"
        )
        pixels = struct.pack("<H", (4 << 11) | (16 << 5) | 12) * 12
        for fmt, code, alpha in (("RGB565", 0x12, b""), ("RGB565A8", 0x14, b"\xff" * 12)):
            with self.subTest(format=fmt):
                output = self.dir / f"{fmt}.png"
                subprocess.run([
                    sys.executable, "-B", SPEC.origin, "--converter", str(CONVERTER),
                    "--format", fmt, "--width", "4", "--height", "3",
                    "--output", str(output), str(svg),
                ], check=True)
                data = output.with_suffix(".bin").read_bytes()
                self.assertEqual(data[1], code)
                self.assertEqual(struct.unpack_from("<HHH", data, 4), (4, 3, 8))
                self.assertEqual(data[12:], pixels + alpha)


if __name__ == "__main__":
    unittest.main()
