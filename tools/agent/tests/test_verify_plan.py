import io
import subprocess
import sys
import unittest
from pathlib import Path
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))

from tools.agent import verify


def plan(*args):
    result = subprocess.run(
        [sys.executable, str(ROOT / "tools/agent/mt.py"), "verify", "--plan", *args],
        cwd=ROOT,
        capture_output=True,
        text=True,
    )
    result.check_returncode()
    return result.stdout


class VerifyPlanTest(unittest.TestCase):
    def test_shared_font_runtime_covers_all_products(self):
        out = plan("--paths", "libs/mtfont/ports/lvgl/font.c")
        for name in ("mosaico_reference", "s3_reference", "p4_reference", "minimal"):
            self.assertIn(f"build idf --product {name}", out)
        self.assertIn("mt.py build sim", out)
        self.assertIn("offline_boot", out)
        self.assertIn("ui --product p4_reference --no-build", out)

    def test_camera_app_targets_mosaico_and_p4(self):
        out = plan("--paths", "layers/apps/camera_app")
        for product in ("mosaico_reference", "p4_reference"):
            self.assertIn(f"test integration --product {product}", out)
            self.assertIn(f"build idf --product {product}", out)
            self.assertIn(f"ui --product {product} --no-build --pages camera/preview", out)
        self.assertIn("sim --product mosaico_reference --no-build --scenario camera_module", out)
        self.assertIn("--scenario camera_preview", out)
        self.assertNotIn("s3_reference", out)
        self.assertNotIn("minimal", out)

    def test_app_ui_covers_reference_products_and_minimal(self):
        out = plan("--paths", "layers/apps/common/src/app_ui.c")
        self.assertIn("build idf --product mosaico_reference", out)
        self.assertIn("build idf --product s3_reference", out)
        self.assertIn("build idf --product p4_reference", out)
        self.assertIn("build idf --product minimal", out)
        self.assertIn("offline_boot", out)
        self.assertNotIn("ui --product minimal", out)

    def test_quick_host_integration_tests_all_products(self):
        out = plan("--quick", "--paths", "tests/integration/host/host_freertos.c")
        self.assertIn("test integration --product minimal", out)
        self.assertIn("test integration --product mosaico_reference", out)
        self.assertIn("test integration --product s3_reference", out)
        self.assertIn("test integration --product p4_reference", out)
        self.assertNotIn("build idf", out)
        self.assertNotIn("build sim", out)

    def test_minimal_product_config_targets_minimal_only(self):
        out = plan("--paths", "products/minimal/product.cmake")
        self.assertIn("test integration --product minimal", out)
        self.assertIn("build idf --product minimal", out)
        self.assertIn("offline_boot", out)
        self.assertNotIn("ui --product", out)
        self.assertNotIn("s3_reference", out)
        self.assertNotIn("p4_reference", out)
        self.assertNotIn("mosaico_reference", out)

    def test_accept_agent_workflow_doc(self):
        out = plan("--accept", "--paths", "doc/agent-workflow.md")
        self.assertIn("build sim", out)
        self.assertIn("fmt --check", out)
        self.assertIn("py docs", out)
        self.assertNotIn("build idf", out)

    def test_sdkconfig_esp32p4_targets_p4_reference_only(self):
        out = plan("--paths", "sdkconfig.defaults.esp32p4")
        self.assertIn("build idf --product p4_reference", out)
        self.assertNotIn("build idf --product mosaico_reference", out)
        self.assertNotIn("build idf --product s3_reference", out)
        self.assertNotIn("build idf --product minimal", out)

    def test_sdkconfig_esp32s31_targets_mosaico_reference_only(self):
        out = plan("--paths", "sdkconfig.defaults.esp32s31")
        self.assertIn("build idf --product mosaico_reference", out)
        self.assertNotIn("--product s3_reference", out)
        self.assertNotIn("--product p4_reference", out)
        self.assertNotIn("--product minimal", out)

    def test_idf_linker_fragment_is_a_firmware_input(self):
        out = plan("--paths", "main/linker.lf")
        self.assertIn("build idf --product mosaico_reference", out)

    def test_mosaico_board_display_targets_mosaico_reference_only(self):
        out = plan("--paths", "layers/bsp/espressif/esp-mosaico/board_display.c")
        self.assertIn("build idf --product mosaico_reference", out)
        self.assertNotIn("--product s3_reference", out)
        self.assertNotIn("--product p4_reference", out)
        self.assertNotIn("--product minimal", out)

    def test_p4_reference_camera_preview_scenario(self):
        out = plan("--paths", "sim/ci/scenarios/p4_reference/camera_preview.json")
        self.assertIn("build sim --product p4_reference", out)
        self.assertNotIn("build idf", out)
        self.assertIn("--scenario camera_preview", out)
        self.assertNotIn("s3_reference", out)
        self.assertNotIn("minimal", out)

    def test_schedule_appends_parallel_jobs_to_sim(self):
        ui = ["ui", "--pages", "camera/preview"]
        sim = ["sim", "--scenario", "a", "--scenario", "b", "--scenario", "c"]
        self.assertEqual(verify.schedule([[ui, sim]], 8), [[ui, sim + ["--jobs", "3"]]])

    def test_verify_shares_budget_and_reuses_gate_builds(self):
        out = plan("--accept", "--jobs", "8", "--paths",
                   "sim/tools/review_pages.py", "sim/tools/run_scenarios.py")
        self.assertRegex(out, r"mt\.py build sim(?: --jobs [1-8])?\n")
        for name in ("mosaico_reference", "s3_reference", "p4_reference"):
            self.assertNotIn(f"mt.py build sim --product {name}", out)
            self.assertIn(f"3  mt.py sim --product {name} --no-build", out)
            self.assertIn(f"4  mt.py ui --product {name} --no-build", out)
        self.assertIn("offline_boot", out)

    def test_four_drivers_share_eight_slots(self):
        drivers = [[action, "--product", name] for name in ("a", "b")
                   for action in ("ui", "sim")]
        self.assertEqual(verify.schedule([drivers], 8),
                         [[cmd + ["--jobs", "2"] for cmd in drivers]])

    def test_failed_build_stops_runtime_batch(self):
        log = io.StringIO()
        with patch.object(verify, "_execute", return_value=(2, "failed build", 0.1)) as run:
            rc, lines = verify.run(ROOT, [[["build", "sim"]], [["ui", "--no-build"]]], 2, log)
        run.assert_called_once()
        self.assertEqual(rc, 2)
        self.assertIn("failed build", lines)
        self.assertIn("[FAIL] mt.py build sim", log.getvalue())


if __name__ == "__main__":
    unittest.main()
