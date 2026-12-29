"""Synthetic tests for Mosaico USB identity and CDC helpers."""

from __future__ import annotations

import io
import os
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))

import mosaico  # noqa: E402


def _descriptor(*, vid=0x303A, pid=0x0020, product="ESP32-S31",
                serial="AA:BB:CC:DD:EE:FF", device="/dev/ttyACM0"):
    return types.SimpleNamespace(
        vid=vid,
        pid=pid,
        product=product,
        serial_number=serial,
        device=device,
    )


class FakeClock:
    def __init__(self):
        self.now = 0.0
        self.sleeps = []

    def monotonic(self):
        return self.now

    def sleep(self, seconds):
        self.sleeps.append(seconds)
        self.now += seconds


def _fake_time(clock):
    return mock.patch.multiple(
        mosaico.time,
        monotonic=clock.monotonic,
        sleep=clock.sleep,
    )


def _serial_module(serial_cls):
    module = types.ModuleType("serial")
    module.Serial = serial_cls
    return module


def _list_ports_modules(comports, serial_cls=None):
    serial = _serial_module(serial_cls or mock.Mock(side_effect=AssertionError))
    tools = types.ModuleType("serial.tools")
    list_ports = types.ModuleType("serial.tools.list_ports")
    list_ports.comports = comports
    tools.list_ports = list_ports
    serial.tools = tools
    return {
        "serial": serial,
        "serial.tools": tools,
        "serial.tools.list_ports": list_ports,
    }


class IdentityTest(unittest.TestCase):
    def test_rom_and_application_identity(self):
        for serial in ("AA:BB:CC:DD:EE:FF", "aabbccddeeff", "AAbbCCddeeFF"):
            with self.subTest(serial=serial):
                self.assertEqual(
                    mosaico.identity(_descriptor(serial=serial)),
                    {
                        "device": "/dev/ttyACM0",
                        "mode": "rom",
                        "mac": "aa:bb:cc:dd:ee:ff",
                        "chip": "ESP32-S31",
                    },
                )
        app = mosaico.identity(_descriptor(
            pid=0x4001,
            product="MicroTech ESP-Mosaico",
            serial="aabbcc112233",
            device="/dev/ttyACM1",
        ))
        self.assertEqual(app, {
            "device": "/dev/ttyACM1",
            "mode": "application",
            "mac": "aa:bb:cc:11:22:33",
            "chip": "ESP32-S31",
        })

    def test_invalid_identity_inputs_return_none(self):
        cases = [
            ("wrong vendor", _descriptor(vid=0x1234)),
            ("unknown pid", _descriptor(pid=0x0021)),
            ("rom product mismatch",
             _descriptor(product="MicroTech ESP-Mosaico")),
            ("application product mismatch",
             _descriptor(pid=0x4001, product="ESP32-S31")),
            ("missing serial", _descriptor(serial=None)),
            ("empty serial", _descriptor(serial="")),
            ("short serial", _descriptor(serial="AA:BB:CC:DD:EE")),
            ("long serial", _descriptor(serial="AA:BB:CC:DD:EE:FF:00")),
            ("nonhex serial", _descriptor(serial="GG:BB:CC:DD:EE:FF")),
            ("wrong separator", _descriptor(serial="AA-BB-CC-DD-EE-FF")),
            ("zero mac", _descriptor(serial="00:00:00:00:00:00")),
            ("zero bare mac", _descriptor(serial="000000000000")),
            ("ff mac", _descriptor(serial="FF:FF:FF:FF:FF:FF")),
            ("ff bare mac", _descriptor(serial="ffffffffffff")),
        ]
        for label, port in cases:
            with self.subTest(label):
                self.assertIsNone(mosaico.identity(port))


class ProbeTest(unittest.TestCase):
    def test_probe_returns_only_matching_device(self):
        devices = [
            {"device": "/dev/ttyACM0", "mode": "rom",
             "mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S31"},
            {"device": "/dev/ttyACM1", "mode": "application",
             "mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S31"},
        ]
        with mock.patch.object(mosaico, "_devices", return_value=devices):
            self.assertEqual(mosaico.probe("/dev/ttyACM1"), devices[1])
            self.assertIn("error", mosaico.probe("/dev/ttyACM9"))

    def test_probe_rejects_duplicate_real_paths(self):
        devices = [
            {"device": "/dev/ttyACM0", "mode": "rom",
             "mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S31"},
            {"device": "/dev/ttyACM1", "mode": "rom",
             "mac": "aa:bb:cc:dd:ee:ff", "chip": "ESP32-S31"},
        ]
        with mock.patch.object(mosaico, "_devices", return_value=devices), \
                mock.patch.object(
                    mosaico.os.path, "realpath",
                    side_effect=lambda path: "/dev/ttyACM0"):
            self.assertIn("error", mosaico.probe("/dev/ttyACM0"))


