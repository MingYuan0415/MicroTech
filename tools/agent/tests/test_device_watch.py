"""Exercise the real watch socket, file cursors, and serial reader on Linux PTYs."""

from __future__ import annotations

import os
import select
import sys
import tempfile
import threading
import time
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.agent import device_watch as dw, mosaico, watch_store as store

try:
    import serial
except ImportError:
    serial = None


def banner(number, reason="SW"):
    return (f"I (50) main: boot id={number:016x} reason={reason} version=test "
            "elf=abcdef012 partition=factory\r\n").encode()


@unittest.skipUnless(sys.platform.startswith("linux") and serial, "Linux and pyserial required")
class WatchServiceTests(unittest.TestCase):
    def setUp(self):
        root = tempfile.TemporaryDirectory()
        self.addCleanup(root.cleanup)
        self.patch(mock.patch.dict(os.environ, {"MT_DEVICE_ROOT": root.name}))
        self.mac = f"aa:bb:cc:dd:{os.getpid() % 256:02x}:17"
        self.device = store.directory(store.base() / self.mac.replace(":", ""))
        self.who = store.owner("pty")
        self.ports = []
        self.fds = set()
        self.addCleanup(self.close_fds)
        self.patch(mock.patch.object(mosaico, "_devices", side_effect=lambda: list(self.ports)))
        self.patch(mock.patch.object(dw, "Reattacher")).return_value.poll.return_value = None
        self.connect()
        self.watch = dw.Watch(self.mac, self.port, self.who)
        self.client = dw.Client(self.device, self.who)
        self.ready = threading.Event()
        self.errors = []
        self.worker = threading.Thread(target=self.serve, daemon=True)
        self.worker.start()
        self.addCleanup(self.stop)
        self.assertTrue(self.ready.wait(3), "watch never started")
        self.assertFalse(self.errors)

    def patch(self, target):
        obj = target.start()
        self.addCleanup(target.stop)
        return obj

    def serve(self):
        try:
            self.watch.serve(self.ready.set)
        except Exception as exc:
            self.errors.append(exc)
            self.ready.set()

    def stop(self):
        if self.worker.is_alive():
            self.client.request("stop")
        self.worker.join(3)
        self.assertFalse(self.worker.is_alive())
        self.assertFalse(self.errors)
        self.assertFalse((self.device / dw.CONTROL).exists())
        self.assertFalse(store.read_json(self.device / "state.json")["running"])

    def close_fds(self):
        for fd in self.fds:
            os.close(fd)

    def connect(self, mode=mosaico.APP):
        self.master, slave = os.openpty()
        self.fds.update((self.master, slave))
        self.port = os.ttyname(slave)
        self.ports = [{"device": self.port, "mode": mode, "mac": self.mac, "chip": "ESP32-S31"}]

    def disconnect(self):
        self.ports = []
        os.close(self.master)
        self.fds.remove(self.master)
        self.wait_for(lambda: self.client.request()["mode"] == "disconnected")

    def wait_for(self, check):
        end = time.monotonic() + 3
        while time.monotonic() < end:
            if check():
                return
            time.sleep(0.01)
        self.fail(f"watch did not reach expected state, errors: {self.errors}")

    def send(self, data):
        cursor = self.client.request()
        os.write(self.master, data)

        def delivered():
            state = self.client.request()
            return (state["index"], state["offset"]) >= (cursor["index"], cursor["offset"] + len(data))

        self.wait_for(delivered)

    def test_single_reader_independent_tails_and_session_ownership(self):
        with self.assertRaises(OSError):
            dw.Watch(self.mac, self.port, self.who).serve(self.fail)
        with self.assertRaises(OSError):
            serial.Serial(self.port, exclusive=True).close()
        with self.assertRaisesRegex(ValueError, "different session"):
            dw.find(self.port, who=store.owner("elsewhere"))
        other = dw.Client(self.device, store.owner("elsewhere"))
        with self.assertRaisesRegex(OSError, "different session"):
            other.request("stop")
        cursor = self.client.request()
        first, second = (self.client.chunks(cursor, 3) for _ in range(2))
        self.addCleanup(first.close)
        self.addCleanup(second.close)
        self.send(b"one\n")
        self.assertEqual(next(first), b"one\n")
        self.send(b"two\n")
        self.assertEqual(next(first), b"two\n")
        self.assertEqual(next(second), b"one\ntwo\n")

    def test_abandoned_flash_recovers_reader_and_drops_expectation(self):
        self.send(banner(1))
        with self.assertRaisesRegex(RuntimeError, "interrupted"):
            with self.client.claim("flash") as handle:
                self.assertEqual(handle["operation"], "flash")
                with serial.Serial(self.port, exclusive=True):
                    with self.assertRaisesRegex(OSError, "already in progress"):
                        with self.client.claim("crash"):
                            self.fail()
                    with self.assertRaisesRegex(OSError, "already in progress"):
                        self.client.request("reset")
                raise RuntimeError("interrupted")
        self.wait_for(lambda: self.watch.link is not None)
        self.send(banner(2, "POWERON"))
        self.assertEqual([e["reason"] for e in store.pending(self.who)], ["POWERON"])

    def test_flash_tracks_absence_and_rom_without_opening_it(self):
        self.patch(mock.patch.object(store, "DISCONNECT_SECONDS", 0.1))
        with self.client.claim("flash") as cursor:
            self.disconnect()
            self.wait_for(lambda: store.pending(self.who))
            event, = store.pending(self.who)
            self.assertEqual((event["reason"], event["operation"]), ("DISCONNECTED", "flash"))
            self.connect(mosaico.ROM)
            self.wait_for(lambda: self.client.request()["mode"] == mosaico.ROM)
            self.assertIsNone(self.watch.link)
            with serial.Serial(self.port, exclusive=True):
                self.assertEqual(self.client.request()["operation"], "flash")
            self.connect()
        self.wait_for(lambda: self.watch.link is not None)
        self.send(banner(3, "POWERON"))
        self.assertEqual(store.pending(self.who)[0]["boot"]["reason"], "POWERON")
        chunks = self.client.chunks(cursor, 2)
        self.addCleanup(chunks.close)
        self.assertEqual(next(chunks), banner(3, "POWERON"))

    def test_reset_captures_shutdown_and_returns_fresh_boot_cursor(self):
        self.send(banner(1))
        old = self.port
        with ThreadPoolExecutor(max_workers=1) as pool:
            result = pool.submit(self.client.request, "reset")
            self.assertTrue(select.select([self.master], [], [], 2)[0])
            self.assertEqual(os.read(self.master, 30), b"\x1bMT-RESTART\n")
            self.send(b"final marker\r\nGuru Meditation Error: during shutdown\r\n")
            self.disconnect()
            self.connect()
            self.assertNotEqual(old, self.port)
            cursor = result.result(timeout=3)
        self.assertEqual(cursor["port"], self.port)
        new = banner(2, "PANIC") + b"runtime ready: mosaico_reference\r\n"
        self.send(new)
        chunks = self.client.chunks(cursor, 2)
        self.addCleanup(chunks.close)
        self.assertEqual(next(chunks), new)
        event, = store.pending(self.who)
        self.assertEqual((event["reason"], event["operation"]), ("PANIC", "reset"))
        folder = Path(event["path"])
        self.assertIn(b"final marker", (folder / "before.log").read_bytes())
        self.assertIn(b"Guru Meditation", (folder / "after.log").read_bytes())

    def test_restart_refused_keeps_reading(self):
        self.patch(mock.patch.object(dw, "RESET_DETACH_SECONDS", 0.1))
        with self.assertRaisesRegex(OSError, "did not disconnect"):
            self.client.request("reset")
        self.assertEqual(self.client.request()["operation"], "")
        self.send(b"still connected\n")
        self.assertEqual(store.pending(self.who), [])

    def test_ignores_other_mac_then_accepts_reenumeration(self):
        self.send(banner(1))
        self.disconnect()
        self.connect()
        self.ports[0]["mac"] = "aa:11:22:33:44:55"
        self.assertIsNone(dw.find(self.port, who=self.who))
        with serial.Serial(self.port, exclusive=True):
            time.sleep(0.4)
            self.assertEqual(self.client.request()["mode"], "disconnected")
        self.ports[0]["mac"] = self.mac
        self.wait_for(lambda: self.client.request()["mode"] == mosaico.APP)
        self.send(banner(2, "CPU_LOCKUP"))
        self.assertEqual([e["reason"] for e in store.pending(self.who)], ["CPU_LOCKUP"])

    def test_another_board_at_the_old_path_cannot_bypass_watch_ownership(self):
        self.ports[0]["mac"] = "aa:bb:cc:dd:ee:ff"
        with self.assertRaisesRegex(ValueError, "another Mosaico"):
            dw.find(self.port, who=self.who)
        with self.assertRaisesRegex(OSError, "device changed"):
            with self.client.claim("flash"):
                self.fail()

    def test_permission_loss_is_visible_until_read_write_access_returns(self):
        self.disconnect()
        access = os.access
        with mock.patch.object(os, "access", side_effect=lambda p, m: p != self.port and access(p, m)):
            self.connect()
            self.wait_for(lambda: "read/write" in self.client.request()["error"])
            self.assertIsNone(self.watch.link)
        self.wait_for(lambda: self.client.request()["mode"] == mosaico.APP)
        self.assertEqual(self.client.request()["error"], "")
        self.send(b"logs resumed\n")
        self.assertEqual(store.pending(self.who), [])

    def test_history_joins_live_tail_once_across_rotation(self):
        self.patch(mock.patch.object(store, "SEGMENT_BYTES", 12))
        self.send(b"old\n")
        cursor = self.client.request()
        self.send(b"new\n")
        self.send(b"new segment\n")
        until = self.device / "sessions" / cursor["session"], cursor["index"], cursor["offset"]
        self.assertEqual(b"".join(store.history(self.device, 0, until)), b"old\n")
        chunks = self.client.chunks(cursor, 2)
        self.addCleanup(chunks.close)
        self.assertEqual(next(chunks), b"new\n")
        self.assertEqual(next(chunks), b"new segment\n")

    def test_defers_stop_until_rom_client_returns(self):
        with self.client.claim("crash"):
            self.assertEqual(self.client.request("stop")["operation"], "crash")
            self.assertTrue(self.worker.is_alive())
        self.worker.join(2)
        self.assertFalse(self.worker.is_alive())

    def test_expired_lease_releases_device(self):
        os.utime(self.device / "lease", (1, 1))
        self.worker.join(2)
        self.assertFalse(self.worker.is_alive())
        with serial.Serial(self.port, exclusive=True):
            self.assertIsNone(dw.find(self.port, who=self.who))


