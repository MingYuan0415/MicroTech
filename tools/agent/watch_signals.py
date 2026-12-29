"""Classify ESP-IDF serial log lines into structured watch signals."""

from __future__ import annotations

import re

_ANSI_CSI = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
_TIMESTAMP = re.compile(r"^(?:\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}:\d{2}(?:\.\d+)?)\s+")
_LOG_PREFIX = re.compile(r"^[IEW] \(\d+\) (?:main:\s*|(?=task_wdt:))")

_BOOT = re.compile(
    r"^boot id=([0-9a-fA-F]{1,16}) reason=([A-Z][A-Z0-9_]{0,31}) version=(\S+) "
    r"elf=([0-9a-fA-F]{1,64}) partition=(\S+)$"
)
_TRAP = re.compile(
    r"^lockup cpu=(\d+) trap=(previous|latest) cause=(0x[0-9a-fA-F]+) "
    r"pc=(0x[0-9a-fA-F]+) tval=(0x[0-9a-fA-F]+)$"
)
_DUMP = re.compile(
    r"^stored coredump bytes=(\d+) elf=([0-9a-f]+) task=(\S(?:.*?\S)?) "
    r"pc=(0x[0-9a-fA-F]+)$"
)
_READY = re.compile(r"^runtime ready: mosaico_reference$")

_FAULT_PREFIXES: tuple[tuple[str, str], ...] = (
    ("GURU_MEDITATION", "Guru Meditation Error"),
    ("ASSERT", "assert failed:"),
    ("ABORT", "abort() was called at PC"),
    ("HEAP_CORRUPTION", "CORRUPT HEAP"),
    ("TASK_WDT", "task_wdt: Task watchdog got triggered"),
    ("INT_WDT", "Interrupt wdt timeout"),
    ("BROWNOUT", "Brownout detector was triggered"),
    ("STARTUP_FAILED", "runtime startup failed:"),
    ("PANIC", "panicked:"),
)


def classify(line: str) -> tuple[str, dict[str, str]] | None:
    text = _ANSI_CSI.sub("", line).strip()
    text = _TIMESTAMP.sub("", text)
    text = _LOG_PREFIX.sub("", text).strip()

    m = _BOOT.match(text)
    if m:
        boot_id, reason, version, elf, partition = m.groups()
        return "boot", {"id": boot_id.lower(), "reason": reason, "version": version,
                        "elf": elf.lower(), "partition": partition}
    m = _TRAP.match(text)
    if m:
        return "trap", dict(zip(("cpu", "trap", "cause", "pc", "tval"), m.groups()))
    m = _DUMP.match(text)
    if m:
        return "dump", dict(zip(("bytes", "elf", "task", "pc"), m.groups()))
    if _READY.match(text):
        return "ready", {}

    for reason, prefix in _FAULT_PREFIXES:
        if text.startswith(prefix):
            return "fault", {"reason": reason}
    return None