class WaitForTest(unittest.TestCase):
    def test_wait_for_accepts_new_port_for_selected_mac(self):
        clock = FakeClock()
        devices = [
            [{"device": "/dev/ttyACM0", "mode": "rom",
              "mac": "11:22:33:44:55:66"}],
            [{"device": "/dev/ttyACM1", "mode": "rom",
              "mac": "aa:bb:cc:dd:ee:ff"}],
        ]
        with _fake_time(clock), \
                mock.patch.object(mosaico, "_devices",
                                  side_effect=devices) as list_devices, \
                mock.patch.object(mosaico.os, "access",
                                  return_value=True) as access:
            port = mosaico.wait_for("aa:bb:cc:dd:ee:ff", "rom", 1.0)
        self.assertEqual(port, "/dev/ttyACM1")
        self.assertEqual(list_devices.call_count, 2)
        access.assert_called_with("/dev/ttyACM1", os.R_OK | os.W_OK)

    def test_wait_for_ignores_wrong_mac_and_mode_until_timeout(self):
        clock = FakeClock()
        devices = [
            {"device": "/dev/ttyACM0", "mode": "rom",
             "mac": "11:22:33:44:55:66"},
            {"device": "/dev/ttyACM1", "mode": "application",
             "mac": "aa:bb:cc:dd:ee:ff"},
        ]
        with _fake_time(clock), \
                mock.patch.object(mosaico, "_devices", return_value=devices), \
                mock.patch.object(mosaico.os, "access",
                                  return_value=True) as access:
            with self.assertRaisesRegex(
                    TimeoutError, "waiting for rom USB port aa:bb:cc:dd:ee:ff"):
                mosaico.wait_for("aa:bb:cc:dd:ee:ff", "rom", 0.5)
        access.assert_not_called()
        self.assertTrue(clock.sleeps)

    def test_wait_for_rejects_duplicate_matching_ports(self):
        clock = FakeClock()
        devices = [
            {"device": "/dev/ttyACM0", "mode": "rom",
             "mac": "aa:bb:cc:dd:ee:ff"},
            {"device": "/dev/ttyACM1", "mode": "rom",
             "mac": "aa:bb:cc:dd:ee:ff"},
        ]
        with _fake_time(clock), \
                mock.patch.object(mosaico, "_devices", return_value=devices), \
                mock.patch.object(mosaico.os, "access",
                                  return_value=True) as access:
            with self.assertRaisesRegex(
                    OSError, "ambiguous USB rom ports for aa:bb:cc:dd:ee:ff"):
                mosaico.wait_for("aa:bb:cc:dd:ee:ff", "rom", 1.0)
        access.assert_not_called()
        self.assertEqual(clock.sleeps, [])

    def test_wait_for_reports_permission_failure_after_timeout(self):
        clock = FakeClock()
        devices = [
            {"device": "/dev/ttyACM0", "mode": "application",
             "mac": "aa:bb:cc:dd:ee:ff"},
        ]
        with _fake_time(clock), \
                mock.patch.object(mosaico, "_devices", return_value=devices), \
                mock.patch.object(mosaico.os, "access",
                                  return_value=False) as access:
            with self.assertRaisesRegex(
                    PermissionError,
                    "serial port /dev/ttyACM0 needs read and write permission"):
                mosaico.wait_for("aa:bb:cc:dd:ee:ff", "application", 0.5)
        access.assert_called_with("/dev/ttyACM0", os.R_OK | os.W_OK)
        self.assertTrue(clock.sleeps)

    def test_wait_for_recovers_from_transient_comports_errors(self):
        clock = FakeClock()
        target = _descriptor(device="/dev/ttyACM2")
        wrong_mac = _descriptor(serial="11:22:33:44:55:66",
                                device="/dev/ttyACM3")
        wrong_mode = _descriptor(pid=0x4001, product="MicroTech ESP-Mosaico",
                                 device="/dev/ttyACM4")
        comports = mock.Mock(side_effect=[
            TypeError("detach"), ValueError("detach"),
            [wrong_mac, wrong_mode], [target],
        ])
        with _fake_time(clock), \
                mock.patch.dict(sys.modules, _list_ports_modules(comports)), \
                mock.patch.object(mosaico.os, "access", return_value=True):
            port = mosaico.wait_for("aa:bb:cc:dd:ee:ff", mosaico.ROM, 2.0)
        self.assertEqual(port, "/dev/ttyACM2")
        self.assertEqual(comports.call_count, 4)

    def test_wait_for_times_out_on_sustained_malformed_scans(self):
        for error in (TypeError("bad scan"), ValueError("bad scan")):
            with self.subTest(error=type(error)):
                clock = FakeClock()
                comports = mock.Mock(side_effect=error)
                with _fake_time(clock), \
                        mock.patch.dict(sys.modules,
                                        _list_ports_modules(comports)):
                    with self.assertRaises(TimeoutError):
                        mosaico.wait_for("aa:bb:cc:dd:ee:ff", mosaico.ROM, 0.5)
                self.assertGreaterEqual(clock.now, 0.5)
                self.assertTrue(clock.sleeps)

    def test_devices_reports_incomplete_descriptor_scans(self):
        for error in (FileNotFoundError(), TypeError("bad scan"), ValueError("bad scan")):
            with self.subTest(error=type(error)):
                comports = mock.Mock(side_effect=error)
                with mock.patch.dict(sys.modules, _list_ports_modules(comports)):
                    with self.assertRaises(mosaico.PortScanError):
                        mosaico._devices()


