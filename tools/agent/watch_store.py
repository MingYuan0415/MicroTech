"""Private per-device capture files and a session-scoped durable incident inbox."""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import tempfile
import time
from collections import deque
from pathlib import Path

from tools.agent.watch_signals import classify

ROOT = Path(__file__).resolve().parents[2]
NORMAL_REASONS = {"POWERON", "USB", "SW", "EXT", "JTAG", "DEEPSLEEP"}
SEGMENT_BYTES = 16 * 1024 * 1024
MAX_BYTES = 256 * 1024 * 1024
PRE_SECONDS = 120
POST_SECONDS = 60
DISCONNECT_SECONDS = 10
DEVICE_KEY = re.compile(r"[a-f0-9]{12}")


def base() -> Path:
    return Path(os.environ.get("MT_DEVICE_ROOT", ROOT / ".cache/agent/devices")).resolve()


def owner(session: str | None = None) -> str:
    identity = session or os.getenv("CODEX_THREAD_ID") or os.getenv("CODEX_SESSION_ID") or "terminal"
    return hashlib.sha256(identity.encode()).hexdigest()[:32]


def directory(path: Path) -> Path:
    path.mkdir(mode=0o700, parents=True, exist_ok=True)
    return path


def private(path: Path, mode: str = "ab"):
    return open(path, mode, buffering=0, opener=lambda name, flags: os.open(name, flags, 0o600))


def read_json(path: Path) -> dict:
    try:
        data = json.loads(path.read_bytes())
        return data if isinstance(data, dict) else {}
    except (FileNotFoundError, ValueError):
        return {}


def write_json(path: Path, data: dict) -> None:
    """Readers (including hooks) must never observe a partial state file."""
    fd, name = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd, "w") as out:
            json.dump(data, out, separators=(",", ":"))
        os.replace(name, path)
    finally:
        with contextlib.suppress(FileNotFoundError):
            os.unlink(name)


def append(path: Path, data: dict) -> None:
    with private(path) as out:
        out.write(json.dumps(data, separators=(",", ":")).encode() + b"\n")


def pending(who: str, device: str | None = None) -> list[dict]:
    alerts = []
    for item in (base() / "inbox" / who).glob("*-*"):
        key, _, number = item.name.partition("-")
        if (device and key != device) or not DEVICE_KEY.fullmatch(key) or not number.isdigit():
            continue
        folder = base() / key / "incidents" / number
        event = read_json(folder / "incident.json")
        if event and item.exists():
            alerts.append(dict(event, path=str(folder), device=key, id=int(number)))
    return sorted(alerts, key=lambda e: e["time"])


def acknowledge(who: str, event: dict) -> None:
    marker = base() / "inbox" / who / f"{event['device']}-{event['id']}"
    marker.unlink()


def segment(session: Path, index: int) -> Path:
    return session / ("serial.log" if index == 0 else f"serial.log.{index:06}")


def history(device: Path, start: float, until: tuple[Path, int, int] | None = None):
    """Iterate timestamped raw chunks. An exclusive end cursor joins a live tail."""
    for session in sorted((device / "sessions").glob("*")):
        if until and session.name > until[0].name:
            break
        for path in sorted(session.glob("serial.log*")):
            if path.name.endswith(".idx"):
                continue
            index = 0 if path.name == "serial.log" else int(path.suffix[1:])
            if until and session == until[0] and index > until[1]:
                return
            with contextlib.suppress(FileNotFoundError):
                if path.stat().st_mtime < start:
                    continue
                with path.open("rb") as raw, path.with_suffix(path.suffix + ".idx").open("rb") as idx:
                    for row in idx:
                        if not row.endswith(b"\n"):
                            break
                        at, offset, count = json.loads(row)
                        if until and session == until[0] and index == until[1] and offset >= until[2]:
                            return
                        if at >= start:
                            raw.seek(offset)
                            yield raw.read(count)


