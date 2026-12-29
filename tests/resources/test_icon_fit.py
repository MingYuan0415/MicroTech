"""Validate that app icons survive the draw windows used by consumers.

LVGL draws a plain `lv_image` at its natural size inside the object box and
clips the overflow, so a record exported larger than the object a consumer
creates is silently cropped. Launcher tile and task switcher draw the primary
72 design export in their own unscaled windows, grouped rows draw the 42 design
variant inside APP_UI_ROW_ICON_WINDOW, and the shortcut picker draws the 52
design variant in its 52 px window. Artwork scales by the panel fit ratio and
rounds half up; consumer windows stay unscaled.

The window sizes are read from the consumers' own constants, not restated here.
"""

from pathlib import Path
import re
import importlib.util
import tempfile
import unittest

from PIL import Image

from image_plan import product_plan

PROJECT_ROOT = Path(__file__).resolve().parents[2]
APPS_DIR = PROJECT_ROOT / "layers" / "apps"
APP_CORE_SRC = PROJECT_ROOT / "layers" / "app_manager" / "app_core" / "src"
SPEC = importlib.util.spec_from_file_location(
    "svg2png", PROJECT_ROOT / "tools" / "asset_pipeline" / "svg2png.py"
)
svg2png = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(svg2png)

PRODUCTS = ("s3_reference", "p4_reference")
ALPHA_FLOOR = 40
INK_FLOOR = 40
CLEARANCE = 1


def _define_px(text: str, name: str) -> int:
    match = re.search(rf"#define {name}\s+(\d+)", text)
    assert match, f"app_ui no longer defines {name}"
    return int(match.group(1))


def _launcher_tile_image_px() -> int:
    text = (APPS_DIR / "common" / "src" / "app_ui.c").read_text(encoding="utf-8")
    image = _define_px(text, "APP_UI_APP_ICON_ARTWORK")
    window = _define_px(text, "APP_UI_TILE_WINDOW_HEIGHT")
    return min(image, window)


def _switcher_icon_px() -> int:
    text = (APP_CORE_SRC / "app_manager_task_switcher.c").read_text(encoding="utf-8")
    return _define_px(text, "TS_ICON_SIZE")


def _app_ui_source() -> str:
    return (APPS_DIR / "common" / "src" / "app_ui.c").read_text(encoding="utf-8")


def _grouped_row_design_px() -> int:
    return _define_px(_app_ui_source(), "APP_UI_ROW_ICON_DISPLAY")


def _grouped_row_px() -> int:
    return _define_px(_app_ui_source(), "APP_UI_ROW_ICON_WINDOW")


def _shortcut_picker_px() -> int:
    text = (APPS_DIR / "home_app" / "src" / "home_shortcuts_page.c").read_text(
        encoding="utf-8")
    match = re.search(r"app_ui_image\(row, choice->app->icon_id, LV_SYMBOL_IMAGE, (\d+)\)", text)
    assert match, "shortcut picker no longer sizes its image"
    return int(match.group(1))


def _rasterize(path: Path, width: int, height: int) -> Image.Image:
    """Rasterize one SVG exactly the way the build pipeline does."""
    if "currentColor" in path.read_text(encoding="utf-8"):
        raise AssertionError(f"{path} must bake explicit colors")
    with tempfile.TemporaryDirectory() as tmp:
        out = str(Path(tmp) / "icon.png")
        rc = svg2png.rasterize(str(path), out, width, height)
        if rc != 0:
            raise AssertionError(f"rasterize failed for {path}: {rc}")
        with Image.open(out) as image:
            return image.convert("RGBA")


def _ink_bbox(image: Image.Image):
    pixels = image.convert("RGBA").load()
    width, height = image.size
    xs = []
    ys = []
    for y in range(height):
        for x in range(width):
            r, g, b, a = pixels[x, y]
            if a > ALPHA_FLOOR and (r + g + b) / 3 * (a / 255) > INK_FLOOR:
                xs.append(x)
                ys.append(y)
    if not xs:
        return None
    return min(xs), max(xs), min(ys), max(ys)


def _assert_ink_clears(test: unittest.TestCase, label: str,
                       bbox, art_px: int, window: int) -> None:
    test.assertIsNotNone(bbox, f"{label} renders nothing")
    low = (art_px - window) // 2 + CLEARANCE
    high = art_px - 1 - (art_px - window) // 2 - CLEARANCE
    test.assertGreaterEqual(bbox[0], low, f"{label} clipped left in {window}")
    test.assertLessEqual(bbox[1], high, f"{label} clipped right in {window}")
    test.assertGreaterEqual(bbox[2], low, f"{label} clipped top in {window}")
    test.assertLessEqual(bbox[3], high, f"{label} clipped bottom in {window}")


class IconFitTest(unittest.TestCase):
    def test_mosaico_compass_icon(self) -> None:
        self._check_icon_windows("mosaico_reference", ["APP_IMAGE_COMPASS_ICON"])

    def test_icon_ink_fits_every_draw_window(self) -> None:
        for product in PRODUCTS:
            _, records = product_plan(product)
            icons = [item.semantic for item in records if item.semantic.endswith("_ICON") or
                     item.semantic == "APP_IMAGE_WEATHER_APP"]
            self.assertGreater(len(icons), 10)
            self._check_icon_windows(product, icons)

    def _check_icon_windows(self, product: str, icons: list[str]) -> None:
        row_design = _grouped_row_design_px()
        picker = _shortcut_picker_px()
        windows = {
            0: (_launcher_tile_image_px(), _switcher_icon_px()),
            row_design: (_grouped_row_px(),),
            picker: (picker,),
        }
        panel, records = product_plan(product)
        exports = {item.semantic: item for item in records}
        for semantic in icons:
            for design, sizes in windows.items():
                with self.subTest(icon=semantic, panel=panel, design=design):
                    key = (f"APP_MANAGER_IMAGE_VARIANT({semantic}, {design}U)"
                           if design else semantic)
                    item = exports[key]
                    self.assertEqual(item.source, exports[semantic].source)
                    self.assertEqual(item.width, item.height)
                    bbox = _ink_bbox(_rasterize(item.source, *item.size))
                    for window in sizes:
                        _assert_ink_clears(self, key, bbox, item.width, window)


if __name__ == "__main__":
    unittest.main()
