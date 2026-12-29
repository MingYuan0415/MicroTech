"""Check that the mapped font profile agrees with the firmware mirror."""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


CHECK = Path(__file__).resolve().parents[2] / "sim/ci/check_lv_conf.py"
FREETYPE = ("#define CONFIG_LV_USE_FREETYPE 1\n"
            "#define CONFIG_LV_FREETYPE_USE_LVGL_PORT 1\n")


class FontProfileTest(unittest.TestCase):
    def test_font_selection_and_device_must_agree(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            device = root / "config/sdkconfig.h"
            device.parent.mkdir()
            mirror = root / "mirror.h"
            for device_macros, mirror_macros, ok in (
                ("", "", True),
                (FREETYPE, FREETYPE, False),
                (FREETYPE, "", False),
                ("", FREETYPE, False),
                (FREETYPE.splitlines()[1] + "\n", "", False),
            ):
                with self.subTest(device=device_macros, mirror=mirror_macros):
                    device.write_text(device_macros, encoding="utf-8")
                    mirror.write_text(mirror_macros, encoding="utf-8")
                    result = subprocess.run(
                        [sys.executable, CHECK, "--device", device, "--mirror", mirror],
                        capture_output=True, text=True, check=False,
                    )
                    self.assertEqual(result.returncode, 0 if ok else 1, result.stderr)
                    if not ok:
                        self.assertIn("FREETYPE", result.stderr)
