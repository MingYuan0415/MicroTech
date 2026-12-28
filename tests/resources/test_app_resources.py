"""Validate app-owned resource layout and the SVG-first image sources."""

from pathlib import Path
import re
import unittest
import xml.etree.ElementTree as ET

from image_plan import product_plan


PROJECT_ROOT = Path(__file__).resolve().parents[2]
APPS_DIR = PROJECT_ROOT / "layers" / "apps"
APP_THEME_DIR = PROJECT_ROOT / "layers" / "app_manager" / "app_theme"
APP_CATALOG = APPS_DIR / "app_catalog.cmake"
THEME_HEADER = APP_THEME_DIR / "include" / "app_theme_colors.h"


def _app_dir_names():
    """App directories, derived from the explicit App catalog."""
    text = APP_CATALOG.read_text(encoding="utf-8")
    start = text.index("set(MT_APP_CATALOG_IDS") + len("set(MT_APP_CATALOG_IDS")
    body = text[start:text.index(")", start)]
    ids = re.findall(r"[A-Za-z0-9_]+", body)
    dirs = {"common" if app_id == "common" else f"{app_id}_app"
            for app_id in ids}
    dirs.discard("common")
    return sorted(dirs)


APP_DIRS = _app_dir_names()


COMMON_GLYPHS = (
    "ui_refresh",
    "ui_close",
    "ui_check",
    "ui_trash",
    "ui_loop",
    "ui_volume",
    "ui_bluetooth",
    "ui_wifi",
    "ui_brightness",
    "ui_power",
    "ui_standby",
    "ui_chevron_right",
    "ui_folder",
    "ui_file",
    "ui_clock",
    "ui_plus",
    "ui_more",
    "ui_pin",
    "ui_back",
    "ui_forward",
    "ui_play",
    "ui_pause",
    "ui_stop",
    "ui_record",
    "ui_lap",
    "ui_edit",
    "ui_select",
    "ui_chevron_left",
    "ui_up",
    "ui_eye_open",
    "ui_eye_close",
    "ui_home",
    "ui_mute",
)


def _assert_final_colored_svg(path: Path) -> None:
    text = path.read_text(encoding="utf-8")
    assert "currentColor" not in text, f"{path} must bake explicit colors"
    root = ET.fromstring(text[text.index("<svg"):])
    assert root.get("viewBox"), f"{path} needs a viewBox"


def _theme_palette() -> set[str]:
    values = re.findall(r"0x([0-9A-Fa-f]{6})",
                        THEME_HEADER.read_text(encoding="utf-8"))
    return {f"#{value.lower()}" for value in values}


