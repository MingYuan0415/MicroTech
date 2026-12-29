"""Device command construction and safety-gate tests."""

from __future__ import annotations

import argparse
import io
import json
import sys
import tempfile
import time
import unittest
from contextlib import ExitStack, redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))

import mt  # noqa: E402


class DeviceCommandTest(unittest.TestCase):
    def test_logs_parser_supports_snapshot_and_follow(self):
        parser = mt.build_parser()
        snapshot = parser.parse_args(['device', 'logs', '--snapshot'])
        follow = parser.parse_args(['device', 'logs', '--follow'])
        self.assertFalse(snapshot.follow)
        self.assertTrue(follow.follow)

    def test_monitor_timeout_status_is_normalized(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'monitor.log'
            log.write_text(
                "--- ERROR: Expect pattern 'boot id=' timed out after 3.0s\n",
                encoding='utf-8',
            )
            self.assertEqual(mt._normalize_monitor_rc(110, log), 124)
            self.assertEqual(mt._normalize_monitor_rc(110, Path(tmp) /
                                                       'missing.log'), 110)

    def test_boot_banner_is_parsed(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'monitor.log'
            log.write_text(
                "I (123) main: boot id=0123456789abcdef reason=POWERON "
                "version=1.2.3 elf=79116cba6e55ecf2 partition=factory\n",
                encoding='utf-8',
            )
            banner = mt._boot_banner(log)
        self.assertEqual(banner['id'], '0123456789abcdef')
        self.assertEqual(banner['reason'], 'POWERON')
        self.assertEqual(banner['version'], '1.2.3')
        self.assertEqual(banner['elf'], '79116cba6e55ecf2')
        self.assertEqual(banner['partition'], 'factory')

    def test_monitor_command_echo_does_not_satisfy_expect(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'monitor.log'
            log.write_text(
                "--- Command: 'expect --timeout 1 boot id='\n"
                "I (123) main: ready\n",
                encoding='utf-8',
            )
            lines = mt._device_monitor_lines(0, log, 'boot id=')
        self.assertTrue(lines[0].startswith('[FAIL]'))

    def test_monitor_connection_error_is_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'monitor.log'
            log.write_text(
                "Could not configure port: (25, 'Inappropriate ioctl for device')\n"
                "--- ERROR: Connection to /dev/null failed. Available ports:\n",
                encoding='utf-8',
            )
            self.assertEqual(mt._normalize_monitor_rc(0, log), 1)
            lines = mt._device_monitor_lines(0, log, None)
        self.assertTrue(lines[0].startswith('[FAIL]'))

    def test_app_connection_error_is_not_monitor_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / 'monitor.log'
            log.write_text(
                "2026-11-15 15:00:00 I (1) wifi: Connection to example.com failed\n",
                encoding='utf-8',
            )
            self.assertEqual(mt._normalize_monitor_rc(0, log), 0)
            lines = mt._device_monitor_lines(0, log, None)
        self.assertTrue(lines[0].startswith('[PASS]'))

    def test_monitor_expect_failure_returns_nonzero(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            elf = root / 'microtech.elf'
            elf.write_bytes(b'elf')
            log = root / 'monitor.log'
            log.write_text(
                "--- Command: 'expect --timeout 1 boot id='\n"
                "2026-11-15 15:00:00 I (1) main: ready\n",
                encoding='utf-8',
            )
            args = argparse.Namespace(port='/dev/null', expect='boot id=',
                                      timeout=1, reset=False)
            with mock.patch.object(mt, '_device_port', return_value='/dev/null'), \
                    mock.patch.object(mt, '_device_build_meta',
                                      return_value={'app_elf': str(elf),
                                                    'target': 'esp32s3'}), \
                    mock.patch.object(mt, '_new_log', return_value=log), \
                    mock.patch.object(mt, '_run_with_input',
                                      return_value=(0, 0.0, 0)), \
                    redirect_stdout(io.StringIO()):
                rc = mt._cmd_device_monitor(args)
        self.assertEqual(rc, 1)

    def test_probe_requires_mac_chip_and_matching_target(self):
        good = {'target': 'esp32s3',
                'probe': {'mac': 'aa:bb:cc:dd:ee:ff',
                          'chip': 'ESP32-S3'}}
        self.assertTrue(mt._device_probe_ok(good))
        self.assertFalse(mt._device_probe_ok(
            {'target': 'esp32s3', 'probe': {'error': 'MAC probe failed'}}))
        self.assertFalse(mt._device_probe_ok(
            {'target': 'esp32p4',
             'probe': {'mac': 'aa:bb:cc:dd:ee:ff', 'chip': 'ESP32-S3'}}))

    def test_monitor_command_keeps_no_reset_by_default(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "microtech.elf"
            elf.write_bytes(b"elf")
            command = mt._device_monitor_command("/dev/ttyACM0", False, elf)
        self.assertIn("--no-reset", command)
        self.assertIn("--decode-panic", command)
        self.assertIn(str(elf), command)

    def test_monitor_command_adds_reset_only_when_requested(self):
        with tempfile.TemporaryDirectory() as tmp:
            elf = Path(tmp) / "microtech.elf"
            elf.write_bytes(b"elf")
            command = mt._device_monitor_command("/dev/ttyACM0", True, elf)
        self.assertNotIn("--no-reset", command)

    def test_flash_refuses_without_explicit_yes(self):
        args = argparse.Namespace(yes=False, port="/dev/ttyACM0", monitor=False,
                                  timeout=10)
        output = io.StringIO()
        with redirect_stdout(output):
            rc = mt._cmd_device_flash(args)
        self.assertEqual(rc, 2)
        self.assertIn("requires --yes", output.getvalue())

    def test_partition_info_reads_coredump_row(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            config = root / "build/config"
            config.mkdir(parents=True)
            (config / "sdkconfig.h").write_text(
                '#define CONFIG_PARTITION_TABLE_CUSTOM_FILENAME '
                '"partitions_test.csv"\n', encoding="utf-8")
            (root / "partitions_test.csv").write_text(
                "nvs,data,nvs,0x9000,24K,\n"
                "coredump,data,coredump,0xff0000,64K,\n",
                encoding="utf-8")
            with mock.patch.object(mt, "ROOT", root):
                info = mt._device_partition_info()
        self.assertEqual(info.get("offset"), "0xff0000")
        self.assertEqual(info.get("size"), "64K")

    def test_crash_uses_resolved_build_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            elf = root / "app.elf"
            elf.write_bytes(b"elf")
            log = root / "crash.log"
            meta = {"build_dir": str(root / "alt-build"),
                    "app_elf": str(elf)}
            with mock.patch.object(mt, "_device_build_meta", return_value=meta), \
                    mock.patch.object(mt, "_device_coredump_enabled",
                                      return_value=True), \
                    mock.patch.object(mt, "_device_port", return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_run", return_value=(0, 0.1, 0)) as run, \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(io.StringIO()):
                rc = mt._cmd_device_crash(argparse.Namespace(
                    port="/dev/null", save_core=None, timeout=10))
        self.assertEqual(rc, 0)
        self.assertEqual(
            run.call_args.args[0],
            ["idf.py", "-B", str(root / "alt-build"),
             "coredump-info", "-p", "/dev/null"],
        )


class DoctorTest(unittest.TestCase):
    def test_doctor_json_contract(self):
        checks = [mt._doctor_check("demo", "pass", "ok")]
        with tempfile.TemporaryDirectory() as tmp, \
                mock.patch.object(mt, "_doctor_checks", return_value=checks), \
                mock.patch.object(mt, "_append_stats"), \
                mock.patch.object(mt, "STATS_PATH", Path(tmp) / "stats.jsonl"):
            output = io.StringIO()
            with redirect_stdout(output):
                rc = mt._cmd_doctor(argparse.Namespace(json=True))
        self.assertEqual(rc, 0)
        self.assertIn('"ok": true', output.getvalue())

    def test_doctor_required_failure_returns_one(self):
        checks = [mt._doctor_check("demo", "fail", "missing")]
        with mock.patch.object(mt, "_doctor_checks", return_value=checks), \
                mock.patch.object(mt, "_append_stats"):
            with redirect_stdout(io.StringIO()):
                rc = mt._cmd_doctor(argparse.Namespace(json=True))
        self.assertEqual(rc, 1)

    def test_doctor_failure_records_failure_metadata(self):
        checks = [mt._doctor_check("demo", "fail", "missing")]
        with tempfile.TemporaryDirectory() as tmp:
            stats = Path(tmp) / "stats.jsonl"
            with mock.patch.object(mt, "_doctor_checks", return_value=checks), \
                    mock.patch.object(mt, "STATS_PATH", stats):
                with redirect_stdout(io.StringIO()):
                    rc = mt._cmd_doctor(argparse.Namespace(json=True))
            records = [
                json.loads(line)
                for line in stats.read_text(encoding="utf-8").splitlines()
                if line.strip()
            ]
        self.assertEqual(rc, 1)
        self.assertEqual(records[-1]["failure_label"], "doctor: demo: missing")
        self.assertIsNotNone(records[-1]["failure_signature"])
        self.assertEqual(records[-1]["repeat_count"], 1)


class DeviceFailureRegressionTest(unittest.TestCase):
    def test_monitor_expect_strips_timestamp_before_matching(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            log.write_text(
                "2026-11-15 15:00:00 boot id=0123456789abcdef reason=USB\n",
                encoding="utf-8",
            )
            lines = mt._device_monitor_lines(0, log, r"^boot id=")
        self.assertTrue(lines[0].startswith("[PASS]"))

    def test_monitor_expect_matches_message_body(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            log.write_text(
                "I (1182) main: boot id=0123456789abcdef reason=USB\n",
                encoding="utf-8",
            )
            lines = mt._device_monitor_lines(0, log, r"^boot id=")
        self.assertTrue(lines[0].startswith("[PASS]"))

    def test_logs_without_serial_output_is_not_a_pass(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            log.write_text("# command: monitor\n# cwd: /repo\n\n",
                           encoding="utf-8")
            lines = mt._device_monitor_lines(0, log, None, require_output=True)
        self.assertTrue(lines[0].startswith("[FAIL]"))

    def test_logs_rejects_nonpositive_seconds(self):
        for seconds in (0, -1):
            with self.subTest(seconds=seconds):
                with self.assertRaises(mt.UsageError):
                    mt._cmd_device_logs(argparse.Namespace(
                        port="/dev/null", follow=False, seconds=seconds,
                        timeout=None, reset=False, grep=None))

    def test_flash_failure_never_prints_a_pass_headline(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "flash.log"
            before = {
                "target": "esp32s3", "build_ready": True,
                "probe": {"mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S3"},
            }
            after = dict(before)
            after["probe"] = {"mac": "aa:bb:cc:dd:ee:00",
                              "chip": "ESP32-S3"}
            output = io.StringIO()
            with mock.patch.object(mt, "_device_port", return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_status_data",
                                      side_effect=[before, before, after]), \
                    mock.patch.object(mt, "_run", return_value=(0, 0.1, 0)), \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(output):
                rc = mt._cmd_device_flash(argparse.Namespace(
                    yes=True, port="/dev/null", monitor=False, timeout=10))
        self.assertEqual(rc, 1)
        self.assertTrue(output.getvalue().startswith("[FAIL] device flash"))
        self.assertNotIn("[PASS] device flash", output.getvalue())

    def test_flash_uses_resolved_build_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "flash.log"
            before = {
                "target": "esp32s3", "build_ready": True,
                "build_dir": str(Path(tmp) / "alt-build"),
                "probe": {"mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S3"},
            }
            with mock.patch.object(mt, "_device_port", return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_status_data",
                                      side_effect=[before, before, before]), \
                    mock.patch.object(mt, "_run", return_value=(0, 0.1, 0)) as run, \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(io.StringIO()):
                rc = mt._cmd_device_flash(argparse.Namespace(
                    yes=True, port="/dev/null", monitor=False, timeout=10))
        self.assertEqual(rc, 0)
        self.assertEqual(
            run.call_args.args[0],
            ["idf.py", "-B", str(Path(tmp) / "alt-build"),
             "-p", "/dev/null", "flash"],
        )

    def test_flash_refuses_incomplete_local_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "flash.log"
            output = io.StringIO()
            with mock.patch.object(mt, "_device_port", return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_status_data",
                                      return_value={"build_ready": False,
                                                    "build_dir": str(tmp)}), \
                    mock.patch.object(mt, "_run") as run, \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(output):
                rc = mt._cmd_device_flash(argparse.Namespace(
                    yes=True, port="/dev/null", monitor=False, timeout=10))
        self.assertEqual(rc, 1)
        self.assertIn("local build is incomplete", output.getvalue())
        run.assert_not_called()

    def test_boot_banner_check_rejects_unknown_partition_and_version(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "boot.log"
            log.write_text(
                "boot id=abc reason=USB version=old elf=79116cba6 "
                "partition=unknown\n", encoding="utf-8")
            lines, ok = mt._boot_banner_check(
                log, {"elf_sha256": "79116cba6e55", "app_version": "new"})
        self.assertFalse(ok)
        self.assertTrue(any("partition" in line for line in lines))
        self.assertTrue(any("version" in line for line in lines))

    def test_run_with_input_timeout_covers_blocked_stdin(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            rc, _, _ = mt._run_with_input(
                [sys.executable, "-c", "import time; time.sleep(30)"],
                log, 1, "x" * (1024 * 1024))
        self.assertEqual(rc, 124)

    def test_run_streaming_timeout_returns_124(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            rc, _, _ = mt._run_streaming(
                [sys.executable, "-c", "import time; time.sleep(30)"],
                log, 1)
        self.assertEqual(rc, 124)

    def test_build_meta_uses_project_description_build_dir(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            build = root / "build"
            build.mkdir()
            alt = root / "alt-build"
            alt.mkdir()
            (alt / "mt_product_profile.h").write_text(
                '#define MT_PRODUCT_NAME "s3_reference"\n',
                encoding="utf-8")
            (alt / "app.bin").write_bytes(b"bin")
            (alt / "app.elf").write_bytes(b"elf")
            (build / "project_description.json").write_text(
                '{"build_dir": "%s", "target": "esp32p4", '
                '"project_version": "1.0", "app_bin": "app.bin", '
                '"app_elf": "app.elf"}' % alt, encoding="utf-8")
            with mock.patch.object(mt, "ROOT", root), \
                    mock.patch.object(mt.subprocess, "run",
                                      return_value=mock.Mock(
                                          returncode=0, stdout="")):
                meta = mt._device_build_meta()
        self.assertEqual(meta["build_dir"], str(alt))
        self.assertEqual(meta["app_bin"], str(alt / "app.bin"))
        self.assertEqual(meta["app_elf"], str(alt / "app.elf"))


class BuildIdfTest(unittest.TestCase):
    def test_size_normalizes_only_the_hosted_input_section(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            source = build / "microtech.map"
            original = (b" *(eh_host_feat_descs)\n eh_host_feat_descs\n"
                        b"                0x1000 0x10 libwifi.a(wifi.o)\n"
                        b"                0x1010 _eh_host_feat_descs_end = ABSOLUTE (.)\n")
            source.write_bytes(original)
            (build / "config").mkdir()
            (build / "microtech.elf").touch()
            (build / "project_description.json").touch()

            def size(cmd, log, timeout, **kwargs):
                report = Path(next(arg.removeprefix("MAP_FILE=") for arg in cmd
                                   if arg.startswith("MAP_FILE=")))
                self.assertEqual(report.read_bytes(), original.replace(
                    b"\n eh_host_feat_descs\n", b"\n .eh_host_feat_descs\n"))
                self.assertEqual(source.read_bytes(), original)
                for name in ("config", "microtech.elf", "project_description.json"):
                    self.assertTrue((report.parent / name).samefile(build / name))
                return 1, 0.5, 0

            with mock.patch.dict(mt.os.environ, {"IDF_PATH": tmp}), \
                    mock.patch.object(mt, "_run", side_effect=size):
                self.assertEqual(mt._idf_size(build, build / "size.log", 30)[0], 1)
            self.assertEqual(source.read_bytes(), original)
            self.assertFalse(list(build.glob(".size-*")))

    def _run_build(self, coredump, clean=False, local_sdkconfig=False,
                   **options):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "build").mkdir()
            (root / "build/microtech.map").write_bytes(b" .rodata\n")
            if local_sdkconfig:
                (root / "sdkconfig").write_text("CONFIG_LOCAL=y\n")
            previous = root / "build/sdkconfig.display-diagnostics"
            previous.write_text("CONFIG_STALE=y\n")
            if options.get("display_diagnostics"):
                config = root / "build/config"
                config.mkdir()
                (config / "sdkconfig.h").write_text(
                    "#define CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS 1\n",
                    encoding="utf-8")
            log = root / "build.log"
            log.write_text("", encoding="utf-8")
            with mock.patch.object(mt, "ROOT", root), \
                    mock.patch.object(mt.shutil, "which",
                                      return_value="/usr/bin/idf.py"), \
                    mock.patch.dict(mt.os.environ,
                                    {"IDF_PATH": str(root)}), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_run",
                                      return_value=(0, 1.0, 0)) as run, \
                    mock.patch.object(mt, "_build_summary",
                                      return_value=["[PASS] build idf"]), \
                    mock.patch.object(mt, "_build_context_entry",
                                      return_value={"schema": 1}), \
                    mock.patch.object(mt, "_device_coredump_enabled",
                                      return_value=coredump):
                result = mt._build_idf(clean, 10, coredump=coredump, **options)
                if local_sdkconfig:
                    self.assertEqual((root / "sdkconfig").read_text(), "CONFIG_LOCAL=y\n")
                refresh = options.get("display_diagnostics") and not (
                    coredump or options.get("idf_target"))
                self.assertEqual(previous.exists(), not refresh)
                self.assertEqual(run.call_count, 1 + clean + bool(options.get("size")))
                if clean:
                    self.assertEqual(run.call_args_list[0].args[0][-1], "fullclean")
                if options.get("size"):
                    self.assertEqual(run.call_args.args[0][-2:], ["--target", "size"])
        argv = run.call_args_list[int(clean)].args[0]
        return result[0], argv, root

    def test_coredump_build_uses_isolated_sdkconfig(self):
        rc, argv, root = self._run_build(True)
        self.assertEqual(rc, 0)
        self.assertEqual(argv[:3], ["idf.py", "-B", str(root / "build")])
        self.assertIn("SDKCONFIG=" + str(root / "build" / "sdkconfig.coredump"), argv)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;"
                      "sdkconfig.coredump.defaults", argv)

    def test_plain_build_uses_repository_sdkconfig(self):
        rc, argv, root = self._run_build(False)
        self.assertEqual(rc, 0)
        self.assertIn("SDKCONFIG=" + str(root / "sdkconfig"), argv)
        self.assertNotIn("sdkconfig.coredump", " ".join(argv))
        self.assertNotIn("display-diagnostics", " ".join(argv))

    def test_display_diagnostics_build_uses_isolated_sdkconfig(self):
        rc, argv, root = self._run_build(False, display_diagnostics=True)
        self.assertEqual(rc, 0)
        self.assertIn(
            "SDKCONFIG=" + str(root / "build" / "sdkconfig.display-diagnostics"),
            argv)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;"
                      "sdkconfig.display-diagnostics.defaults", argv)

    def test_coredump_display_diagnostics_build_combines_defaults(self):
        rc, argv, root = self._run_build(
            True, idf_target="esp32s3", display_diagnostics=True, local_sdkconfig=True)
        self.assertEqual(rc, 0)
        self.assertIn(
            "SDKCONFIG=" + str(root / "build" /
                               "sdkconfig.esp32s3.coredump.display-diagnostics"),
            argv)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;"
                      "sdkconfig.coredump.defaults;"
                      "sdkconfig.display-diagnostics.defaults", argv)

    def test_display_diagnostics_with_local_sdkconfig_appends_defaults(self):
        rc, argv, root = self._run_build(
            False, display_diagnostics=True, local_sdkconfig=True)
        self.assertEqual(rc, 0)
        self.assertIn(
            "SDKCONFIG=" + str(root / "build" / "sdkconfig.display-diagnostics"),
            argv)
        self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig;"
                      "sdkconfig.display-diagnostics.defaults", argv)

    def test_explicit_target_uses_defaults_and_isolated_config(self):
        for target in ("esp32s3", "esp32p4"):
            rc, argv, root = self._run_build(
                False, idf_target=target, clean=True, size=True,
                local_sdkconfig=True)
            self.assertEqual(rc, 0)
            self.assertIn(f"IDF_TARGET={target}", argv)
            config = root / "build" / f"sdkconfig.{target}"
            self.assertIn(f"SDKCONFIG={config}", argv)
            self.assertIn("SDKCONFIG_DEFAULTS=sdkconfig.defaults", argv)
            self.assertIn("MT_PRODUCT=", argv)
            self.assertEqual(argv[-1], "build")

    def test_device_display_config_returns_only_diagnostics_fields(self):
        with tempfile.TemporaryDirectory() as tmp:
            build = Path(tmp)
            config = build / "config"
            config.mkdir()
            (config / "sdkconfig.h").write_text(
                "#define CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS 1\n"
                "#define CONFIG_APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT 88\n"
                "#define CONFIG_APP_MANAGER_MTFONT_CACHE_SLOTS 128\n"
                "#define CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT 256\n"
                '#define CONFIG_PRIVATE_STRING "never-return-this"\n',
                encoding="utf-8")
            result = mt._device_display_config(build)
        self.assertEqual(result, {
            "diagnostics": True,
            "partial_buffer_height": 88,
            "glyph_count": 128,
        })


class DeviceLogsRegressionTest(unittest.TestCase):
    def test_explicit_timeout_overrides_snapshot_default(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "logs.log"
            elf = Path(tmp) / "app.elf"
            elf.write_bytes(b"elf")
            with mock.patch.object(mt, "_device_port",
                                   return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_build_meta",
                                      return_value={"app_elf": str(elf)}), \
                    mock.patch.object(mt, "_run_with_input",
                                      return_value=(0, 0.1, 0)) as run, \
                    mock.patch.object(mt, "_device_monitor_lines",
                                      return_value=["[PASS] device logs"]), \
                    mock.patch.object(mt, "_finish", return_value=0):
                rc = mt._cmd_device_logs(argparse.Namespace(
                    port="/dev/null", follow=False, seconds=5, timeout=7,
                    reset=False, grep=None))
        self.assertEqual(rc, 0)
        self.assertEqual(run.call_args.args[2], 7)

    def test_grep_filters_body_without_duplicate_copy(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "logs.log"
            log.write_text("noise\nMATCH target\nnoise 2\n", encoding="utf-8")
            elf = Path(tmp) / "app.elf"
            elf.write_bytes(b"elf")
            captured = []

            def fake_finish(lines, *_args):
                captured.extend(lines)
                return 0

            with mock.patch.object(mt, "_device_port",
                                   return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_build_meta",
                                      return_value={"app_elf": str(elf)}), \
                    mock.patch.object(mt, "_run_with_input",
                                      return_value=(0, 0.1, 0)), \
                    mock.patch.object(mt, "_device_monitor_lines",
                                      return_value=["[PASS] device logs"]), \
                    mock.patch.object(mt, "_finish", side_effect=fake_finish):
                rc = mt._cmd_device_logs(argparse.Namespace(
                    port="/dev/null", follow=False, seconds=5, timeout=7,
                    reset=False, grep="MATCH"))
        self.assertEqual(rc, 0)
        self.assertEqual(captured, ["[PASS] device logs", "  MATCH target"])

    def test_empty_snapshot_is_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "logs.log"
            log.write_text("", encoding="utf-8")
            elf = Path(tmp) / "app.elf"
            elf.write_bytes(b"elf")
            output = io.StringIO()
            with mock.patch.object(mt, "_device_port",
                                   return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_build_meta",
                                      return_value={"app_elf": str(elf)}), \
                    mock.patch.object(mt, "_run_with_input",
                                      return_value=(0, 0.1, 0)), \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(output):
                rc = mt._cmd_device_logs(argparse.Namespace(
                    port="/dev/null", follow=False, seconds=1, timeout=2,
                    reset=False, grep=None))
        self.assertEqual(rc, 1)
        self.assertTrue(output.getvalue().startswith(
            "[FAIL] device logs: no serial output captured"))
        self.assertNotIn("[PASS]", output.getvalue())

    def test_run_streaming_keeps_partial_line_and_times_out(self):
        with tempfile.TemporaryDirectory() as tmp:
            log = Path(tmp) / "monitor.log"
            started = time.monotonic()
            with redirect_stdout(io.StringIO()):
                rc, _, _ = mt._run_streaming(
                    [sys.executable, "-c",
                     "import sys,time; sys.stdout.write('partial'); "
                     "sys.stdout.flush(); time.sleep(30)"],
                    log, 1)
            elapsed = time.monotonic() - started
            body = log.read_text(encoding="utf-8")
        self.assertEqual(rc, 124)
        self.assertLess(elapsed, 5)
        self.assertIn("partial", body)


class FlashMonitorRegressionTest(unittest.TestCase):
    def test_nonpositive_monitor_timeout_is_rejected_before_flash(self):
        with mock.patch.object(mt, "_device_port") as port, \
                mock.patch.object(mt, "_device_status_data") as status, \
                mock.patch.object(mt, "_run") as run:
            with self.assertRaisesRegex(
                    mt.UsageError,
                    "--monitor-timeout must be greater than zero"):
                mt._cmd_device_flash(argparse.Namespace(
                    yes=True, port="/dev/null", monitor=True,
                    monitor_timeout=0, timeout=10))
        port.assert_not_called()
        status.assert_not_called()
        run.assert_not_called()

    def test_monitor_timeout_reports_verify_failure_after_write(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            log = root / "flash.log"
            elf = root / "app.elf"
            elf.write_bytes(b"elf")
            before = {
                "target": "esp32s3", "build_ready": True,
                "build_dir": str(root),
                "probe": {"mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S3"},
            }
            output = io.StringIO()
            with mock.patch.object(mt, "_device_port",
                                   return_value="/dev/null"), \
                    mock.patch.object(mt, "_new_log", return_value=log), \
                    mock.patch.object(mt, "_device_status_data",
                                      side_effect=[before, before, before]), \
                    mock.patch.object(mt, "_run",
                                      return_value=(0, 0.1, 0)), \
                    mock.patch.object(mt, "_device_build_meta",
                                      return_value={"app_elf": str(elf)}), \
                    mock.patch.object(mt, "_device_monitor_command",
                                      return_value=["monitor"]), \
                    mock.patch.object(mt, "_run_with_input",
                                      return_value=(124, 0.2, 0)) as run, \
                    mock.patch.object(mt, "_normalize_monitor_rc",
                                      return_value=124), \
                    mock.patch.object(mt, "_append_stats"), \
                    redirect_stdout(output):
                rc = mt._cmd_device_flash(argparse.Namespace(
                    yes=True, port="/dev/null", monitor=True,
                    monitor_timeout=1, timeout=10))
        self.assertEqual(rc, 1)
        self.assertTrue(output.getvalue().startswith(
            "[FAIL] device flash verify (image written)"))
        self.assertIn("[FAIL] device monitor rc=124", output.getvalue())
        self.assertEqual(run.call_args.args[2], 11)
        self.assertEqual(run.call_args.args[3],
                         "expect --timeout 1 boot id=\nexit\n")


class MosaicoDeviceTest(unittest.TestCase):
    MAC = "aa:bb:cc:dd:ee:01"
    PORT = "/dev/ttyACM30"
    ROM = "/dev/ttyACM31"
    APP = "/dev/ttyACM32"
    BANNER = ("I (123) main: boot id=0123456789abcdef reason=SW "
              "version=1.0.0 elf=abcdef123 partition=factory\n")
    READY = "I (3400) main: runtime ready: mosaico_reference\n"

    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        self.build = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        for name in ("flash_args", "flash_app_args", "microtech.elf"):
            (self.build / name).touch()
        self.log = self.build / "session.log"
        self.probe = {"mode": mt.mosaico.APP, "chip": "ESP32-S31", "mac": self.MAC}
        self.info = {"target": mt.mosaico.TARGET, "product": mt.mosaico.PRODUCT,
                     "port": self.PORT, "build_dir": str(self.build), "build_ready": True,
                     "app_elf": str(self.build / "microtech.elf"),
                     "app_version": "1.0.0", "elf_sha256": "abcdef123456"}
        self.output = io.StringIO()
        self.text = self.BANNER + self.READY
        self.parser = mt.build_parser()
        stack.enter_context(redirect_stdout(self.output))

        def patch(owner, name, **kwargs):
            return stack.enter_context(mock.patch.object(owner, name, **kwargs))

        patch(mt, "_new_log", return_value=self.log)
        patch(mt, "_append_stats")
        patch(mt, "_device_build_meta", return_value=self.info)
        patch(mt, "_device_serial_ports", return_value=[])
        patch(mt, "_device_coredump_enabled", return_value=True)
        self.partition_info = patch(mt, "_device_partition_info",
                                    return_value={"offset": "0xff0000", "size": "64K"})
        self.probe_port = patch(mt.mosaico, "probe", return_value=self.probe)
        self.download = patch(mt.mosaico, "download")
        self.console = patch(mt.mosaico, "console", return_value=self.APP)
        self.capture = patch(mt.mosaico, "capture", side_effect=self._capture)
        self.wait = patch(mt.mosaico, "wait_for", side_effect=lambda mac, mode, timeout:
                          self.ROM if mode == mt.mosaico.ROM else self.APP)
        self.run = patch(mt, "_run", side_effect=self._run)
        self.monitor = patch(mt, "_run_with_input", side_effect=AssertionError("legacy reset"))

    def _capture(self, port, output, timeout, **kwargs):
        self.assertEqual(port, self.APP)
        output.write_text(self.text, encoding="utf-8")
        match = kwargs.get("match")
        return not match or any(match(line) for line in self.text.splitlines())

    def _run(self, command, log, timeout, **kwargs):
        log.touch()
        if "merge-bin" in command:
            self.assertEqual(command[command.index("--pad-to-size") + 1], "16MB")
            with Path(command[command.index("-o") + 1]).open("wb") as handle:
                handle.truncate(16 * 1024 * 1024)
        return 0, 0.1, 0

    def _command(self, name, *flags):
        args = self.parser.parse_args(["device", name, "--port", self.PORT, *flags])
        return args.device_func(args)

    def _flash(self, *flags):
        self.info["app_bin"] = str(self.build / "microtech.bin")
        Path(self.info["app_bin"]).touch()
        return self._command("flash", "--yes", *flags)

    def test_application_to_rom_to_application_follows_one_mac(self):
        self.assertEqual(self._flash(), 0)
        self.download.assert_called_once_with(self.PORT)
        self.assertEqual([call.args[:2] for call in self.wait.call_args_list],
                         [(self.MAC, mt.mosaico.ROM), (self.MAC, mt.mosaico.APP)])
        self.run.assert_called_once()
        write = self.run.call_args.args[0]
        self.assertEqual(write[write.index("--port") + 1], self.ROM)
        self.assertEqual(write[write.index("--after") + 1], "hard-reset")
        self.assertIn("write-flash", write)
        self.assertIn("--no-stub", write)
        self.assertNotIn(self.PORT, write)
        self.assertEqual(write[-1], "@flash_args")
        self.assertIn(f"ROM: {self.ROM}", self.output.getvalue())
        self.assertIn(f"CDC: {self.APP}", self.output.getvalue())
        self.capture.assert_not_called()

    def test_rom_direct_and_app_only(self):
        self.probe["mode"] = mt.mosaico.ROM
        self.assertEqual(self._flash("--app-only"), 0)
        self.download.assert_not_called()
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[0][-1], "@flash_app_args")

    def test_first_install_merges_full_nor_only_when_requested(self):
        self.assertEqual(self._flash("--initialize-nor"), 0)
        merge, write = (call.args[0] for call in self.run.call_args_list)
        self.assertIn("merge-bin", merge)
        self.assertIn("write-flash", write)
        self.assertEqual(write[-1], merge[merge.index("-o") + 1])
        self.assertNotIn("@flash_args", write)

    def test_mismatched_product_and_missing_app_args_never_touch_device(self):
        self.info["product"] = "s3_reference"
        self.assertEqual(self._flash(), 1)
        self.info["product"] = mt.mosaico.PRODUCT
        (self.build / "flash_app_args").unlink()
        self.assertEqual(self._flash("--app-only"), 1)
        self.run.assert_not_called()
        self.download.assert_not_called()
        self.wait.assert_not_called()

    def test_bad_timeout_and_wrong_flash_scope_refused_before_probe(self):
        with self.assertRaises(mt.UsageError):
            self._flash("--timeout", "0")
        self.info["target"] = "esp32s3"
        for flag in ("--app-only", "--initialize-nor"):
            with self.assertRaises(mt.UsageError):
                self._flash(flag)
        self.run.assert_not_called()
        self.probe_port.assert_not_called()

    def test_monitor_proves_factory_image_and_runtime(self):
        self.assertEqual(self._flash("--monitor"), 0)
        self.capture.assert_called_once()
        for invalid in (self.READY, self.BANNER, self.READY + self.BANNER,
                        self.BANNER * 2 + self.READY, self.text + "runtime startup failed",
                        self.text.replace("SW", "CPU_LOCKUP"),
                        self.text.replace("factory", "ota_0"),
                        self.text.replace("abcdef", "ffffff"),
                        self.text.replace("1.0.0", "1.0.1")):
            with self.subTest(invalid=invalid):
                self.text = invalid
                self.assertEqual(self._flash("--monitor"), 1)
                self.assertIn("verify (image written)", self.output.getvalue())

    def test_smoke_requires_new_software_boot(self):
        (self.build / "app.bin").touch()
        self.info["app_bin"] = str(self.build / "app.bin")
        self.assertEqual(self._command("smoke"), 0)
        self.console.assert_called_once_with(self.PORT, reset=True)
        self.text = self.text.replace("reason=SW", "reason=USB")
        self.assertEqual(self._command("smoke"), 1)
        self.download.assert_not_called()

    def test_console_capture_and_expect_keep_reset_explicit(self):
        self.assertEqual(self._command("logs", "--seconds", "2"), 0)
        self.console.assert_called_once_with(self.PORT, reset=False)
        self.assertEqual(self.capture.call_args.args[-1], 2)
        self.assertEqual(self._command("monitor", "--reset", "--expect", "^boot id="), 0)
        self.console.assert_called_with(self.PORT, reset=True)
        self.assertEqual(self._command("monitor", "--expect", "missing"), 124)
        self.text = ""
        self.assertEqual(self._command("logs"), 1)
        self.console.side_effect = OSError("wrong console")
        self.assertEqual(self._command("logs"), 1)
        self.download.assert_not_called()

    def _crash_runner(self, declared=128, data=None, read_rc=0, decode_rc=0):
        trimmed = []

        def run(command, log, timeout, **kwargs):
            log.touch()
            if "read-flash" in command:
                if data is not None:
                    Path(command[-1]).write_bytes(data)
                else:
                    payload = (declared.to_bytes(4, "little") + b"\x01" * (declared - 4)
                               + b"\xff" * (65536 - declared))
                    Path(command[-1]).write_bytes(payload)
                return read_rc, 0.1, 0
            raw = Path(command[command.index("--core") + 1])
            trimmed.append((raw.stat().st_size, command))
            if decode_rc == 0:
                log.write_text("Crashed task handle: worker\nPanic reason: test\n"
                               "=== CURRENT THREAD STACK ===\n#0  worker\n"
                               "=== THREAD 2 ===\n#0  unrelated\n", encoding="utf-8")
                if "--save-core" in command:
                    Path(command[command.index("--save-core") + 1]).write_bytes(b"ELF")
            return decode_rc, 0.1, 0

        return run, trimmed

    def test_crash_reads_rom_dumps_offline_and_returns_to_app(self):
        run, trimmed = self._crash_runner()
        self.run.side_effect = run
        self.assertEqual(self._command("crash"), 0)
        self.probe_port.assert_called()
        self.download.assert_called_once_with(self.PORT)
        self.assertEqual([call.args[:2] for call in self.wait.call_args_list],
                         [(self.MAC, mt.mosaico.ROM), (self.MAC, mt.mosaico.APP)])
        self.assertEqual(self.run.call_count, 2)
        read = self.run.call_args_list[0].args[0]
        for flag, value in (("--chip", "esp32s31"), ("--port", self.ROM),
                            ("--before", "no-reset"), ("--after", "hard-reset")):
            self.assertEqual(read[read.index(flag) + 1], value)
        self.assertIn("--no-stub", read)
        self.assertIn("read-flash", read)
        self.assertEqual(int(read[read.index("read-flash") + 1], 0), 0xff0000)
        self.assertEqual(int(read[read.index("read-flash") + 2], 0), 65536)
        self.assertFalse(Path(read[-1]).exists())
        self.assertNotIn("erase-flash", read)
        self.assertNotIn("write-flash", read)
        self.assertEqual(len(trimmed), 1)
        size, decode = trimmed[0]
        self.assertEqual(size, 128)
        self.assertIn("info_corefile", decode)
        self.assertEqual(decode[decode.index("--core-format") + 1], "raw")
        self.assertIn(self.info["app_elf"], decode)
        self.assertNotIn(self.PORT, decode)
        self.assertNotIn(self.ROM, decode)
        self.assertIn("Panic reason: test", self.output.getvalue())
        self.assertIn("#0  worker", self.output.getvalue())
        self.assertNotIn("unrelated", self.output.getvalue())

    def test_crash_saves_core_if_app_cannot_restart(self):
        self.wait.side_effect = [self.ROM, TimeoutError("application unavailable")]
        self.run.side_effect, _ = self._crash_runner()
        path = self.build / "dump.core"
        self.assertEqual(self._command("crash", "--save-core", str(path)), 0)
        self.assertEqual(path.read_bytes(), b"ELF")
        self.assertEqual(path.stat().st_mode & 0o077, 0)
        self.assertIn("application unavailable", self.output.getvalue())

    def test_crash_from_rom_skips_download(self):
        self.probe["mode"] = mt.mosaico.ROM
        run, trimmed = self._crash_runner()
        self.run.side_effect = run
        self.assertEqual(self._command("crash"), 0)
        self.download.assert_not_called()
        self.assertEqual(len(trimmed), 1)
        self.assertEqual(self.wait.call_args_list[-1].args[:2], (self.MAC, mt.mosaico.APP))

    def test_crash_refuses_bad_probe_or_missing_partition_before_device_movement(self):
        for probe, partition in ((None, {"offset": "0xff0000", "size": "64K"}),
                                 ({"mode": "bogus", "mac": self.MAC},
                                  {"offset": "0xff0000", "size": "64K"}),
                                 (self.probe, None)):
            with self.subTest(probe=probe, partition=partition):
                self.probe_port.reset_mock()
                self.download.reset_mock()
                self.wait.reset_mock()
                self.run.reset_mock()
                self.probe_port.return_value = probe
                self.partition_info.return_value = partition
                self.assertNotEqual(self._command("crash"), 0)
                self.run.assert_not_called()
                self.download.assert_not_called()
                self.wait.assert_not_called()
        self.probe_port.return_value = self.probe

    def test_crash_rejects_invalid_dumps_and_read_failure_without_decode(self):
        erased = b"\xff" * 65536
        oversized = (70000).to_bytes(4, "little") + b"\x01" * (65536 - 4)
        truncated = (128).to_bytes(4, "little") + b"\x01" * 20
        for name, data, read_rc in (("erased", erased, 0), ("oversized", oversized, 0),
                                    ("truncated", truncated, 0), ("read-failure", None, 1)):
            with self.subTest(case=name):
                self.run.reset_mock()
                run, trimmed = self._crash_runner(data=data, read_rc=read_rc)
                self.run.side_effect = run
                self.assertNotEqual(self._command("crash"), 0)
                self.assertEqual(len(trimmed), 0)
                self.assertEqual(self.run.call_count, 1)

    def test_crash_propagates_decoder_failure(self):
        run, trimmed = self._crash_runner(decode_rc=7)
        self.run.side_effect = run
        self.assertNotEqual(self._command("crash"), 0)
        self.assertEqual(len(trimmed), 1)
        self.assertEqual(self.run.call_count, 2)
        raw = self.log.with_suffix(".raw")
        self.assertEqual(raw.stat().st_size, 128)
        self.assertEqual(raw.stat().st_mode & 0o077, 0)
        self.assertIn(raw.name, self.output.getvalue())

    def _watched(self):
        self.info["app_bin"] = str(self.build / "microtech.bin")
        Path(self.info["app_bin"]).touch()
        watch = mock.MagicMock()
        watch.device = self.build / "device"
        watch.request.return_value = {"port": self.PORT}
        cursor = {"port": self.PORT, "mode": mt.mosaico.APP, "mac": self.MAC}
        watch.claim.return_value.__enter__.return_value = cursor
        watch.chunks.return_value = [self.text.encode()]
        stack = ExitStack()
        self.addCleanup(stack.close)
        stack.enter_context(mock.patch.object(mt, "_exclusive_lock",
                                             return_value=mock.MagicMock()))
        stack.enter_context(mock.patch.object(mt.device_watch, "find", return_value=watch))
        archive = stack.enter_context(mock.patch.object(
            mt, "_archive_image", return_value=watch.device / "images" / "test"))
        return watch, archive

    def _watch_command(self, *argv):
        args = self.parser.parse_args(["device", *argv, "--port", self.PORT])
        return args.func(args)

    def test_watched_flash_archives_claims_and_monitors_stream(self):
        watch, archive = self._watched()
        order = mock.MagicMock()
        order.attach_mock(archive, "archive")
        order.attach_mock(watch.claim, "claim")
        self.assertEqual(self._watch_command("flash", "--yes", "--app-only", "--monitor"), 0)
        names = [call[0] for call in order.mock_calls]
        self.assertLess(names.index("archive"), names.index("claim"))
        watch.claim.assert_called_once_with("flash")
        watch.chunks.assert_called_once()
        self.assertEqual(archive.call_args.args, (self.build / "device", self.info))
        command = self.run.call_args.args[0]
        self.assertEqual(command[-1], "@flash_app_args")
        self.assertNotIn("@flash_args", command)
        self.capture.assert_not_called()
        self.console.assert_not_called()

    def test_watched_archive_failure_or_mac_change_blocks_flash(self):
        watch, archive = self._watched()
        archive.side_effect = ValueError("unbound ELF")
        self.assertNotEqual(self._watch_command("flash", "--yes", "--app-only"), 0)
        archive.assert_called_once()
        watch.claim.assert_not_called()
        self.download.assert_not_called()
        self.run.assert_not_called()
        archive.side_effect = None
        watch.claim.return_value.__enter__.return_value["mac"] = "aa:bb:cc:dd:ee:ff"
        self.assertNotEqual(self._watch_command("flash", "--yes", "--app-only"), 0)
        watch.claim.assert_called_once_with("flash")
        self.download.assert_not_called()
        self.run.assert_not_called()

    def test_watched_flash_refuses_missing_yes_or_bad_monitor_timeout(self):
        watch, _ = self._watched()
        self.assertNotEqual(self._watch_command("flash", "--app-only"), 0)
        with self.assertRaisesRegex(mt.UsageError, "monitor-timeout"):
            self._watch_command("flash", "--yes", "--app-only", "--monitor", "--monitor-timeout", "0")
        watch.claim.assert_not_called()
        self.run.assert_not_called()

    def test_watched_smoke_resets_and_reads_stream(self):
        watch, _ = self._watched()
        self.assertEqual(self._watch_command("smoke"), 0)
        self.assertIn("reset", [call.args[0] for call in watch.request.call_args_list if call.args])
        self.capture.assert_not_called()
        self.console.assert_not_called()

    def test_watched_monitor_expect_uses_stream_without_reset(self):
        watch, _ = self._watched()
        self.assertEqual(self._watch_command("monitor", "--expect", "^boot id="), 0)
        self.assertNotIn("reset", [call.args[0] for call in watch.request.call_args_list if call.args])
        self.capture.assert_not_called()
        self.console.assert_not_called()


if __name__ == "__main__":
    unittest.main()
