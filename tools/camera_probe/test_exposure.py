"""Deterministic synthetic tests for exposure.py."""

import contextlib
import io
import json
import os
import tempfile
import unittest

from PIL import Image

from exposure import main, measure


class MeasureTests(unittest.TestCase):
    def test_rgb_metrics_and_clipping(self):
        # 4 pixels: pure white, pure black, red, mid-gray.
        im = Image.new("RGB", (2, 2))
        im.putdata([(255, 255, 255), (0, 0, 0), (255, 0, 0), (128, 128, 128)])
        m = measure(im)
        self.assertEqual(m["white_pct"], 25.0)
        self.assertEqual(m["black_pct"], 25.0)
        self.assertEqual(m["clip_rgb_pct"], [50.0, 25.0, 25.0])
        self.assertAlmostEqual(m["mean_rgb"][0], 159.5)
        self.assertAlmostEqual(m["mean_rgb"][1], 95.75)

    def test_grayscale_luma_and_percentiles(self):
        # 100 grayscale pixels valued 0..99: nearest-rank p05=4, p50=49, p95=94.
        im = Image.new("L", (10, 10))
        im.putdata(list(range(100)))
        m = measure(im)
        self.assertEqual((m["p05"], m["p50"], m["p95"]), (4, 49, 94))
        self.assertEqual(m["mean_rgb"], [49.5, 49.5, 49.5])
        self.assertEqual(m["white_pct"], 0.0)
        self.assertEqual(m["black_pct"], 1.0)

    def test_roi_selection_and_bounds(self):
        im = Image.new("RGB", (4, 4), (10, 20, 30))
        # Single pure-white pixel at (2, 1).
        im.putpixel((2, 1), (255, 255, 255))
        m = measure(im, roi=(2, 1, 1, 1))
        self.assertEqual(m["white_pct"], 100.0)
        self.assertEqual(m["mean_rgb"], [255.0, 255.0, 255.0])
        for bad in [(-1, 0, 1, 1), (0, 0, 0, 1), (3, 3, 2, 1), (0, 4, 1, 1)]:
            with self.assertRaises(ValueError):
                measure(im, roi=bad)

    def test_cli_json_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = []
            for name, color in [("a.png", 0), ("b.png", 255)]:
                p = os.path.join(tmp, name)
                Image.new("L", (4, 4), color).save(p)
                paths.append(p)
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                self.assertEqual(main(paths + ["--roi", "0", "0", "2", "2"]), 0)
            records = [json.loads(line) for line in output.getvalue().splitlines()]
            self.assertEqual([r["path"] for r in records], paths)
            self.assertEqual([r["white_pct"] for r in records], [0, 100])
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(main([paths[0], "--roi", "3", "0", "2", "2"]), 1)


if __name__ == "__main__":
    unittest.main()
