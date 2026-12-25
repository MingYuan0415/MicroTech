import csv
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


SKILL = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SKILL))
import codesize


class SnapshotReportTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def snapshot(self, target):
        directory = self.root / target
        directory.mkdir()
        metadata = {"target": target, "app_elf": "demo.elf", "app_bin": "demo.bin"}
        (directory / "project_description.json").write_text(json.dumps(metadata))
        (directory / "demo.bin").write_bytes(bytes(1024))
        return directory

    def test_map_requires_metadata_for_the_named_artifact(self):
        directory = self.snapshot("esp32p4")
        for stem, target in (("demo", "esp32p4"), ("other", "unknown")):
            map_path = directory / f"{stem}.map"
            map_path.write_text("Linker script and memory map\n\n.flash.text  0x42000100  0x20\n"
                                " .text.main  0x42000100  0x20 libxtensa.a(main.o)\n")
            output = subprocess.check_output([sys.executable, str(SKILL / "codesize.py"),
                                              "analyze-current", "--map", str(map_path), "--format", "json"])
            report = json.loads(output)
            self.assertEqual(report["target"], target)
            self.assertEqual(report["architecture"], "riscv" if stem == "demo" else "unknown")

    def test_archive_target_and_tool_follow_snapshot(self):
        directory = self.snapshot("esp32p4")
        (directory / "libdemo.a").touch()
        argv = ["analyze-archives", "--build-dir", str(directory), "--format", "json"]
        with patch.object(codesize.shutil, "which", return_value="/tools/size") as which, \
                patch.object(codesize, "run_capture", return_value=subprocess.CompletedProcess([], 0)), \
                patch.object(codesize, "run_python", return_value=0) as parser:
            self.assertEqual(codesize.analyze_archives(codesize.build_parser().parse_args(argv)), 0)
        which.assert_called_once_with("riscv32-esp-elf-size")
        args = parser.call_args.args[1]
        self.assertEqual(args[args.index("--target") + 1], "esp32p4")

    def test_map_output_must_match_named_snapshot_target(self):
        for target, architecture in (("esp32s3", "xtensa"), ("esp32p4", "riscv")):
            map_path = self.snapshot(target) / "demo.map"
            for output_arch in ("xtensa", "riscv"):
                with self.subTest(target=target, output_arch=output_arch):
                    map_path.write_text(f"Linker script and memory map\n.flash.text  0x42000100  0x20\n"
                                        f"OUTPUT(demo.elf elf32-{output_arch}-le)\n")
                    result = subprocess.run([sys.executable, str(SKILL / "codesize.py"), "analyze-current",
                                             "--map", str(map_path), "--format", "json"], capture_output=True, text=True)
                    if output_arch == architecture:
                        self.assertEqual(result.returncode, 0, result.stderr)
                        self.assertEqual(json.loads(result.stdout)["architecture"], architecture)
                    else:
                        self.assertNotEqual(result.returncode, 0)
                        self.assertIn("snapshot mismatch", result.stderr)

    def test_missing_artifacts_and_empty_files_in_size_reports(self):
        before, after = self.snapshot("esp32s3"), self.snapshot("esp32p4")
        (before / "demo.elf").touch()
        (after / "demo.bin").write_bytes(b"")
        (after / "demo.map").touch()
        (after / "empty.zip").touch()
        pair = [before, after]
        compared = json.loads(codesize.package_report_json(pair))
        rows = {row["metric"]: row for row in csv.DictReader(codesize.package_report_csv(pair).splitlines())}
        for metric, left, right, delta in (("app_bin", 1024, 0, -1024), ("app_elf", 0, None, None),
                                           ("app_map", None, 0, None), ("resources", None, None, None),
                                           ("zip_total", None, 0, None)):
            self.assertEqual([v["sizes"][metric] for v in compared["versions"]], [left, right])
            self.assertEqual(compared["delta"][metric], delta)
            self.assertEqual([rows[metric][key] for key in ("before", "after", "delta")],
                             [str(value) if value is not None else "" for value in (left, right, delta)])
        self.assertIn("| app_map | unknown | 0 B | unknown |", codesize.package_report_markdown(pair))
        self.assertIn("| app_bin | 1.00 KB | 0 B | -1.00 KB |", codesize.package_report_markdown(pair))
        self.assertIn("| app_map | unknown |", codesize.package_report_markdown([before]))
        single = dict(csv.reader(codesize.package_report_csv([before]).splitlines()))
        self.assertEqual((single["app_map"], single["app_elf"]), ("", "0"))
        with patch.object(codesize, "collect_partition_stats", return_value=[{"image": "app_bin", "size": 4096}]):
            partition, = codesize.build_partition_report(after, compared["versions"][1]["sizes"])
        self.assertEqual((partition["free"], partition["image_size"], partition["used_pct"]), (4096, 0, 0.0))

    def test_missing_compiled_table_cannot_use_checkout_csv(self):
        directory = self.snapshot("esp32s3")
        (self.root / "sdkconfig").write_text('CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="live.csv"\n')
        (self.root / "live.csv").write_text("factory,app,factory,0x10000,4M,\n")
        self.assertEqual(codesize.collect_partition_stats(directory), [])
        self.assertIn("Unknown", codesize.package_report_markdown([directory]))

    def test_compiled_headroom_and_mixed_target_packages(self):
        decoder = Path(os.environ.get("IDF_PATH", "")) / "components/partition_table/gen_esp32part.py"
        if not decoder.is_file():
            self.skipTest("ESP-IDF partition decoder unavailable")
        directories = [self.snapshot("esp32s3"), self.snapshot("esp32p4")]
        for directory, size in zip(directories, (65536, 131072)):
            table_dir = directory / "partition_table"
            table_dir.mkdir()
            source = directory / "parts.csv"
            source.write_text(f"main_slot,app,factory,0x10000,{size},\nres,data,fat,,64K,\n")
            subprocess.run([sys.executable, str(decoder), "--quiet", str(source),
                            str(table_dir / "partition-table.bin")], check=True)
        (directories[1] / "demo.bin").unlink()
        report = json.loads(codesize.package_report_json(directories))
        self.assertEqual(report["target"], "mixed")
        before, after = report["versions"]
        self.assertEqual([before["target"], after["target"]], ["esp32s3", "esp32p4"])
        self.assertEqual(before["partitions"][0]["free"], 65536 - 1024)
        self.assertIsNone(before["partitions"][1]["free"])
        self.assertEqual(after["partitions"][0]["size"], 131072)
        self.assertIsNone(after["partitions"][0]["free"])
        (directories[1] / "demo.bin").write_bytes(bytes(131073))
        self.assertIn("-1 B", codesize.package_report_markdown(directories))

    def test_symbol_diff_qualifies_object_names_and_reports_psram(self):
        before = self.root / "before.json"
        after = self.root / "after.json"
        libraries = [{"key": "liba.a", "name": "liba.a", "size": 10, "internal_ram": 10}]
        before.write_text(json.dumps({
            "libraries": libraries,
            "symbols": [
                {"key": "sym:nav.o:state", "name": "state", "size": 24,
                 "internal_ram": 24, "object_file": "nav.o"},
            ],
        }))
        after.write_text(json.dumps({
            "libraries": libraries,
            "symbols": [
                {"key": "sym:nav.o:bss", "name": "bss.0", "size": 24,
                 "psram": 24, "internal_ram": 0, "object_file": "nav.o"},
                {"key": "sym:ui.o:bss", "name": "bss.0", "size": 12,
                 "psram": 12, "internal_ram": 0, "object_file": "ui.o"},
            ],
        }))

        def run(fmt):
            return subprocess.check_output(
                [sys.executable, str(SKILL / "scripts" / "compare_codesize.py"),
                 str(before), str(after), "--type", "json", "--symbol-diff", "--format", fmt],
                text=True, stderr=subprocess.PIPE,
            )

        markdown = run("markdown")
        report = json.loads(run("json"))

        self.assertIn("| RAM | PSRAM |", markdown)
        self.assertIn("| bss.0 (nav.o) | other | 24 B | 0 B | 0 B | 24 B |", markdown)
        self.assertIn("| bss.0 (ui.o) | other | 12 B | 0 B | 0 B | 12 B |", markdown)

        added = {item["key"]: item for item in report["added_symbols"]}
        self.assertEqual(set(added), {"sym:nav.o:bss", "sym:ui.o:bss"})
        for key, object_file, psram in (("sym:nav.o:bss", "nav.o", 24),
                                        ("sym:ui.o:bss", "ui.o", 12)):
            self.assertEqual(added[key]["name"], "bss.0")
            self.assertEqual(added[key]["object_file"], object_file)
            self.assertEqual(added[key]["psram"], psram)
            self.assertEqual(added[key]["internal_ram"], 0)
        removed = report["removed_symbols"]
        self.assertEqual(len(removed), 1)
        self.assertEqual(removed[0]["key"], "sym:nav.o:state")
        self.assertEqual(removed[0]["internal_ram"], 24)