class ConsoleTest(unittest.TestCase):
    MAC = "aa:bb:cc:dd:ee:ff"
    APP = {"device": "/dev/ttyACM0", "mode": mosaico.APP, "mac": MAC}

    def test_console_validates_application_and_only_opens_serial_on_reset(self):
        never = _serial_module(mock.Mock(side_effect=AssertionError))
        with mock.patch.dict(sys.modules, {"serial": never}), \
                mock.patch.object(mosaico, "probe", return_value=self.APP):
            self.assertEqual(
                mosaico.console("/dev/ttyACM0", reset=False), "/dev/ttyACM0")
        with mock.patch.dict(sys.modules, {"serial": never}), \
                mock.patch.object(
                    mosaico, "probe",
                    return_value={**self.APP, "mode": mosaico.ROM}), \
                self.assertRaisesRegex(OSError, "expected a running"):
            mosaico.console("/dev/ttyACM0", reset=False)

    def test_console_reset_restarts_waits_for_detach_and_returns_new_port(self):
        clock, events = FakeClock(), []
        stale = self.APP
        scans = [[stale, {**stale, "mode": mosaico.ROM}],
                 [{**stale, "mode": mosaico.ROM}]]
        serial = _serial_module(lambda *a, **k: _CaptureSerial(events, None, *a, **k))
        with _fake_time(clock), \
                mock.patch.dict(sys.modules, {"serial": serial}), \
                mock.patch.object(mosaico, "probe", return_value=stale), \
                mock.patch.object(mosaico, "_devices",
                                  side_effect=scans) as scan, \
                mock.patch.object(mosaico, "wait_for",
                                  return_value="/dev/ttyACM9") as wait_for:
            port = mosaico.console("/dev/ttyACM0", reset=True)
        self.assertEqual(port, "/dev/ttyACM9")
        self.assertEqual(events, ["enter", ("write", b"\x1bMT-RESTART\n"), "exit"])
        self.assertEqual(scan.call_count, 2)
        self.assertEqual(wait_for.call_args[0][:2], (self.MAC, mosaico.APP))

    def test_console_reset_times_out_when_application_never_detaches(self):
        clock, events = FakeClock(), []
        serial = _serial_module(lambda *a, **k: _CaptureSerial(events, None, *a, **k))
        with _fake_time(clock), \
                mock.patch.dict(sys.modules, {"serial": serial}), \
                mock.patch.object(mosaico, "probe", return_value=self.APP), \
                mock.patch.object(mosaico, "_devices",
                                  return_value=[self.APP]), \
                mock.patch.object(mosaico, "wait_for") as wait_for:
            with self.assertRaisesRegex(TimeoutError, "did not disconnect"):
                mosaico.console("/dev/ttyACM0", reset=True)
        self.assertEqual(events[-2:], [("write", b"\x1bMT-RESTART\n"), "exit"])
        wait_for.assert_not_called()

    def test_console_reset_failed_scan_is_not_a_detach(self):
        clock, events = FakeClock(), []
        app_desc = _descriptor(pid=0x4001, product="MicroTech ESP-Mosaico",
                               serial=self.MAC.upper())
        comports = mock.Mock(side_effect=[
            TypeError("mid-detach"), [app_desc], [],
        ])
        modules = _list_ports_modules(
            comports, lambda *a, **k: _CaptureSerial(events, None, *a, **k))
        with _fake_time(clock), \
                mock.patch.dict(sys.modules, modules), \
                mock.patch.object(mosaico, "probe", return_value=self.APP), \
                mock.patch.object(mosaico, "wait_for",
                                  return_value="/dev/ttyACM9") as wait_for:
            port = mosaico.console("/dev/ttyACM0", reset=True)
        self.assertEqual(port, "/dev/ttyACM9")
        self.assertEqual(comports.call_count, 3)
        self.assertEqual(events.count(("write", b"\x1bMT-RESTART\n")), 1)
        self.assertEqual(wait_for.call_count, 1)


