#!/usr/bin/env python3
"""Cross-check the board, product, App catalog and document contracts."""

from __future__ import annotations

import json
import math
import re
import unittest
from pathlib import Path

import yaml


ROOT = Path(__file__).resolve().parents[2]
APPS = ROOT / "layers" / "apps"
BSP = ROOT / "layers" / "bsp"
PRODUCTS = ROOT / "products"
DESIGN_TARGETS = ROOT / "doc" / "design" / "targets"


def _cmake_list(text: str, opener: str) -> list[str]:
    start = text.index(opener) + len(opener)
    body = text[start:]
    end = body.index(")")
    body = body[:end]
    return [token for token in re.findall(r"[A-Za-z0-9_./+:-]+", body)]


def _catalog_ids() -> list[str]:
    return _cmake_list(
        (APPS / "app_catalog.cmake").read_text(encoding="utf-8"),
        "set(MT_APP_CATALOG_IDS")


def _app_manifest(app_id: str) -> dict[str, object]:
    app_dir = "common" if app_id == "common" else f"{app_id}_app"
    path = APPS / app_dir / "app.cmake"
    text = path.read_text(encoding="utf-8")
    result: dict[str, object] = {"dir": app_dir, "path": path}
    for field in ("MT_APP_ID",):
        match = re.search(rf"set\({field}\s+([^\s)]+)\)", text)
        result[field] = match.group(1) if match else ""
    match = re.search(r'set\(MT_APP_RESET_HOOK\s+"?([^"\s)]*)"?\)', text)
    result["MT_APP_RESET_HOOK"] = match.group(1) if match else ""
    for field in ("MT_APP_SOURCES", "MT_APP_INCLUDE_DIRS",
                  "MT_APP_PRIVATE_REQUIRES", "MT_APP_CAPABILITIES"):
        result[field] = _cmake_list(text, f"set({field}")
    result["MT_APP_REQUIRED"] = "set(MT_APP_REQUIRED TRUE)" in text
    result["MT_APP_HIDDEN"] = "set(MT_APP_HIDDEN TRUE)" in text
    result["MT_APP_RESOURCE_MANIFEST"] = (
        "resource_manifest.cmake" in text)
    return result


def _cmake_bool(text: str, field: str) -> bool:
    match = re.search(rf"set\({field}\s+(ON|OFF|TRUE|FALSE)\)", text)
    return bool(match and match.group(1) in {"ON", "TRUE"})


def _product(path: Path) -> dict[str, object]:
    text = path.read_text(encoding="utf-8")
    result: dict[str, object] = {"path": path}
    for field in ("MT_PRODUCT_ID", "MT_PRODUCT_BOARD",
                  "MT_PRODUCT_DESIGN_TARGET"):
        match = re.search(rf'set\({field}\s+"([^"]+)"\)', text)
        result[field] = match.group(1) if match else ""
    for field in ("MT_PRODUCT_SERVICE_CAPABILITIES", "MT_PRODUCT_APPS",
                  "MT_PRODUCT_REQUIRED_APPS"):
        result[field] = _cmake_list(text, f"set({field}")
    for field in ("MT_PRODUCT_RADIO_ENABLED", "MT_PRODUCT_RADIO_OPTIONAL"):
        result[field] = _cmake_bool(text, field)
    return result


def _boards() -> dict[str, dict[str, object]]:
    boards: dict[str, dict[str, object]] = {}
    for path in sorted(BSP.glob("*/*/board.cmake")):
        text = path.read_text(encoding="utf-8")
        board_id = re.search(r'set\(MT_BOARD_ID\s+"([^"]+)"\)', text).group(1)
        boards[board_id] = {
            "path": path,
            "target": re.search(r'set\(MT_BOARD_TARGET\s+"([^"]+)"\)',
                                text).group(1),
            "name": re.search(r'set\(MT_BOARD_NAME\s+"([^"]+)"\)',
                              text).group(1),
            "device_panel": re.search(
                r'set\(MT_BOARD_DEVICE_PANEL\s+"([^"]+)"\)', text).group(1),
            "device_platform": re.search(
                r'set\(MT_BOARD_DEVICE_PLATFORM\s+"([^"]+)"\)', text).group(1),
            "system_pm_supported": _cmake_bool(
                text, "MT_BOARD_SYSTEM_PM_SUPPORTED"),
            "hosted_radio": _cmake_bool(text, "MT_BOARD_HOSTED_RADIO"),
            "radio_supported": _cmake_bool(
                text, "MT_BOARD_RADIO_SUPPORTED"),
            "default_product": re.search(
                r'set\(MT_BOARD_DEFAULT_PRODUCT\s+"([^"]+)"\)', text).group(1),
            "documents": re.search(
                r'set\(MT_BOARD_DOCUMENTS\s+"([^"]+)"\)', text).group(1),
            "capabilities": _cmake_list(text,
                                        "set(MT_BOARD_HAL_CAPABILITIES"),
        }
    return boards


