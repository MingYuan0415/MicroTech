from __future__ import annotations

import json
import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from tools.agent import watch_store as ws  # noqa: E402


def boot(boot_id: str = "a1", reason: str = "SW") -> bytes:
    return (f"boot id={boot_id} reason={reason} version=v1 elf=abcdef partition=factory\n").encode()


def trap(cpu: int = 0, kind: str = "latest") -> bytes:
    return (f"lockup cpu={cpu} trap={kind} cause=0x2 pc=0x40001234 tval=0x0\n").encode()


class RecorderTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        patcher = patch.dict(os.environ, {"MT_DEVICE_ROOT": str(self.root)})
        patcher.start()
        self.addCleanup(patcher.stop)

    def recorder(self, who: str = "x", device: str = "aa1122334455") -> ws.Recorder:
        rec = ws.Recorder(ws.base() / device, ws.owner(who))
        self.addCleanup(rec.close)
        return rec

    def test_partial_unicode_ansi_and_close_flush(self):
        rec = self.recorder()
        first = b"\x1b[31mpanicked: caf\xc3"
        rec.feed(first)
        self.assertEqual(ws.pending(ws.owner("x")), [])
        rec.feed(b"\xa9 boom\x1b[0m")
        self.assertEqual(ws.pending(ws.owner("x")), [])
        rec.feed(b"\n")
        alerts = ws.pending(ws.owner("x"))
        self.assertEqual([(a["id"], a["reason"]) for a in alerts], [(1, "PANIC")])
        rec.feed(b"runtime ready: mosaico_reference\n")
        # The completed tail without a newline is classified during close.
        rec.feed(b"assert failed: split-tail")
        rec.close()
        self.assertEqual([a["reason"] for a in ws.pending(ws.owner("x"))], ["PANIC", "ASSERT"])
        raw = rec.path.read_bytes()
        self.assertEqual(raw, first + b"\xa9 boom\x1b[0m\nruntime ready: mosaico_reference\nassert failed: split-tail")

    def test_boot_disconnect_cpu_lockup_traps_ready_and_raw_logs(self):
        rec = self.recorder()
        who = ws.owner("x")
        pre = b"ordinary output\r\n" + boot("b1", "SW")
        rec.feed(pre)
        panic = b"Guru Meditation Error: Core 0 panic\r\n"
        rec.feed(panic)
        rec.disconnected()
        reboot = boot("b2", "CPU_LOCKUP")
        rec.feed(reboot)
        first_trap = trap(1, "previous")
        rec.feed(first_trap)
        rec.feed(trap(0, "latest"))
        rec.feed(b"post-lockup tail\n")
        rec.feed(b"runtime ready: mosaico_reference\n")

        alerts = ws.pending(who)
        self.assertEqual(len(alerts), 1)
        event = alerts[0]
        self.assertEqual(event["reason"], "CPU_LOCKUP")
        self.assertEqual(event["previous"], {
            "id": "b1", "reason": "SW", "version": "v1",
            "elf": "abcdef", "partition": "factory",
        })
        self.assertEqual(event["boot"]["id"], "b2")
        self.assertEqual(len(event["traps"]), 2)
        self.assertEqual([t["trap"] for t in event["traps"]], ["previous", "latest"])
        folder = Path(event["path"])
        self.assertEqual((folder / "before.log").read_bytes(), pre)
        expected_after = (panic + reboot + first_trap + trap(0, "latest") +
                          b"post-lockup tail\nruntime ready: mosaico_reference\n")
        self.assertEqual((folder / "after.log").read_bytes(), expected_after)
        self.assertEqual(stat.S_IMODE(rec.path.stat().st_mode), 0o600)
        rec.close()
        self.assertEqual(ws.pending(who)[0]["id"], event["id"])

    def test_separate_fault_after_ready_and_persisted_owner_isolation_and_ack(self):
        rec = self.recorder("x")
        rec.feed(b"panicked: one\n")
        rec.feed(b"runtime ready: mosaico_reference\n")
        rec.feed(b"abort() was called at PC 0x4000\n")
        rec.feed(b"unterminated fault: Guru Meditation Error")
        rec.close()

        own_alerts = ws.pending(ws.owner("x"))
        self.assertEqual([a["reason"] for a in own_alerts], ["PANIC", "ABORT"])
        self.assertEqual([a["id"] for a in own_alerts], [1, 2])
        self.assertEqual(ws.pending(ws.owner("y")), [])
        events_file = rec.session / "events.jsonl"
        persisted = [json.loads(line) for line in events_file.read_text().splitlines()]
        self.assertEqual([e["id"] for e in persisted], [1, 2])

        ws.acknowledge(ws.owner("x"), own_alerts[0])
        self.assertEqual([a["id"] for a in ws.pending(ws.owner("x"))], [2])
        self.assertTrue((Path(own_alerts[0]["path"]) / "incident.json").is_file())

    def test_cold_poweron_and_stale_dump_are_quiet(self):
        rec = self.recorder()
        rec.feed(b"stored coredump bytes=512 elf=abcdef task=main pc=0x40001000\n")
        rec.feed(boot("c0", "POWERON"))
        rec.feed(b"stored coredump bytes=512 elf=abcdef task=main pc=0x40001000\n")
        self.assertEqual(ws.pending(ws.owner("x")), [])

    def test_expected_operations_and_abnormal_exception(self):
        rec = self.recorder()
        for boot_id, op, reason in (("b2", "reset", "SW"), ("f2", "flash", "USB"), ("c2", "crash", "POWERON")):
            rec.begin(op)
            rec.finish(True)
            rec.feed(boot(boot_id, reason))
        self.assertEqual(ws.pending(ws.owner("x")), [])

        rec.begin("flash")
        rec.feed(b"Brownout detector was triggered\n")
        alerts = ws.pending(ws.owner("x"))
        self.assertEqual(len(alerts), 1)
        self.assertEqual(alerts[0]["operation"], "flash")
        rec.finish(False)

        # An abnormal reset reason is not hidden by expect_boot=True.
        rec.begin("reset")
        rec.finish(True)
        rec.feed(boot("d9", "BROWNOUT"))
        reasons = [a["reason"] for a in ws.pending(ws.owner("x"))]
        self.assertIn("BROWNOUT", reasons)

    def test_history_slicing_rotation_bounds_and_retention(self):
        device = ws.base() / "aa1122334455"
        with patch.object(ws, "SEGMENT_BYTES", 50), patch.object(ws, "MAX_BYTES", 1000):
            rec = self.recorder()
            with patch.object(ws.time, "time", return_value=100.0):
                rec.feed(b"A" * 30)
            with patch.object(ws.time, "time", return_value=200.0):
                rec.feed(b"B" * 30)  # crosses 50: rotates before this chunk
            with patch.object(ws.time, "time", return_value=300.0):
                rec.feed(b"C" * 10)
            seg0, seg1 = ws.segment(rec.session, 0), ws.segment(rec.session, 1)
            # Inclusive start, exclusive cursor offset; boundary values in bytes.
            self.assertEqual(list(ws.history(device, 200.0)), [b"B" * 30, b"C" * 10])
            self.assertEqual(list(ws.history(device, 200.0, (rec.session, 1, 30))), [b"B" * 30])
            self.assertEqual(list(ws.history(device, 200.0, (rec.session, 1, 0))), [])
            self.assertEqual(list(ws.history(device, 300.0)), [b"C" * 10])
            self.assertEqual(list(ws.history(device, 300.01)), [])
            rec.close()

            # Small retention cap: after enough rotations oldest segment is pruned.
            with patch.object(ws, "MAX_BYTES", 60):
                rec2 = self.recorder()
                rec2.feed(b"x" * 30)
                rec2.feed(b"y" * 30)
                rec2.feed(b"z" * 30)
                self.assertFalse(seg0.exists())
                self.assertFalse(seg0.with_suffix(".log.idx").exists())
                self.assertTrue(ws.segment(rec2.session, rec2.index).exists())

    def test_monotonic_ids_across_sessions(self):
        first = self.recorder()
        first.feed(b"assert failed: first\n")
        first.close()
        second = self.recorder()
        self.assertNotEqual(second.session, first.session)
        second.feed(b"assert failed: second\n")
        second.close()
        alerts = ws.pending(ws.owner("x"))
        self.assertEqual([a["id"] for a in alerts], [1, 2])