class _DownloadSerial:
    def __init__(self, events, **kwargs):
        object.__setattr__(self, "events", events)
        object.__setattr__(self, "kwargs", kwargs)
        object.__setattr__(self, "state", {
            "dtr": None, "rts": None, "port": kwargs.get("port")})

    def __setattr__(self, name, value):
        if name in ("dtr", "rts", "port"):
            self.events.append((name, value))
            self.state[name] = value
        else:
            object.__setattr__(self, name, value)

    def open(self):
        self.events.append(("open", self.state["port"]))

    def close(self):
        self.events.append(("close",))


class DownloadTest(unittest.TestCase):
    def test_download_sequences_rts_then_dtr_and_closes(self):
        events = []
        created = []

        def make_serial(**kwargs):
            link = _DownloadSerial(events, **kwargs)
            created.append(link)
            return link

        def fake_sleep(seconds):
            events.append(("sleep", seconds))

        with mock.patch.dict(
                    sys.modules, {"serial": _serial_module(make_serial)}), \
                mock.patch.object(mosaico.time, "sleep",
                                  side_effect=fake_sleep):
            mosaico.download("/dev/ttyACM7")

        self.assertEqual(len(created), 1)
        normalized = [
            ("sleep",) if event[0] == "sleep" else event
            for event in events
        ]
        self.assertEqual(normalized, [
            ("dtr", False),
            ("rts", False),
            ("port", "/dev/ttyACM7"),
            ("open", "/dev/ttyACM7"),
            ("rts", True),
            ("sleep",),
            ("dtr", True),
            ("rts", False),
            ("sleep",),
            ("dtr", False),
            ("close",),
        ])
        sleeps = [event[1] for event in events if event[0] == "sleep"]
        self.assertEqual(len(sleeps), 2)
        self.assertTrue(all(duration > 0 for duration in sleeps))

    def test_download_closes_link_when_open_fails(self):
        events = []

        class FailingSerial(_DownloadSerial):
            def open(self):
                super().open()
                raise OSError("open failed")

        with mock.patch.dict(
                    sys.modules,
                    {"serial": _serial_module(
                        lambda **kwargs: FailingSerial(events, **kwargs))}), \
                mock.patch.object(mosaico.time, "sleep"):
            with self.assertRaises(OSError):
                mosaico.download("/dev/ttyACM7")
        self.assertEqual(events[-1], ("close",))


class _CaptureSerial:
    def __init__(self, events, read_fn, *args, **kwargs):
        self.events = events
        self.read_fn = read_fn
        self.args = args
        self.kwargs = kwargs

    def __enter__(self):
        self.events.append("enter")
        return self

    def __exit__(self, *exc_info):
        self.events.append("exit")
        return False

    def read(self, size):
        return self.read_fn(size)

    def write(self, data):
        self.events.append(("write", data))
        return len(data)