class AppResourceTest(unittest.TestCase):
    def test_flybirds_scene_geometry(self) -> None:
        app = APPS_DIR / "flybirds_app"
        rules = (app / "src" / "flybirds_game.h").read_text()
        sizes = {name: int(value) for name, value in re.findall(
            r"#define FLYBIRDS_(BIRD_WIDTH|BIRD_HEIGHT|DEFAULT_FIELD_WIDTH)\s+(\d+)", rules)}
        bird = (sizes["BIRD_WIDTH"], sizes["BIRD_HEIGHT"])
        manifest = (app / "resource_manifest.cmake").read_text()
        for name, (width, height) in {
            "glide": bird, "lift": bird, "moon": (72, 72),
            "ridge": (sizes["DEFAULT_FIELD_WIDTH"], 40),
        }.items():
            with self.subTest(name=name):
                drawing = ET.parse(app / "assets" / f"{name}.svg").getroot()
                self.assertEqual(drawing.get("viewBox"), f"0 0 {width} {height}")
                if name == "ridge":
                    self.assertIn(
                        "assets/ridge.svg|flybirds__ridge.png|APP_IMAGE_FLYBIRDS_RIDGE|",
                        manifest)
                    self.assertIn(
                        "assets/ridge.svg|flybirds__ridge_right.png|"
                        "APP_IMAGE_FLYBIRDS_RIDGE_RIGHT|", manifest)
                    self.assertEqual(manifest.count("assets/ridge.svg|"), 2)
                else:
                    self.assertIn(f"assets/{name}.svg|flybirds__{name}.png|"
                                  f"APP_IMAGE_FLYBIRDS_{name.upper()}|{width}|{height}|SVG", manifest)

    def test_home_scene_resources(self) -> None:
        app = APPS_DIR / "home_app"
        header = (app / "src" / "home_school.h").read_text()
        fish = dict(re.findall(
            r"#define HOME_(FISH_COUNT|FISH_WIDTH|FISH_HEIGHT)\s+(\d+)", header))
        _, exports = product_plan("s3_reference")
        cases = {
            "tank": (92, 112),
            "fish": (int(fish["FISH_COUNT"]) * int(fish["FISH_WIDTH"]),
                     int(fish["FISH_HEIGHT"])),
            "lighthouse": (368, 448),
        }
        for name, (width, height) in cases.items():
            with self.subTest(name=name):
                self.assertTrue(any(item.source == app / "assets" / f"{name}.svg" and
                                    item.name.startswith(f"home__{name}") for item in exports))
                root = ET.parse(app / "assets" / f"{name}.svg").getroot()
                self.assertEqual(root.get("viewBox"), f"0 0 {width} {height}")

    def test_app_icons_are_svg_sources(self) -> None:
        """Every App declares exactly one SVG app icon."""
        self.assertGreater(len(APP_DIRS), 5)
        for app in APP_DIRS:
            with self.subTest(app=app):
                manifest = APPS_DIR / app / "resource_manifest.cmake"
                self.assertTrue(manifest.is_file(), manifest)
                records = re.findall(
                    r'"([^|"]+)\|([^|"]+)\|([A-Z0-9_]+)\|(\d+)\|(\d+)\|SVG\|LAUNCHER(?:\|[0-9,]+)?"',
                    manifest.read_text(encoding="utf-8"))
                icons = [source.replace("${CMAKE_CURRENT_LIST_DIR}/", "")
                         for source, _output, semantic, _w, _h in records
                         if semantic.endswith("_ICON") or
                         semantic == "APP_IMAGE_WEATHER_APP"]
                self.assertEqual(len(icons), 1, f"{app} icon records: {icons}")
                icon = manifest.parent / icons[0]
                self.assertTrue(icon.is_file(), icon)
                _assert_final_colored_svg(icon)

    def test_common_glyph_set_is_complete(self) -> None:
        assets = APPS_DIR / "common" / "assets"
        actual = sorted(path.name for path in assets.glob("ui_*.svg"))
        self.assertEqual(
            sorted(f"{glyph}.svg" for glyph in COMMON_GLYPHS), actual
        )
        for name in actual:
            _assert_final_colored_svg(assets / name)
        identifiers = (APPS_DIR / "common" / "include" / "app_image_ids.h").read_text()
        manifest = (APPS_DIR / "common" / "resource_manifest.cmake").read_text()
        defined = {
            parts[1]
            for parts in (line.split() for line in identifiers.splitlines())
            if len(parts) >= 2 and parts[0] == "#define"
        }
        for glyph in COMMON_GLYPHS:
            token = "APP_IMAGE_UI_" + glyph[len("ui_"):].upper()
            self.assertIn(token, defined)
            size = 44 if glyph in {"ui_play", "ui_pause", "ui_stop", "ui_record"} else 28
            self.assertIn(f"{glyph}.svg|{glyph}.png|{token}|{size}|{size}|SVG", manifest)

    def test_final_svg_colors_and_system_palette(self) -> None:
        """Shared system SVGs bake palette colors; every SVG has final colors."""
        palette = _theme_palette()
        theme_svgs = sorted((APP_THEME_DIR / "assets").glob("*.svg"))
        shared_svgs = sorted(
            (APPS_DIR / "common" / "assets").glob("*.svg")) + theme_svgs
        svgs = sorted(APPS_DIR.rglob("*.svg")) + theme_svgs
        self.assertGreaterEqual(len(svgs), 60)
        for path in svgs:
            _assert_final_colored_svg(path)
        for path in shared_svgs:
            text = path.read_text(encoding="utf-8")
            for color in re.findall(r"#[0-9A-Fa-f]{6}", text):
                self.assertIn(color.lower(), palette,
                              f"{path}: {color} is not a theme token")

    def test_manifests_are_explicit_and_have_records(self) -> None:
        manifests = [
            APPS_DIR / "resource_manifest.cmake",
            PROJECT_ROOT / "layers" / "app_manager" / "app_theme" / "resource_manifest.cmake",
        ]
        for manifest in manifests:
            self.assertTrue(manifest.is_file())
            self.assertNotIn("GLOB", manifest.read_text())
        records = 0
        record_manifests = sorted(
            APPS_DIR.glob("*/resource_manifest.cmake")
        ) + [
            PROJECT_ROOT
            / "layers"
            / "app_manager"
            / "app_theme"
            / "resource_manifest.cmake"
        ]
        for record_manifest in record_manifests:
            text = record_manifest.read_text()
            self.assertNotIn("GLOB", text)
            for record in re.findall(r'"([^"]+\|SVG(?:\|[^"]+)?)"', text):
                fields = record.split("|")
                self.assertIn(len(fields), (7, 8), record)
                self.assertIn(fields[6], {"LAUNCHER", "FIT", "WIDTH", "COVER", "FIXED", "SLICE"})
                records += 1
        self.assertGreater(records, 40)


if __name__ == "__main__":
    unittest.main()
