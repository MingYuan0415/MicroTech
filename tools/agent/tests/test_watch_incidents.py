from __future__ import annotations

import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from tools.agent import watch_store as ws  # noqa: E402


def boot(boot_id: str = "0123456789abcdef", reason: str = "SW") -> bytes:
    return (f"boot id={boot_id} reason={reason} version=v1 elf=012345678 partition=factory\n").encode()


STORED = b"stored coredump bytes=512 elf=012345678 task=main pc=0x40001000\n"
READY = b"runtime ready: mosaico_reference\n"


class IncidentEdgeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        patcher = patch.dict(os.environ, {"MT_DEVICE_ROOT": str(self.root)})
        patcher.start()
        self.addCleanup(patcher.stop)
        self.now = 100.0
        clock = patch.object(ws.time, "time", side_effect=lambda: self.now)
        clock.start()
        self.addCleanup(clock.stop)
        self.who = ws.owner("x")

    def recorder(self) -> ws.Recorder:
        rec = ws.Recorder(ws.base() / "aa1122334455", self.who)
        self.addCleanup(rec.close)
        return rec

    def pending(self):
        return ws.pending(self.who)

    def test_split_guru_meditation_boundary_has_no_duplicates(self):
        rec = self.recorder()
        rec.feed(b"marker\r\nGuru Medi")
        tail = b"tation Error: core0 panic\r\nnew line\n"
        rec.feed(tail)
        event, = self.pending()
        folder = Path(event["path"])
        self.assertEqual((folder / "before.log").read_bytes(), b"marker\r\n")
        self.assertEqual((folder / "after.log").read_bytes(),
                         b"Guru Meditation Error: core0 panic\r\nnew line\n")

    def test_banner_stored_dump_and_ready_form_one_boot_incident(self):
        rec = self.recorder()
        pre = b"ordinary one\r\nordinary two\n"
        banner = boot("fedcba9876543210", "PANIC")
        rec.feed(pre + banner + STORED + READY)
        event, = self.pending()
        self.assertEqual(event["reason"], "PANIC")
        self.assertEqual(event["boot"]["id"], "fedcba9876543210")
        self.assertEqual(event["stored_dump"], {"bytes": "512", "elf": "012345678",
                                                "task": "main", "pc": "0x40001000"})
        folder = Path(event["path"])
        self.assertEqual((folder / "before.log").read_bytes(), pre)
        self.assertEqual((folder / "after.log").read_bytes(), banner + STORED + READY)

    def save_dump(self, rec, *, elf=b"012345678", size=512):
        payload = (size.to_bytes(4, "little") + elf).ljust(size, b"\0")
        raw = self.root / "capture.raw"
        raw.write_bytes(payload)
        path = ws.save_dump(rec.device, {"session": rec.session.name,
                                         "boot": rec.boot, "dump": rec.dump}, raw)
        self.assertEqual(path.read_bytes(), payload)
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        return path

    def test_attach_only_matching_panic_dump_and_never_replace_evidence(self):
        rec = self.recorder()
        rec.feed(boot(reason="PANIC") + STORED + READY)
        event, = self.pending()
        self.assertEqual(event["dump_status"], "matches_panic")
        self.assertEqual(self.save_dump(rec, size=128).parent, rec.session)
        self.assertEqual(self.save_dump(rec, elf=b"111222333").parent, rec.session)
        self.assertEqual(self.save_dump(rec), Path(event["path"]) / "dump.raw")
        self.assertEqual(self.save_dump(rec).parent, rec.session)

    def test_different_image_or_previously_seen_summary_is_historical(self):
        rec = self.recorder()
        rec.feed(boot(reason="POWERON") + STORED + READY)
        self.assertEqual(rec.dump_status, "historical")
        rec.feed(boot("2222222222222222", "PANIC") + STORED + READY)
        self.assertEqual(rec.dump_status, "previously_seen")
        self.assertEqual(self.save_dump(rec).parent, rec.session)
        rec.feed(boot("3333333333333333", "PANIC") + STORED.replace(b"012345678", b"111222333"))
        self.assertEqual(rec.dump_status, "different_image")
        self.assertEqual(self.save_dump(rec, elf=b"111222333").parent, rec.session)

    def test_planned_reconnect_without_banner_stays_quiet_until_unsolicited_boot(self):
        rec = self.recorder()
        rec.feed(boot(reason="SW"))
        rec.disconnected()
        self.now += 2
        rec.connected()
        rec.feed(b"ordinary output after reconnect\n")
        self.now += 20
        rec.tick()
        self.assertEqual(self.pending(), [])
        rec.feed(boot("1111222233334444", "SW"))
        self.assertEqual([e["reason"] for e in self.pending()], ["SW"])

    def test_disconnect_context_and_delayed_reconnect_capture_panic(self):
        rec = self.recorder()
        self.now = 100
        rec.feed(b"marker before disconnect\n")
        self.now = 215
        rec.disconnected()
        self.now = 226
        rec.tick()
        rec.tick()
        event, = self.pending()
        self.assertEqual(event["reason"], "DISCONNECTED")
        self.assertIn(b"marker before disconnect", (Path(event["path"]) / "before.log").read_bytes())
        self.now = 401
        rec.tick()
        rec.connected()
        banner = boot("aaaabbbbccccdddd", "PANIC")
        rec.feed(banner + READY)
        alerts = self.pending()
        self.assertEqual([(e["id"], e["reason"]) for e in alerts], [(event["id"], "PANIC")])
        self.assertEqual(alerts[0]["boot"]["id"], "aaaabbbbccccdddd")
        self.assertIn(banner, (Path(event["path"]) / "after.log").read_bytes())

    def test_late_boot_preserves_diagnostics_without_extending_the_entire_tail(self):
        rec = self.recorder()
        rec.feed(b"abort() was called at PC 0x4\n")
        self.now += ws.POST_SECONDS + 1
        rec.tick()
        rec.feed(b"unrelated\nboot id=")
        rec.feed(boot(reason="PANIC")[8:] + STORED)
        rec.feed(READY)
        event, = self.pending()
        after = (Path(event["path"]) / "after.log").read_bytes()
        self.assertEqual(after, b"abort() was called at PC 0x4\n" + boot(reason="PANIC") + STORED + READY)

    def test_failed_flash_disconnect_enriches_and_short_planned_gap_is_quiet(self):
        rec = self.recorder()
        rec.begin("flash")
        rec.disconnected()
        self.now += 12
        rec.tick()
        event, = self.pending()
        self.assertEqual((event["reason"], event["operation"]), ("DISCONNECTED", "flash"))
        rec.finish(False)
        rec.connected()
        rec.feed(boot("9999888877776666", "POWERON"))
        alerts = self.pending()
        self.assertEqual(len(alerts), 1)
        self.assertEqual(alerts[0]["id"], event["id"])
        self.assertEqual(alerts[0]["boot"]["id"], "9999888877776666")

        rec.begin("flash")
        rec.disconnected()
        self.now += 2
        rec.connected()
        rec.finish(True)
        rec.feed(boot("5555666677778888", "POWERON"))
        self.assertEqual(len(self.pending()), 1)
