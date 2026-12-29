"""Regression tests for syncing workspace sources into a product project copy."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.agent import products


def git(root, *args):
    return subprocess.run(["git", *args], cwd=root, check=True,
                          capture_output=True, text=True)


class ProductWorkspaceTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        git(self.root, "init", "-q")
        (self.root / ".gitignore").write_text(
            ".cache/\nsdkconfig\nmanaged_components/\nlayers/apps/\n")
        (self.root / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.16)\n")
        (self.root / "main").mkdir()
        (self.root / "main/demo.c").write_text("int main(void) { return 0; }\n")
        (self.root / "sdkconfig").write_text("CONFIG_DEMO=y\n")
        (self.root / "managed_components/root_component").mkdir(parents=True)
        (self.root / "managed_components/root_component/root.c").write_text("root\n")
        self.apps = self.root / "layers/apps"
        (self.apps / "demo_app/src").mkdir(parents=True)
        (self.apps / "demo_app/src/demo.c").write_text("int demo(void) { return 1; }\n")
        git(self.apps, "init", "-q")
        git(self.apps, "add", "demo_app/src/demo.c")
        git(self.root, "add", ".gitignore", "CMakeLists.txt", "main/demo.c")
        self.project = self.root / ".cache/agent/firmware/demo/project"
        self.repos = [self.root, self.apps]

    def sync(self):
        products.sync_project(self.root, self.project, self.repos)

    def test_sync_copies_sources_and_respects_ignored_and_project_state(self):
        self.sync()
        self.assertEqual((self.project / "main/demo.c").read_text(),
                         "int main(void) { return 0; }\n")
        self.assertEqual((self.project / "layers/apps/demo_app/src/demo.c").read_text(),
                         "int demo(void) { return 1; }\n")
        self.assertFalse((self.project / "sdkconfig").exists())
        self.assertFalse((self.project / "managed_components").exists())
        self.assertFalse((self.project / "layers/apps/managed_components").exists())

        # A project-local managed_components tree and unchanged mtimes survive resync.
        project_component = self.project / "managed_components/project_component"
        project_component.mkdir(parents=True)
        (project_component / "local.c").write_text("local\n")
        untouched = self.project / "layers/apps/demo_app/src/demo.c"
        stamp = untouched.stat().st_mtime_ns - 10_000_000_000
        os.utime(untouched, ns=(stamp, stamp))

        # Dirty edit and untracked source sync; unchanged file keeps its mtime.
        (self.root / "main/demo.c").write_text("int main(void) { return 2; }\n")
        (self.root / "main/extra.c").write_text("int extra(void) { return 3; }\n")
        self.sync()
        self.assertEqual(untouched.stat().st_mtime_ns, stamp)
        self.assertEqual((self.project / "main/demo.c").read_text(),
                         "int main(void) { return 2; }\n")
        self.assertEqual((self.project / "main/extra.c").read_text(),
                         "int extra(void) { return 3; }\n")
        self.assertTrue((project_component / "local.c").exists())

        # Edited contents update, deleted tracked and untracked files are removed.
        (self.root / "main/extra.c").write_text("int extra(void) { return 4; }\n")
        (self.root / "main/demo.c").unlink()
        self.sync()
        self.assertEqual((self.project / "main/extra.c").read_text(),
                         "int extra(void) { return 4; }\n")
        self.assertFalse((self.project / "main/demo.c").exists())

        (self.root / "main/extra.c").unlink()
        self.sync()
        self.assertFalse((self.project / "main/extra.c").exists())

        (self.apps / "demo_app/src/demo.c").unlink()
        self.sync()
        self.assertFalse((self.project / "layers/apps/demo_app/src/demo.c").exists())

    def test_mapped_font_component_follows_the_product_workspace(self):
        library = self.root / "libs/mtfont"
        (library / "ports/lvgl").mkdir(parents=True)
        git(library, "init", "-q")
        (library / "ports/lvgl/font.c").write_text("/* LVGL port */\n")
        git(library, "add", "ports/lvgl/font.c")
        self.repos.append(library)
        (self.root / "sdkconfig.mtfont.defaults").write_text("CONFIG_LV_USE_FREETYPE=n\n")
        self.sync()
        self.assertTrue((self.project / "libs/mtfont/ports/lvgl/font.c").is_file())
        self.assertTrue((self.project / "sdkconfig.mtfont.defaults").is_file())

    def test_board_defaults_reuses_matching_target_defaults(self):
        project = self.root / "workspace/project"
        project.mkdir(parents=True)
        defaults = project / "sdkconfig.defaults.esp32s3"
        defaults.write_text("CONFIG_BOARD_A=y\n")
        product = products.Product("demo", "board_a", "esp32s3",
                                   self.root / "boards/a", "CONFIG_BOARD_A",
                                   "default", ())
        self.assertEqual(products.board_defaults(project, product), [])
        self.assertFalse((project.parent / "board.defaults").exists())
        self.assertEqual(defaults.read_text(), "CONFIG_BOARD_A=y\n")

    def test_board_defaults_writes_overlay_for_alternate_board(self):
        project = self.root / "workspace/project"
        project.mkdir(parents=True)
        defaults = project / "sdkconfig.defaults.esp32s3"
        defaults.write_text("CONFIG_BOARD_A=y\n")
        product = products.Product("demo", "board_b", "esp32s3",
                                   self.root / "boards/b", "CONFIG_BOARD_B",
                                   "default", ())
        overlay = project.parent / "board.defaults"
        self.assertEqual(products.board_defaults(project, product), [str(overlay)])
        self.assertEqual(overlay.read_text(), "CONFIG_BOARD_B=y\n")
        self.assertEqual(defaults.read_text(), "CONFIG_BOARD_A=y\n")

    def test_config_digest_tracks_inputs_and_is_stable(self):
        project = self.root / "workspace/project"
        (project / "main").mkdir(parents=True)
        (project / "layers/app").mkdir(parents=True)
        (project / "main/Kconfig.projbuild").write_text('config DEMO\n\tbool "Demo"\n')
        kconfig = project / "layers/app/Kconfig"
        kconfig.write_text('config APP\n\tbool "App"\n')
        defaults = project / "sdkconfig.defaults.esp32s3"
        defaults.write_text("CONFIG_BOARD_A=y\n")
        product = products.Product("demo", "board_a", "esp32s3",
                                   self.root / "boards/a", "CONFIG_BOARD_A",
                                   "default", ())
        selected = products.board_defaults(project, product)
        baseline = products.config_digest(project, product, selected)
        self.assertEqual(products.config_digest(project, product, selected), baseline)

        other_board = products.Product("demo", "board_b", "esp32s3",
                                       self.root / "boards/b", "CONFIG_BOARD_A",
                                       "default", ())
        self.assertNotEqual(
            products.config_digest(project, other_board, selected), baseline)

        defaults.write_text("CONFIG_BOARD_A=y\nCONFIG_EXTRA=y\n")
        target_changed = products.config_digest(project, product, selected)
        self.assertNotEqual(target_changed, baseline)

        (project / "sdkconfig.mtfont.defaults").write_text("CONFIG_LV_USE_FREETYPE=n\n")
        font_changed = products.config_digest(project, product, selected)
        self.assertNotEqual(font_changed, target_changed)
        kconfig.write_text('config APP\n\tbool "App"\n\tdefault y\n')
        self.assertNotEqual(
            products.config_digest(project, product, selected), font_changed)


if __name__ == "__main__":
    unittest.main()
