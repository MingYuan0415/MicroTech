#!/usr/bin/env python3
"""Guard that Apps are registered through the catalog and product manifests.

Adding an App is one catalog entry plus its `app.cmake`; firmware, simulator
and cross-layer tests consume the product expansion instead of maintaining
their own source lists.
"""

from __future__ import annotations

import re
import unittest
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parents[2]
APPS_DIR = PROJECT_ROOT / "layers" / "apps"
CATALOG = APPS_DIR / "app_catalog.cmake"


def _catalog_ids() -> list[str]:
    text = CATALOG.read_text(encoding="utf-8")
    start = text.index("set(MT_APP_CATALOG_IDS") + len("set(MT_APP_CATALOG_IDS")
    body = text[start:text.index(")", start)]
    return re.findall(r"[A-Za-z0-9_]+", body)


def _app_sources() -> dict[str, set[str]]:
    sources: dict[str, set[str]] = {}
    for app_id in _catalog_ids():
        app_dir = "common" if app_id == "common" else f"{app_id}_app"
        text = (APPS_DIR / app_dir / "app.cmake").read_text(encoding="utf-8")
        start = text.index("set(MT_APP_SOURCES") + len("set(MT_APP_SOURCES")
        body = text[start:text.index(")", start)]
        sources[app_id] = set(re.findall(r"[A-Za-z0-9_./+-]+\.c", body))
    return sources


class AppRegistrationTest(unittest.TestCase):
    def test_every_app_source_is_catalogued(self) -> None:
        catalog_sources: set[str] = set()
        for app_id, sources in _app_sources().items():
            app_dir = "common" if app_id == "common" else f"{app_id}_app"
            for source in sources:
                catalog_sources.add(f"{app_dir}/{source}")
        on_disk = {
            str(path.relative_to(APPS_DIR))
            for path in sorted(APPS_DIR.glob("*/src/*.c"))
        }
        self.assertTrue(on_disk)
        self.assertEqual(sorted(on_disk - catalog_sources), [],
                         "sources missing from an app.cmake")
        self.assertEqual(sorted(catalog_sources - on_disk), [],
                         "app.cmake lists a missing source")


if __name__ == "__main__":
    unittest.main()