class CaptureTest(unittest.TestCase):
    def _run_capture(self, script, timeout, *, stdout=None, **kwargs):
        clock = FakeClock()
        events = []
        created = []
        calls = [0]

        def read_fn(_size):
            if calls[0] < len(script):
                at, chunk = script[calls[0]]
                clock.now = at
            else:
                clock.now += 2.0
                chunk = b""
            calls[0] += 1
            return chunk

        def make_serial(*args, **kwargs):
            link = _CaptureSerial(events, read_fn, *args, **kwargs)
            created.append(link)
            return link

        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "boot.log"
            with mock.patch.dict(
                        sys.modules,
                        {"serial": _serial_module(make_serial)}), \
                    mock.patch.object(mosaico.time, "monotonic",
                                      clock.monotonic), \
                    mock.patch.object(mosaico.sys, "stdout",
                                      sys.stdout if stdout is None else stdout):
                result = mosaico.capture(
                    "/dev/ttyACM0", output, timeout, **kwargs)
            data = output.read_bytes()
        return data, events, calls[0], created, result

    def test_capture_stops_after_boot_marker_settles(self):
        for marker in (b"runtime ready: ok\r\n",
                       b"runtime startup failed\r\n"):
            with self.subTest(marker=marker):
                data, events, calls, created, _result = self._run_capture([
                    (0.0, b"boot log\r\n"),
                    (0.4, marker),
                    (0.7, b"tail\r\n"),
                    (1.7, b""),
                    (9.0, b"unread\r\n"),
                ], timeout=10.0)
                self.assertEqual(data, b"boot log\r\n" + marker + b"tail\r\n")
                self.assertEqual(calls, 4)
                self.assertEqual(events, ["enter", "exit"])
                self.assertEqual(created[0].args, ("/dev/ttyACM0",))

    def test_capture_writes_partial_data_until_timeout(self):
        data, events, calls, _created, _result = self._run_capture([
            (0.6, b"partial-boot\n"),
            (1.2, b""),
        ], timeout=1.0)
        self.assertEqual(data, b"partial-boot\n")
        self.assertEqual(calls, 2)
        self.assertEqual(events, ["enter", "exit"])

    def test_capture_match_handles_fragmented_utf8_and_crlf_without_boot(self):
        seen = []
        marker = "ready café"
        data, _events, _calls, _created, result = self._run_capture([
            (0.0, b"boot\r\nready caf\xc3"),
            (0.3, b"\xa9\r"),
            (0.4, b"\n"),
            (2.0, b"tail\r\n"),
        ], timeout=1.0, boot=False,
            match=lambda line: seen.append(line) or line == marker)
        self.assertTrue(result)
        self.assertEqual(seen, ["boot", marker])
        self.assertEqual(data, b"boot\r\nready caf\xc3\xa9\r\n")

    def test_capture_match_returns_false_on_timeout_without_boot(self):
        _data, _events, _calls, _created, result = self._run_capture([
            (0.2, b"ordinary line\r\n"),
            (1.2, b""),
        ], timeout=1.0, boot=False, match=lambda _line: False)
        self.assertFalse(result)

    def test_capture_follow_streams_incremental_unicode_and_writes_raw_bytes(self):
        stdout = io.StringIO()
        chunks = [b"caf\xc3", b"\xa9\r\nnext \xff\r\n"]
        data, _events, _calls, _created, _result = self._run_capture([
            (0.0, chunks[0]),
            (0.3, chunks[1]),
            (2.0, b""),
        ], timeout=1.0, boot=False, follow=True, stdout=stdout)
        self.assertEqual(data, b"".join(chunks))
        self.assertEqual(stdout.getvalue(), "café\r\nnext \ufffd\r\n")


class CoredumpTest(unittest.TestCase):
    def test_region_formats_and_last_nor_sector(self):
        for part, expected in [
            ({"offset": "0x10000", "size": "64K"}, (0x10000, 0x10000)),
            ({"offset": "65536", "size": "0x2000"}, (0x10000, 0x2000)),
            ({"offset": "0x100000", "size": "2M"}, (0x100000, 0x200000)),
            ({"offset": "0xfff000", "size": "4096"}, (0xfff000, 4096)),
            ({"offset": "0xffe000", "size": "8K"}, (0xffe000, 8192)),
        ]:
            with self.subTest(part):
                self.assertEqual(mosaico.coredump_region(part), expected)

    def test_region_rejects_invalid_ranges_and_formats(self):
        for part in [{}, {"offset": "0x1000"}, {"offset": "0xzz", "size": "4K"},
                     {"offset": "0x1001", "size": "4K"},
                     {"offset": "0x1000", "size": "0x1800"},
                     {"offset": "-4096", "size": "4K"},
                     {"offset": "0x1000", "size": "0"}, {"offset": "0", "size": "4K"},
                     {"offset": "0xfff000", "size": "8K"}, {"offset": "0x1000000", "size": "4K"}]:
            with self.subTest(part), self.assertRaises(ValueError):
                mosaico.coredump_region(part)

    def test_trim_keeps_declared_image_and_rejects_bad_dumps_unchanged(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "coredump.bin"
            image = (12).to_bytes(4, "little") + b"abcdefgh" + b"\xff" * 20
            path.write_bytes(image)
            mosaico.trim_coredump(path, len(image))
            self.assertEqual(path.read_bytes(), image[:12])
            for data in [b"\xff" * 64, b"\0" * 64,
                         (65).to_bytes(4, "little") + b"x" * 60, image[:32]]:
                path.write_bytes(data)
                with self.subTest(data=data[:4]), self.assertRaises(ValueError):
                    mosaico.trim_coredump(path, 64)
                self.assertEqual(path.read_bytes(), data)


if __name__ == "__main__":
    unittest.main()