class ProductCatalogTest(unittest.TestCase):
    def setUp(self) -> None:
        self.catalog = _catalog_ids()
        self.boards = _boards()
        self.products = {
            product["MT_PRODUCT_ID"]: product
            for product in (_product(path) for path in
                            sorted(PRODUCTS.glob("*/product.cmake")))
        }

    def test_every_app_directory_is_catalogued_and_complete(self) -> None:
        on_disk = sorted(
            [path.name for path in APPS.glob("*_app") if path.is_dir()] +
            ["common"])
        catalog_dirs = sorted(
            "common" if app_id == "common" else f"{app_id}_app"
            for app_id in self.catalog)
        self.assertEqual(on_disk, catalog_dirs)
        for app_id in self.catalog:
            with self.subTest(app=app_id):
                manifest = _app_manifest(app_id)
                self.assertEqual(manifest["MT_APP_ID"], app_id)
                self.assertTrue(manifest["MT_APP_SOURCES"])
                for source in manifest["MT_APP_SOURCES"]:
                    self.assertTrue(
                        (APPS / manifest["dir"] / source).is_file(),
                        f"{app_id}: missing {source}")
                for include_dir in manifest["MT_APP_INCLUDE_DIRS"]:
                    self.assertTrue(
                        (APPS / manifest["dir"] / include_dir).is_dir(),
                        f"{app_id}: missing include {include_dir}")
                if manifest["MT_APP_RESOURCE_MANIFEST"]:
                    self.assertTrue(
                        (APPS / manifest["dir"] /
                         "resource_manifest.cmake").is_file())

    def test_products_reference_known_apps_boards_and_targets(self) -> None:
        for product_id, product in self.products.items():
            with self.subTest(product=product_id):
                self.assertEqual(product["path"].parent.name, product_id)
                self.assertIn(product["MT_PRODUCT_BOARD"], self.boards)
                self.assertTrue((DESIGN_TARGETS /
                                 f"{product['MT_PRODUCT_DESIGN_TARGET']}.json")
                                .is_file())
                apps = product["MT_PRODUCT_APPS"]
                self.assertEqual(len(apps), len(set(apps)))
                for app_id in apps:
                    self.assertIn(app_id, self.catalog)
                for required in product["MT_PRODUCT_REQUIRED_APPS"]:
                    self.assertIn(required, apps)
                for app_id in apps:
                    manifest = _app_manifest(app_id)
                    if app_id != "common" and manifest["MT_APP_REQUIRED"]:
                        self.assertIn(app_id,
                                      product["MT_PRODUCT_REQUIRED_APPS"])

    def test_board_defaults_and_document_registries_exist(self) -> None:
        for board_id, board in self.boards.items():
            with self.subTest(board=board_id):
                self.assertIn(board["default_product"], self.products)
                self.assertEqual(
                    self.products[board["default_product"]]["MT_PRODUCT_BOARD"],
                    board_id)
                documents = board["path"].parent / board["documents"]
                self.assertTrue(documents.is_file(), documents)
                data = yaml.safe_load(documents.read_text(encoding="utf-8"))
                self.assertEqual(data["schema_version"], 1)
                self.assertEqual(data["board"], board_id)
                self.assertTrue(data["documents"])
                for entry in data["documents"]:
                    for field in ("id", "title", "revision", "url",
                                  "retrieved", "sha256", "redistribution",
                                  "scope"):
                        self.assertIn(field, entry)
                    self.assertTrue(entry["url"].startswith("https://"))
                    self.assertIn(entry["redistribution"],
                                  {"link-only", "redistributable"})
                    self.assertTrue(entry["scope"])
                    if entry["sha256"] != "N/A":
                        self.assertRegex(entry["sha256"], r"^[0-9a-f]{64}$")

    def test_minimal_product_is_the_required_core(self) -> None:
        minimal = self.products["minimal"]
        self.assertEqual(set(minimal["MT_PRODUCT_APPS"]),
                         {"common", "home", "menu", "settings"})
        self.assertTrue(minimal["MT_PRODUCT_REQUIRED_APPS"])

    def test_compass_product_selection_and_manifest(self) -> None:
        selecting = {pid for pid, product in self.products.items()
                     if "compass" in product["MT_PRODUCT_APPS"]}
        self.assertIn("mosaico_reference", selecting)
        self.assertTrue(selecting.isdisjoint({"minimal", "s3_reference", "p4_reference"}))
        manifest = _app_manifest("compass")
        self.assertFalse(manifest["MT_APP_REQUIRED"])
        self.assertFalse(manifest["MT_APP_HIDDEN"])
        self.assertEqual(set(manifest["MT_APP_CAPABILITIES"]),
                         {"imu", "magnetometer"})
        self.assertEqual(manifest["MT_APP_RESET_HOOK"],
                         "compass_app_persistence_reset")
        self.assertTrue(manifest["MT_APP_RESOURCE_MANIFEST"])

    def test_product_and_app_ids_have_no_duplicates(self) -> None:
        self.assertEqual(len(self.catalog), len(set(self.catalog)))
        product_files = sorted(PRODUCTS.glob("*/product.cmake"))
        parsed = [_product(path) for path in product_files]
        ids = [product["MT_PRODUCT_ID"] for product in parsed]
        self.assertEqual(len(ids), len(set(ids)))
        self.assertTrue(all(ids))
        self.products = {product["MT_PRODUCT_ID"]: product
                         for product in parsed}

    def test_p4_draw_strip_fits_spi_queue(self) -> None:
        kconfig = ROOT / "layers/app_manager/app_core/Kconfig"
        blocks = kconfig.read_text(encoding="utf-8").split("\nconfig ")
        height = next(block for block in blocks if block.startswith(
            "APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT\n"))
        rows = int(re.search(r"default (\d+) if IDF_TARGET_ESP32P4\b", height).group(1))
        self._assert_draw_strip_fits_spi_queue("p4_reference", rows)

    def test_mosaico_draw_strip_fits_spi_queue(self) -> None:
        defaults = (ROOT / "sdkconfig.defaults.esp32s31").read_text(
            encoding="utf-8")
        rows = int(re.search(
            r"^CONFIG_APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT=(\d+)$",
            defaults, re.MULTILINE).group(1))
        self._assert_draw_strip_fits_spi_queue("mosaico_reference", rows,
                                               transfer_bits=18)

    def _assert_draw_strip_fits_spi_queue(self, product_id: str, rows: int,
                                          transfer_bits: int | None = None) -> None:
        board = self.boards[self.products[product_id]["MT_PRODUCT_BOARD"]]
        profile = board["path"].parent / "board_display_profile.h"
        panel = dict(re.findall(r"#define BOARD_LCD_(\w+)\s+\((\d+)U?\)",
                                profile.read_text(encoding="utf-8")))
        # A board with TE prepares a whole invalidation in a full-height
        # buffer. The configured strip size is used only on the non-TE path.
        if int(panel["TE_SYNC"]):
            rows = int(panel["VER_RES"])
        row_bytes = int(panel["HOR_RES"]) * int(panel["BITS_PER_PIXEL"]) // 8
        lines = int(panel["SPI_MAX_TRANSFER_LINES"])
        self.assertLessEqual(lines, int(panel["DMA_MAX_FULL_LINES"]))
        # ESP-IDF 6.1 rounds the SPI bus limit up to whole DMA descriptors.
        descriptor_bytes = 4092
        descriptors = (lines * row_bytes + descriptor_bytes - 1) // descriptor_bytes
        transfer_bytes = descriptors * descriptor_bytes
        if transfer_bits is not None:
            self.assertLess(transfer_bytes * 8, 1 << transfer_bits)
        queue_bytes = transfer_bytes * int(panel["SPI_TRANS_QUEUE_DEPTH"])
        self.assertLessEqual(rows * row_bytes, queue_bytes)
        self.assertEqual(int(panel["VER_RES"]) % rows, 0)

    def test_mosaico_camera_modes(self) -> None:
        defaults = (ROOT / "sdkconfig.defaults.esp32s31").read_text(
            encoding="utf-8").splitlines()
        for mode in ("SC101IOT_DVP_YUV422_1280X720_25FPS",
                     "SC101IOT_DVP_YUV422_640X480_15FPS",
                     "OV3640_DVP_YUV422_UYVY_640X480_30FPS"):
            with self.subTest(mode=mode):
                self.assertIn(f"CONFIG_CAMERA_{mode}=y", defaults)

    def test_design_targets_match_board_display_profiles(self) -> None:
        for product_id, product in self.products.items():
            with self.subTest(product=product_id):
                board = self.boards[product["MT_PRODUCT_BOARD"]]
                target = json.loads((DESIGN_TARGETS /
                                     f"{product['MT_PRODUCT_DESIGN_TARGET']}.json")
                                    .read_text(encoding="utf-8"))
                profile = (board["path"].parent / "board_display_profile.h")
                text = profile.read_text(encoding="utf-8")
                width = int(re.search(
                    r"#define BOARD_LCD_HOR_RES\s+\((\d+)U\)", text).group(1))
                height = int(re.search(
                    r"#define BOARD_LCD_VER_RES\s+\((\d+)U\)", text).group(1))
                self.assertEqual((target["display"]["width"],
                                  target["display"]["height"]),
                                 (width, height))
                radius = re.search(
                    r"#define BOARD_LCD_CORNER_RADIUS_UM\s+\((\d+)U\)", text)
                if radius:
                    active = int(re.search(
                        r"#define BOARD_LCD_ACTIVE_WIDTH_UM\s+\((\d+)U\)", text).group(1))
                    tolerance = int(re.search(
                        r"#define BOARD_LCD_CORNER_TOLERANCE_UM\s+\((\d+)U\)", text).group(1))
                    outline = target["display"]["outline"]
                    self.assertEqual(outline["corner_radius_px"],
                                     round(int(radius.group(1)) * width / active))
                    clearance_mm = (int(radius.group(1)) + tolerance) * (1 - 1 / math.sqrt(2))
                    self.assertEqual(outline["safe_inset_px"],
                                     math.ceil(clearance_mm * width / active - 1e-9))


if __name__ == "__main__":
    unittest.main()