class LeaseTests(unittest.TestCase):
    def test_long_commands_renew_only_their_own_watch(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ, {"MT_DEVICE_ROOT": tmp}), \
                mock.patch.object(dw, "LEASE_SECONDS", 0.3):
            leases = []
            for name, who in (("1" * 12, "mine"), ("2" * 12, "other")):
                device = store.directory(Path(tmp) / name)
                store.write_json(device / "state.json", {"running": True, "owner": who})
                leases.append(device / "lease")
                leases[-1].touch()
                os.utime(leases[-1], (1, 1))
            with dw.command_lease("mine"):
                self.assertGreater(leases[0].stat().st_mtime, 1)
                os.utime(leases[0], (1, 1))
                deadline = time.monotonic() + 2
                while leases[0].stat().st_mtime == 1 and time.monotonic() < deadline:
                    time.sleep(0.01)
                self.assertGreater(leases[0].stat().st_mtime, 1)
                self.assertEqual(leases[1].stat().st_mtime, 1)

    def test_dead_pid_does_not_block_new_commands(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.dict(os.environ, {"MT_DEVICE_ROOT": tmp}):
            device = store.directory(Path(tmp) / ("1" * 12))
            store.write_json(device / "state.json", {"running": True, "owner": "mine", "pid": 123})
            with mock.patch.object(os, "kill", side_effect=ProcessLookupError):
                self.assertIsNone(dw.find(who="mine"))


if __name__ == "__main__":
    unittest.main()