class Recorder:
    """One writer per device. All incoming bytes are persisted before classification."""

    def __init__(self, device: Path, who: str):
        self.device = directory(device)
        self.inbox = directory(directory(base() / "inbox") / who)
        self.session = directory(directory(device / "sessions") / str(time.time_ns()))
        self.incidents = directory(device / "incidents")
        self.number = max((int(p.name) for p in self.incidents.iterdir() if p.name.isdigit()), default=0)
        self.timeline = self.session / "timeline.jsonl"
        self.index = -1
        self.offset = 0
        self.recorded = 0
        self.completed = deque(p for p in sorted(device.glob("sessions/*/serial.log*"))
                               if not p.name.endswith(".idx"))
        self.retained = sum(p.stat().st_size for p in self.completed)
        self.recent = deque()
        self.partial = b""
        self.next_uptime = 0.0
        self.boot: dict = {}
        self.dump: dict = {}
        self.previous_dump: dict = {}
        self.dump_status = ""
        self.expected = ""
        self.expected_until = 0.0
        self.operation = ""
        self.gap: float | None = None
        self.rejoined = False
        self.active: dict | None = None
        self.tails: dict[Path, float] = {}
        self._rotate()
        self.note("started")

    def _rotate(self):
        if self.index >= 0:
            self.raw.close()
            self.idx.close()
            self.completed.append(self.path)
        self.index += 1
        self.offset = 0
        self.path = segment(self.session, self.index)
        self.raw = private(self.path, "xb")
        self.idx = private(self.path.with_suffix(self.path.suffix + ".idx"), "xb")

    def _prune(self):
        while self.retained > MAX_BYTES and self.completed:
            path = self.completed.popleft()
            self.retained -= path.stat().st_size
            path.unlink()
            path.with_suffix(path.suffix + ".idx").unlink(missing_ok=True)

    def note(self, kind: str, **details):
        append(self.timeline, {"time": time.time(), "kind": kind, "segment": self.index,
                               "offset": self.offset, **details})

    def _save(self, event: dict):
        write_json(self.incidents / str(event["id"]) / "incident.json", event)

    def _snapshot(self, folder: Path, at: float, suffix: int):
        # Split at the first byte of the triggering line. A CDC read may contain
        # both the last pre-fault marker and a panic, or just half the panic.
        boundary = self.recorded - suffix
        source = None
        with (private(folder / "before.log", "xb") as before,
              private(folder / "after.log", "xb") as after,
              contextlib.ExitStack() as files):
            for timestamp, path, offset, size, position in self.recent:
                if timestamp < at - PRE_SECONDS:
                    continue
                if source != path:
                    source = path
                    raw = files.enter_context(path.open("rb")) if path.exists() else None
                if raw:
                    raw.seek(offset)
                    data = raw.read(size)
                    cut = max(0, min(size, boundary - position))
                    if cut:
                        before.write(data[:cut])
                    if cut < size:
                        after.write(data[cut:])

    def _report(self, reason: str, now: float, suffix: int = 0, *, boot: dict | None = None):
        event = self.active
        if event is None:
            self.number += 1
            folder = directory(self.incidents / str(self.number))
            event = {"id": self.number, "time": now, "session": self.session.name,
                     "reason": reason, "operation": self.operation or self.expected or "idle",
                     "previous": self.boot, "boot": boot or {}, "traps": []}
            self.active = event
            self._snapshot(folder, now, suffix)
            self.tails[folder] = now + POST_SECONDS
            self._save(event)
            append(self.session / "events.jsonl", event)
            self.note("alert", id=self.number, reason=reason)
            private(self.inbox / f"{self.device.name}-{self.number}", "xb").close()
        elif (boot and reason not in NORMAL_REASONS) or event["reason"] == "DISCONNECTED":
            event["reason"] = reason
            if boot:
                event["boot"] = boot
            self._save(event)
        return event

    def disconnected(self):
        if self.gap is not None:
            return
        self._flush_partial()
        self.gap = time.time()
        self.note("disconnected", operation=self.operation)

    def connected(self):
        if self.gap is not None:
            self.rejoined = True
            self.gap = None
            if self.active:
                folder = self.incidents / str(self.active["id"])
                self.tails[folder] = time.time() + POST_SECONDS

    def begin(self, name: str):
        if name != "reset":
            self._flush_partial()
        self.operation = name
        self.note("begin", operation=name)
        self.gap = None
        self.rejoined = False
        self.active = None
        self.expected = ""

    def finish(self, expect: bool):
        self.note("end", operation=self.operation, expect_boot=expect)
        self.expected = self.operation if expect else ""
        self.expected_until = time.monotonic() + 15
        self.operation = ""

    def tick(self):
        if self.expected and time.monotonic() > self.expected_until:
            self.expected = ""
        now = time.time()
        if self.gap is not None and now - self.gap >= DISCONNECT_SECONDS and self.active is None:
            self._report("DISCONNECTED", self.gap)
        self.tails = {p: end for p, end in self.tails.items() if end >= now}

    def _signal(self, line: bytes, now: float, remainder: memoryview):
        signal = classify(line.decode(errors="replace"))
        if not signal:
            return
        kind, data = signal
        self.note(kind, **data)
        suffix = len(remainder)
        if kind == "fault":
            if self.active and (self.active["boot"] or now - self.active["time"] > POST_SECONDS):
                self.active = None
            self._report(data["reason"], now, suffix)
        elif kind == "boot":
            if self.boot.get("id") == data["id"]:
                self.gap = None
                self.rejoined = False
                return
            if self.active and self.active["boot"]:
                self.active = None
            if self.active:
                # A boot banner can arrive well after the tail window, even
                # without a detectable USB disconnect. Keep its diagnostics.
                folder = self.incidents / str(self.active["id"])
                if self.tails.get(folder, 0) < now:
                    with private(folder / "after.log") as out:
                        out.write(remainder)
                self.tails[folder] = now + POST_SECONDS
            reason = data["reason"]
            unexpected = (bool(self.boot) or self.gap is not None or self.rejoined) and not self.expected
            abnormal = reason not in NORMAL_REASONS
            if abnormal or unexpected or (self.expected == "reset" and reason != "SW"):
                self._report(reason, now, suffix, boot=data)
            self.boot = data
            self.previous_dump = self.dump
            self.dump = {}
            self.dump_status = ""
            self.gap = None
            self.rejoined = False
            self.expected = ""
            if self.active and not self.active["boot"]:
                self.active["boot"] = data
                self._save(self.active)
        elif kind == "dump":
            self.dump = data
            # A stored image survives ordinary reboots and firmware updates.
            # Even a matching prefix cannot date a previously seen summary.
            if self.boot.get("elf") != data["elf"]:
                self.dump_status = "different_image" if self.boot else "unknown"
            elif self.previous_dump == data:
                self.dump_status = "previously_seen"
            elif self.boot.get("reason") == "PANIC":
                self.dump_status = "matches_panic"
            else:
                self.dump_status = "historical"
            if self.active:
                self.active["stored_dump"] = data
                self.active["dump_status"] = self.dump_status
                self._save(self.active)
        elif kind == "trap":
            if self.active is None:
                self._report("CPU_LOCKUP", now, suffix)
            self.active["traps"].append(data)
            self._save(self.active)
        elif kind == "ready":
            self.active = None
            self.gap = None
            self.rejoined = False

    def _flush_partial(self):
        if self.partial:
            self._signal(self.partial, time.time(), memoryview(self.partial))
            self.partial = b""

    def feed(self, data: bytes):
        if not data:
            return
        now = time.time()
        if self.offset and self.offset + len(data) > SEGMENT_BYTES:
            self._rotate()
        start = self.offset
        self.raw.write(data)
        self.idx.write(f"[{now},{start},{len(data)}]\n".encode())
        self.offset += len(data)
        self.retained += len(data)
        self._prune()
        if now >= self.next_uptime:
            uptime = re.search(rb"\b[IEWDV] \((\d{1,16})\)", data)
            if uptime:
                self.note("uptime", ms=int(uptime[1]))
                self.next_uptime = now + 10
        while self.recent and self.recent[0][0] < now - PRE_SECONDS:
            self.recent.popleft()
        self.recent.append((now, self.path, start, len(data), self.recorded))
        self.recorded += len(data)
        for folder, end in self.tails.items():
            if now <= end:
                with private(folder / "after.log") as out:
                    out.write(data)
        block = self.partial + data
        remainder = memoryview(block)
        lines = block.split(b"\n")
        self.partial = lines.pop()[-8192:]
        for line in lines:
            self._signal(line, now, remainder)
            remainder = remainder[len(line) + 1:]

    def close(self):
        if self.raw.closed:
            return
        self._flush_partial()
        self.note("stopped")
        self.raw.close()
        self.idx.close()


def save_dump(device: Path, cursor: dict, raw: Path) -> Path:
    """Keep a raw read even when decoding fails or the dump predates this boot."""
    session = device / "sessions" / cursor["session"]
    boot, summary = cursor["boot"], cursor["dump"]
    destination = session / f"dump-{time.time_ns()}.raw"
    data = raw.read_bytes()
    if (boot and summary and boot["reason"] == "PANIC" and summary["elf"] == boot["elf"]
            and summary["bytes"] == str(len(data)) and summary["elf"].encode() in data
            and int.from_bytes(data[:4], "little") == len(data)):
        for folder in (device / "incidents").iterdir():
            event = read_json(folder / "incident.json")
            if (event.get("session") == cursor["session"] and event.get("boot") == boot
                    and event.get("dump_status") == "matches_panic"
                    and event.get("stored_dump") == summary and not (folder / "dump.raw").exists()):
                destination = folder / "dump.raw"
                break
    with private(destination, "xb") as out:
        out.write(data)
    return destination
