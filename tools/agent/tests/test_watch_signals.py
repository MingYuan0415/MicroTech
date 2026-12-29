from __future__ import annotations

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))

from tools.agent.watch_signals import classify


class ClassifyTests(unittest.TestCase):
    def test_boot(self):
        self.assertEqual(
            classify("boot id=4988388809875399 reason=PANIC version=v1-dirty elf=872912ad6 partition=factory"),
            ("boot", {"id": "4988388809875399", "reason": "PANIC", "version": "v1-dirty", "elf": "872912ad6", "partition": "factory"}),
        )

    def test_trap_variants(self):
        for state in ("previous", "latest"):
            self.assertEqual(
                classify(f"lockup cpu=0 trap={state} cause=0x1 pc=0x50001234 tval=0x50001234"),
                ("trap", {"cpu": "0", "trap": state, "cause": "0x1", "pc": "0x50001234", "tval": "0x50001234"}),
            )

    def test_dump_task_spaces(self):
        self.assertEqual(
            classify("stored coredump bytes=26304 elf=872912ad6 task=mt hw run pc=0x2f01ab02"),
            ("dump", {"bytes": "26304", "elf": "872912ad6", "task": "mt hw run", "pc": "0x2f01ab02"}),
        )

    def test_ready_and_faults(self):
        self.assertEqual(classify("runtime ready: mosaico_reference"), ("ready", {}))
        cases = [
            ("Guru Meditation Error: Core 0", "GURU_MEDITATION"),
            ("assert failed: x.c:1 (a)", "ASSERT"),
            ("abort() was called at PC 0x4000", "ABORT"),
            ("CORRUPT HEAP: bad head", "HEAP_CORRUPTION"),
            ("task_wdt: Task watchdog got triggered. The following tasks", "TASK_WDT"),
            ("E (542) task_wdt: Task watchdog got triggered.", "TASK_WDT"),
            ("E (2819) main: runtime startup failed: ESP_FAIL", "STARTUP_FAILED"),
            ("Interrupt wdt timeout on CPU0", "INT_WDT"),
            ("Brownout detector was triggered", "BROWNOUT"),
            ("runtime startup failed: bad elf", "STARTUP_FAILED"),
            ("panicked: custom message", "PANIC"),
        ]
        for line, reason in cases:
            self.assertEqual(classify(line), ("fault", {"reason": reason}))

    def test_prefix_timestamp_ansi_crlf(self):
        line = "\x1b[31m2026-12-29 10:11:12.123 W (123) main: runtime ready: mosaico_reference\x1b[0m\r\n"
        self.assertEqual(classify(line), ("ready", {}))

    def test_malformed_and_false_positives(self):
        bad = [
            "stored coredump unavailable",
            "Backtrace: 0x40080000:0x3ffb0000",
            "E (123) app: something failed",
            "E (123) app: Guru Meditation Error: Core 0",
            "I (123) app: boot id=abc reason=PANIC version=v1 elf=abc partition=factory",
            "how to panic prevention works",
            "boot id=XYZ reason=PANIC version=v1 elf=abc partition=factory",
            "boot id=abc reason=panic version=v1 elf=abc partition=factory trailing",
            "lockup cpu=0 trap=old cause=0x1 pc=0x1 tval=0x2",
            "runtime ready: other",
        ]
        for line in bad:
            self.assertIsNone(classify(line), line)


if __name__ == "__main__":
    unittest.main()
