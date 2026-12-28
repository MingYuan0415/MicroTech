"""Regression tests for diagnostic privacy and host build ownership."""
import fcntl
import multiprocessing
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mt


class BuildSafetyTest(unittest.TestCase):
    def test_config_drift_never_logs_either_value(self):
        keys = ("CONFIG_MAIN_WEATHER_SERVER_BASE_URL", "CONFIG_MAIN_WEATHER_DEVICE_TOKEN")
        private = ("https://old.invalid/test", "old-secret", "https://new.invalid/test", "new-secret")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "main").mkdir()
            (root / "main/consumer.c").write_text("\n".join(keys))
            (root / "sdkconfig").write_text("".join(
                f'{key}="{value}"\n' for key, value in zip(keys, private[:2])))
            header = root / "source.h"
            header.write_text("".join(
                f'#define {key} "{value}"\n' for key, value in zip(keys, private[2:])))
            cmd = [sys.executable, str(mt.ROOT / "sim/cmake/gen_sdkconfig.py"),
                   temp, str(header), str(root / "output.h")]
            raw = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(raw.returncode, 1)
            with mock.patch.object(mt, "LOG_ROOT", root):
                log = root / "build.log"
                self.assertEqual(mt._run(cmd, log, 10)[0], 1)
            for output in (raw.stderr, log.read_text()):
                for key in keys:
                    self.assertIn(key, output)
                self.assertIn("2 item(s)", output)
                self.assertIn("idf.py build", output)
            for value in private:
                self.assertNotIn(value, raw.stdout + raw.stderr + log.read_text())

            # Explicit target builds keep their own configuration under build/.
            selected = root / "build/sdkconfig.esp32p4"
            selected.parent.mkdir()
            selected.write_text("".join(
                f'{key}="{value}"\n' for key, value in zip(keys, private[2:])))
            cmd.append(str(selected))
            matched = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(matched.returncode, 0, matched.stderr)
            selected.write_text((root / "sdkconfig").read_text())
            drift = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(drift.returncode, 1)
            self.assertIn("2 item(s)", drift.stderr)
            for value in private:
                self.assertNotIn(value, drift.stdout + drift.stderr)

    def test_clean_waits_until_ctest_releases_the_tested_build(self):
        workers = multiprocessing.get_context("fork")
        in_ctest, blocked, finish = (workers.Event() for _ in range(3))
        acquisitions = workers.Value("i", 0)
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            suite = mt.Suite("fixture", root, None, ())
            build = root / "host/fixture/none"
            marker = build / "tested-artifact"
            real_flock = fcntl.flock

            def flock(fd, mode):
                try:
                    real_flock(fd, mode)
                except BlockingIOError:
                    blocked.set()
                    raise
                if mode & fcntl.LOCK_EX and multiprocessing.current_process().name == "host-test":
                    acquisitions.value += 1

            def run(cmd, log, timeout, **kwargs):
                log.touch()
                if cmd[0] == "ctest":
                    marker.touch()
                    in_ctest.set()
                    if not finish.wait(10) or not marker.exists():
                        raise AssertionError("tested build removed during CTest")
                    Path(cmd[cmd.index("--output-junit") + 1]).write_text(
                        "<testsuite><testcase name='fixture'/></testsuite>")
                else:
                    build.mkdir(parents=True, exist_ok=True)
                return 0, 0.0, 0

            with mock.patch.object(mt, "BUILD_ROOT", root), \
                    mock.patch.object(mt, "LOG_ROOT", root / "logs"), \
                    mock.patch.object(mt, "_run", run), mock.patch.object(fcntl, "flock", flock):
                test = workers.Process(name="host-test", target=mt._test_host,
                                       args=(suite, "none", False, 10, None, None, False))
                clean = workers.Process(target=mt._build_host,
                                        args=(suite, "none", True, 10, False))
                test.start()
                try:
                    self.assertTrue(in_ctest.wait(10))
                    clean.start()
                    self.assertTrue(blocked.wait(10))
                    self.assertTrue(marker.exists())
                finally:
                    finish.set()
                    for child in (test, clean):
                        if child.pid is not None:
                            child.join(10)
                            if child.is_alive():
                                child.kill()
                                child.join()
                self.assertEqual((test.exitcode, clean.exitcode), (0, 0))
                self.assertEqual(acquisitions.value, 1)
                self.assertFalse(marker.exists())

    def test_parallel_products_cannot_share_output_at_the_same_timestamp(self):
        with tempfile.TemporaryDirectory() as temp, \
                mock.patch.object(mt, "LOG_ROOT", Path(temp) / "logs"), \
                mock.patch.object(mt, "_timestamp", return_value="20260101-000000-000000"):
            for suffix in ("ui-shots", "sim"):
                first = mt._new_run_dir(suffix)
                (first / "build-context.json").write_text("mosaico_reference")
                second = mt._new_run_dir(suffix)
                self.assertNotEqual(first, second)
                self.assertEqual(set(mt.LOG_ROOT.glob(f"*-{suffix}")), {first, second})
                self.assertFalse((second / "build-context.json").exists())
            with mock.patch.object(mt.os, "getpid", side_effect=[121, 122]):
                self.assertNotEqual(mt._new_log("ui"), mt._new_log("ui"))

    def test_new_log_rotates_general_and_serial_capture_logs_independently(self):
        general = ("-device-probe.log", "-device-probe-chip.log", "-build-idf.log")
        captures = ("-device-monitor.log", "-device-logs.log", "-device-crash.log",
                    "-device-smoke.log", "-device-flash-monitor.log")
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            now = time.time()
            expected = set()
            for suffixes in (general, captures):
                for i in range(45):
                    path = root / f"20260101-000000-{i:06d}{suffixes[i % len(suffixes)]}"
                    path.touch()
                    mtime = now - 3600 + i
                    os.utime(path, (mtime, mtime))
                    if i >= 5:
                        expected.add(path)
            with mock.patch.object(mt, "LOG_ROOT", root):
                active = root / "active-device-monitor.log"
                with mt._open_log(active):
                    os.utime(active, (now - 7200, now - 7200))
                    mt._new_log("device-probe")
                    self.assertEqual(set(root.glob("*.log")), expected | {active})
                self.assertGreaterEqual(active.stat().st_mtime, now - 1)
