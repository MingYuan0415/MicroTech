"""Exercise staging and resize-only rebuilds with a persistent Make build."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from PIL import Image

ROOT = Path(__file__).resolve().parents[2]


class ImageStagingTest(unittest.TestCase):
    def test_panel_reconfigure_updates_fit_and_drops_removed_variant(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            (src / "icon.svg").write_text(
                '<svg xmlns="http://www.w3.org/2000/svg" width="72" height="72">'
                '<rect width="72" height="72" fill="#ff0000"/></svg>',
                encoding="utf-8",
            )
            (src / "legacy.ttf").write_bytes(b"legacy-font-payload")
            (src / "CMakeLists.txt").write_text(
                """cmake_minimum_required(VERSION 3.22)
project(image_staging NONE)
include("@ROOT@/cmake/mt_app_resources.cmake")
set(MT_APP_RESOURCE_ENABLE_FS OFF)
set(MT_APP_RESOURCE_PYTHON "@PYTHON@")
set(MT_APP_RESOURCE_RASTERIZER "@ROOT@/tools/asset_pipeline/svg2png.py")
set(MT_APP_RESOURCE_STAGE_DIR "${CMAKE_BINARY_DIR}/stage")
set(MT_APP_RESOURCE_TMP_ROOT "${CMAKE_BINARY_DIR}/tmp")
set(MT_APP_RESOURCE_RECORDS
    "${CMAKE_SOURCE_DIR}/icon.svg|icon.png|SEM_ICON|72|72|SVG|FIT${VARIANT}"
    "${CMAKE_SOURCE_DIR}/icon.svg|fixed.png|SEM_FIXED|40|24|SVG"
    "${CMAKE_SOURCE_DIR}/legacy.ttf|legacy.ttf|SEM_FONT|0|0|FONT")
mt_stage_app_resources()
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/entries.txt"
     CONTENT "${MT_APP_RESOURCE_IMAGE_ENTRIES}")
add_custom_target(stage_all ALL DEPENDS ${MT_APP_RESOURCE_STAGED_FILES})
"""
                .replace("@ROOT@", str(ROOT))
                .replace("@PYTHON@", sys.executable),
                encoding="utf-8",
            )
            build = src / "build"
            stage = build / "stage"

            def build_panel(width, height, variant):
                subprocess.run(
                    ["cmake", "-G", "Unix Makefiles", "-S", str(src), "-B", str(build),
                     f"-DMT_PRODUCT_PANEL_WIDTH={width}",
                     f"-DMT_PRODUCT_PANEL_HEIGHT={height}",
                     f"-DVARIANT={variant}"],
                    check=True, stdout=subprocess.DEVNULL,
                )
                subprocess.run(["cmake", "--build", str(build)],
                               check=True, stdout=subprocess.DEVNULL)

            build_panel(368, 448, "|42")
            with Image.open(stage / "icon.png") as icon:
                self.assertEqual(icon.size, (72, 72))
            self.assertTrue((stage / "icon_s42.png").is_file())
            self.assertIn("{ SEM_ICON, 1U, 72U, 72U, false },", (build / "entries.txt").read_text())

            # Check the height-limited branch without changing any records.
            build_panel(368, 224, "|42")
            with Image.open(stage / "icon.png") as icon:
                self.assertEqual(icon.size, (36, 36))
            with Image.open(stage / "icon_s42.png") as icon:
                self.assertEqual(icon.size, (21, 21))

            build_panel(320, 480, "")
            with Image.open(stage / "icon.png") as icon:
                self.assertEqual(icon.size, (63, 63))
            entries = (build / "entries.txt").read_text(encoding="utf-8")
            self.assertIn("{ SEM_ICON, 1U, 63U, 63U, false },", entries)
            self.assertIn("{ SEM_FIXED, 0U, 40U, 24U, false },", entries)
            self.assertFalse((stage / "icon_s42.png").exists())
            with Image.open(stage / "fixed.png") as fixed:
                self.assertEqual(fixed.size, (40, 24))
            self.assertEqual((stage / "legacy.ttf").read_bytes(), b"legacy-font-payload")


if __name__ == "__main__":
    unittest.main()
