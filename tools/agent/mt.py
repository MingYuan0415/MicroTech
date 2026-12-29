#!/usr/bin/env python3
"""Token-efficient command wrapper for repository agent workflows.

The wrapper selects and runs project commands, retaining their full output
under `.cache/agent/logs/` and printing a bounded summary with the log path.

Usage:
    python3 tools/agent/mt.py list
    python3 tools/agent/mt.py list --products
    python3 tools/agent/mt.py verify --plan
    python3 tools/agent/mt.py verify --accept --jobs 8
    python3 tools/agent/mt.py build idf --all --jobs 3
    python3 tools/agent/mt.py build apps
    python3 tools/agent/mt.py build sim
    python3 tools/agent/mt.py test apps
    python3 tools/agent/mt.py py configuration resources docs
    python3 tools/agent/mt.py fmt --check
    python3 tools/agent/mt.py git status
    python3 tools/agent/mt.py sim --scenario agent_contract
    python3 tools/agent/mt.py ui --pages settings/wifi
    python3 tools/agent/mt.py doctor --json
    python3 tools/agent/mt.py device status
"""

from __future__ import annotations

import argparse
import codecs
import contextlib
import fcntl
import hashlib
import importlib.util
import json
import os
import re
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import xml.etree.ElementTree as ET
from collections import deque
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from datetime import datetime
from functools import lru_cache
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from sim.tools import build_context
from tools import format_sources
from tools.agent import device_watch, mosaico, products, verify, watch_images, watch_store, watch_wsl

BUILD_ROOT = Path(os.environ.get("MT_BUILD_ROOT", ROOT / "build" / "agent"))
LOG_ROOT = Path(os.environ.get("MT_LOG_ROOT", ROOT / ".cache" / "agent" / "logs"))
STATS_PATH = Path(os.environ.get("MT_STATS_PATH", ROOT / ".cache" / "agent" / "stats.jsonl"))
CAPTURE_LOG_SUFFIXES = (
    "-device-monitor.log", "-device-logs.log", "-device-crash.log",
    "-device-smoke.log", "-device-flash-monitor.log",
)

SUMMARY_MAX_LINES = 40
SUMMARY_MAX_BYTES = 4096
DIAGNOSTIC_LINE_MAX = 2048
PATCH_MAX_LINES = 200

FAILURE_WARN_REPEAT = 2
FAILURE_LABEL_MAX = 160
FAILURE_SUBJECT_MAX = 240
FAILURE_HASH_LEN = 16
STATS_SCAN_LIMIT = 5000
FAILURE_GROUP_LIMIT = 20

ANSI_RE = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
ERROR_RE = re.compile(
    r"(?:^|\s)(?:fatal error|error):|^FAILED:|undefined reference to|"
    r"CMake Error|ninja: error|collect2: error|ld: cannot find|^(?:ModuleNotFoundError|ImportError):",
    re.IGNORECASE,
)
WARNING_RE = re.compile(
    r"(?:^|\s)warning:|"
    r"^\s*CMake (?:Deprecation )?Warning(?: \(dev\))? at .+:\d+",
    re.IGNORECASE,
)
CONTEXT_RE = re.compile(
    r"In file included from|In function|instantiated from|required from|note:|^\s+from\s"
)
ERROR_CATEGORY_PATTERNS = (
    ("toolchain", re.compile(
        r"toolchain.*not found|command not found|no such file or directory.*(?:gcc|g\+\+|xtensa|riscv)",
        re.IGNORECASE)),
    ("cmake", re.compile(r"CMake Error", re.IGNORECASE)),
    ("link", re.compile(
        r"undefined reference to|ld: cannot find|collect2: error|ld returned",
        re.IGNORECASE)),
    ("python", re.compile(
        r"Traceback \(most recent call last\)|ModuleNotFoundError|ImportError",
        re.IGNORECASE)),
    ("partition", re.compile(
        r"partition table|partition.*not found|partition.*too small",
        re.IGNORECASE)),
    ("ninja", re.compile(r"ninja: error|ninja: build stopped", re.IGNORECASE)),
    ("compile", re.compile(r"(?:^|\s)(?:fatal error|error):", re.IGNORECASE)),
)


@dataclass(frozen=True)
class Suite:
    alias: str
    source: Path
    sanitizer_var: str | None
    tags: tuple[str, ...] = ()
    product: str | None = None


@dataclass(frozen=True)
class SimBuild:
    name: str
    directory: str
    product: str
    music_backend: str


SIM_BUILDS = (
    SimBuild("mosaico-fake", "build/sim-gate/mosaico-fake", "mosaico_reference", "fake"),
    SimBuild("mosaico-real", "build/sim-gate/mosaico-real", "mosaico_reference", "real"),
    SimBuild("s3-fake", "build/sim-gate/s3-fake", "s3_reference", "fake"),
    SimBuild("s3-real", "build/sim-gate/s3-real", "s3_reference", "real"),
    SimBuild("p4-fake", "build/sim-gate/p4-fake", "p4_reference", "fake"),
    SimBuild("minimal-fake", "build/sim-gate/minimal-fake", "minimal", "fake"),
)


class UsageError(RuntimeError):
    """An environment or usage problem that the agent can fix."""


def _products(names: str | None = None) -> list[products.Product]:
    try:
        catalog = products.catalog(ROOT)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        raise UsageError(f"cannot read product manifests: {error}") from error
    if names is None:
        return list(catalog.values())
    selected = dict.fromkeys(names.split(","))
    for name in selected:
        if name not in catalog:
            raise UsageError(f"unknown product {name!r}, available: {', '.join(catalog)}")
    return [catalog[name] for name in selected]


def _product(name: str) -> products.Product:
    if "," in name:
        raise UsageError("--product expects one product")
    return _products(name)[0]


@lru_cache(maxsize=1)
def _git_head() -> str:
    try:
        head = subprocess.check_output(
            ["git", "-C", str(ROOT), "rev-parse", "--short", "HEAD"],
            text=True,
            stderr=subprocess.DEVNULL,
            timeout=5,
        ).strip()
        dirty = subprocess.run(
            ["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            timeout=5,
            check=False,
        ).stdout.strip()
        return f"{head}{'+dirty' if dirty else ''}"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


@lru_cache(maxsize=8)
def _tool_version(tool: str) -> str:
    try:
        result = subprocess.run(
            [tool, "--version"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=5,
            check=False,
        )
        first = (result.stdout or "").splitlines()
        return first[0].strip() if first else "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def _sanitizer_var(cmake: Path) -> str | None:
    text = cmake.read_text(encoding="utf-8", errors="replace")
    matches = set(
        re.findall(
            r'set\(\s*([A-Z][A-Z0-9_]*_SANITIZER)\s+"(?:none|address|thread)"',
            text,
        )
    )
    return matches.pop() if len(matches) == 1 else None


def discover_suites() -> dict[str, Suite]:
    suites: dict[str, Suite] = {}
    special = (
        ("main", ROOT / "main/tests/host", ()),
        ("bsp", ROOT / "layers/bsp/tests/host", ()),
        ("apps", ROOT / "layers/apps/tests/host", ()),
        ("app-core", ROOT / "layers/app_manager/app_core/tests/host", ()),
        ("integration", ROOT / "tests/integration", ()),
        ("integration-p4", ROOT / "tests/integration", ()),
        ("connectivity", ROOT / "tests/connectivity", ()),
    )
    for alias, source, tags in special:
        cmake = source / "CMakeLists.txt"
        if cmake.is_file():
            suites[alias] = Suite(alias, source, _sanitizer_var(cmake), tags)

    components = ROOT / "layers/middleware/components"
    for source in sorted(components.glob("*/tests/host")):
        cmake = source / "CMakeLists.txt"
        if not cmake.is_file():
            continue
        alias = source.parents[1].name.replace("_", "-")
        suites[alias] = Suite(alias, source, _sanitizer_var(cmake))

    return dict(sorted(suites.items()))


SUITES = discover_suites()


def _rel(path: Path) -> str:
    try:
        return str(path.relative_to(ROOT))
    except ValueError:
        return str(path)


def _strip_ansi(text: str) -> str:
    return ANSI_RE.sub("", text).replace("\r\n", "\n").replace("\r", "\n")


def _cap_line(line: str, limit: int = DIAGNOSTIC_LINE_MAX) -> str:
    if len(line) <= limit:
        return line
    return line[:limit] + f" ... [truncated {len(line) - limit} chars, see log]"


def _cap_lines(lines: list[str], max_lines: int = SUMMARY_MAX_LINES,
               max_bytes: int = SUMMARY_MAX_BYTES) -> list[str]:
    out: list[str] = []
    used = 0
    for line in lines:
        line = _cap_line(line)
        cost = len(line.encode("utf-8")) + 1
        if len(out) >= max_lines or used + cost > max_bytes:
            if not out:
                out.append(line[:max_bytes])
            out.append(f"... [summary truncated, see log]")
            break
        out.append(line)
        used += cost
    return out


def _timestamp() -> str:
    return datetime.now().strftime("%Y%m%d-%H%M%S-%f")


def _base_env() -> dict[str, str]:
    env = os.environ.copy()
    env.update(
        {
            "NO_COLOR": "1",
            "GIT_PAGER": "cat",
            "PAGER": "cat",
            "PYTHONUNBUFFERED": "1",
            "PYTHONIOENCODING": "utf-8",
            "LC_ALL": "C.UTF-8",
        }
    )
    return env


def _mtime(path: Path) -> float:
    try:
        return path.stat().st_mtime
    except OSError:
        return 0.0


def _prune_run_dirs(pattern: str, keep: int) -> None:
    dirs = sorted(
        (path for path in LOG_ROOT.glob(pattern) if path.is_dir()),
        key=_mtime,
    )
    now = time.time()
    for old in dirs[:-keep]:
        if now - _mtime(old) > 60:
            shutil.rmtree(old, ignore_errors=True)


def _new_run_dir(name: str) -> Path:
    # Parallel products can start on the same clock tick under WSL.
    # Reserve the directory before copying a build identity or writing shots.
    LOG_ROOT.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(prefix=f"{_timestamp()}-", suffix=f"-{name}", dir=LOG_ROOT))


def _new_log(name: str) -> Path:
    LOG_ROOT.mkdir(parents=True, exist_ok=True)
    # A single flash produces several probe logs. Rotate serial captures
    # independently so that build and probe traffic cannot evict them.
    captures, general = [], []
    for path in LOG_ROOT.glob("*.log"):
        group = captures if path.name.endswith(CAPTURE_LOG_SUFFIXES) else general
        group.append(path)
    cutoff = time.time() - 60
    for group in (captures, general):
        for old in sorted(group, key=_mtime)[:-40]:
            with contextlib.suppress(OSError), old.open("rb") as handle:
                fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
                if os.fstat(handle.fileno()).st_mtime < cutoff:
                    old.unlink()
    return LOG_ROOT / f"{_timestamp()}-{os.getpid()}-{name}.log"


@contextlib.contextmanager
def _open_log(path: Path, append: bool = False):
    LOG_ROOT.mkdir(parents=True, exist_ok=True)
    with path.open("a" if append else "w", encoding="utf-8", errors="replace") as fh:
        fcntl.flock(fh, fcntl.LOCK_SH)
        with contextlib.suppress(OSError):
            os.fchmod(fh.fileno(), 0o600)
        try:
            yield fh
        finally:
            # A long-running command can be silent until the summary is read.
            os.utime(fh.fileno())


def _append_stats(payload: dict[str, object]) -> None:
    STATS_PATH.parent.mkdir(parents=True, exist_ok=True)
    with STATS_PATH.open("a", encoding="utf-8") as fh:
        with contextlib.suppress(OSError):
            os.chmod(STATS_PATH, 0o600)
        fh.write(json.dumps(payload, ensure_ascii=False) + "\n")


def _load_stats(limit: int = 0) -> list[dict[str, object]]:
    if not STATS_PATH.is_file():
        return []
    entries: list[dict[str, object]] = []
    try:
        with STATS_PATH.open(encoding="utf-8", errors="replace") as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    entry = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if isinstance(entry, dict):
                    entries.append(entry)
    except OSError:
        return []
    if limit > 0:
        entries = entries[-limit:]
    return entries


@contextlib.contextmanager
def _exclusive_lock(path: Path, shared: bool = False):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_CREAT | os.O_RDWR, 0o600)
    try:
        try:
            mode = fcntl.LOCK_SH if shared else fcntl.LOCK_EX
            fcntl.flock(fd, mode | fcntl.LOCK_NB)
        except BlockingIOError:
            print(f"[WAIT] waiting for {_rel(path)}", flush=True)
            fcntl.flock(fd, mode)
        yield
    finally:
        fcntl.flock(fd, fcntl.LOCK_UN)
        os.close(fd)


def _run(cmd: list[str], log_path: Path, timeout: int,
         cwd: Path | None = None, append: bool = False,
         env: dict[str, str] | None = None) -> tuple[int, float, int]:
    """Run a command with output redirected to a log file.

    Returns (returncode, seconds, raw_log_bytes). The process gets its own
    session so a timeout can terminate a whole build/scenario tree.
    """
    started = time.monotonic()
    with _open_log(log_path, append) as fh:
        if not append:
            fh.write(f"# command: {' '.join(cmd)}\n")
            fh.write(f"# cwd: {cwd or ROOT}\n")
            fh.write(f"# git: {_git_head()}\n")
            fh.write(f"# cmake: {_tool_version('cmake')}; ninja: {_tool_version('ninja')}\n")
            fh.write("\n")
            fh.flush()
        proc = None
        try:
            proc = subprocess.Popen(
                cmd,
                cwd=str(cwd or ROOT),
                stdout=fh,
                stderr=subprocess.STDOUT,
                stdin=subprocess.DEVNULL,
                text=True,
                env={**_base_env(), **(env or {})},
                start_new_session=True,
            )
        except OSError as error:
            raise UsageError(f"cannot execute {cmd[0]}: {error}") from error
        try:
            rc = proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            rc = 124
            _terminate(proc)
            fh.write(f"\n# timeout after {timeout}s\n")
        except KeyboardInterrupt:
            _terminate(proc)
            raise
    elapsed = time.monotonic() - started
    return rc, elapsed, log_path.stat().st_size


def _terminate(proc: subprocess.Popen) -> None:
    with contextlib.suppress(ProcessLookupError):
        os.killpg(proc.pid, signal.SIGTERM)
    try:
        proc.wait(timeout=5)
    except subprocess.TimeoutExpired:
        with contextlib.suppress(ProcessLookupError):
            os.killpg(proc.pid, signal.SIGKILL)
        with contextlib.suppress(subprocess.TimeoutExpired):
            proc.wait(timeout=5)


def _read_log(path: Path) -> str:
    try:
        return _strip_ansi(path.read_text(encoding="utf-8", errors="replace"))
    except OSError:
        return ""


def _log_body(text: str) -> str:
    lines = text.splitlines()
    if lines and lines[0].startswith("# command:"):
        del lines[0]
        while lines and lines[0].startswith("# "):
            del lines[0]
        if lines and lines[0].strip() == "":
            del lines[0]
    while lines and lines[0].strip() == "":
        del lines[0]
    return "\n".join(lines)


def _read_body(path: Path) -> str:
    return _log_body(_read_log(path))


def _failure_subject(lines: list[str]) -> str:
    cleaned = [_strip_ansi(line).strip() for line in lines if line.strip()]
    for line in cleaned:
        if line.startswith("- "):
            return line[2:].strip()
        if ": Assertion " in line and line.endswith("failed."):
            return line
    for line in cleaned:
        if line.startswith((
            "FAILED ", "FAIL:", "ERROR:", "AssertionError",
        )):
            return line
    for line in cleaned:
        if line.startswith("Traceback (most recent call last)"):
            return line
    for line in cleaned:
        if ERROR_RE.search(line):
            return line
    for line in cleaned:
        if line.startswith(("[FAIL]", "[TIMEOUT]")):
            return line
    return cleaned[0] if cleaned else ""


def _normalize_failure(text: str, *, keep_numbers: bool) -> str:
    text = _strip_ansi(text)
    text = re.sub(r"(?:[A-Za-z]:)?(?:/[^\s:]+)+/", "", text)
    text = re.sub(r"0x[0-9a-fA-F]+", "0xADDR", text)
    if not keep_numbers:
        text = re.sub(r"\b\d+(?:\.\d+)?(?:ms|s)?\b", "#", text)
    text = re.sub(r"\s+", " ", text).strip()
    limit = FAILURE_LABEL_MAX if keep_numbers else FAILURE_SUBJECT_MAX
    return text[:limit]


def _failure_signature(lines: list[str]) -> str | None:
    subject = _failure_subject(lines)
    if not subject:
        return None
    normalized = _normalize_failure(subject, keep_numbers=False)
    if not normalized:
        return None
    return hashlib.sha256(normalized.encode("utf-8")).hexdigest()[
        :FAILURE_HASH_LEN
    ]


def _failure_streak(
    command: str, suite: str, signature: str | None
) -> tuple[int, dict[str, object] | None]:
    if not signature:
        return 1, None
    count = 0
    previous: dict[str, object] | None = None
    for entry in reversed(_load_stats(STATS_SCAN_LIMIT)):
        if (str(entry.get("command", "")) != command or
                str(entry.get("suite", "")) != suite):
            continue
        if int(entry.get("rc", 0) or 0) == 0:
            break
        if str(entry.get("failure_signature") or "") != signature:
            break
        if previous is None:
            previous = entry
        count += 1
    return count + 1, previous


def _loop_hint(
    command: str, suite: str, count: int, previous: dict[str, object] | None
) -> str | None:
    if count < FAILURE_WARN_REPEAT or previous is None:
        return None
    gate = f"{command} {suite}".strip()
    timestamp = str(previous.get("timestamp", "unknown"))
    log = str(previous.get("log") or "")
    suffix = f" {log}" if log else ""
    return _cap_line(
        f"[LOOP] same failure x{count} for {gate}; previous: "
        f"{timestamp}{suffix}; step back and try a materially different "
        "hypothesis",
        300,
    )


def _finish(lines: list[str], log_path: Path, command: str, suite: str,
            rc: int, started: float, full: bool = False) -> int:
    if rc == 124:
        lines = lines + [f"[TIMEOUT] {command} {suite} exceeded its time limit"]
    failure_label: str | None = None
    failure_signature: str | None = None
    repeat_count = 0
    loop_line: str | None = None
    if rc != 0:
        failure_label = _normalize_failure(
            _failure_subject(lines), keep_numbers=True
        ) or None
        failure_signature = _failure_signature(lines)
        repeat_count, previous = _failure_streak(
            command, suite, failure_signature
        )
        loop_line = _loop_hint(command, suite, repeat_count, previous)
    if full:
        body = _read_log(log_path).rstrip().splitlines()
        if loop_line:
            body.insert(0, loop_line)
        lines = body + [f"log: {_rel(log_path)}"]
    else:
        if loop_line:
            if lines:
                anchor = 0
                for index, line in enumerate(lines):
                    if line.startswith("[FAIL]"):
                        anchor = index
                lines = [*lines[:anchor + 1], loop_line, *lines[anchor + 1:]]
            else:
                lines = [loop_line]
        lines = _cap_lines(lines)
        if log_path:
            lines.append(f"log: {_rel(log_path)}")
    print("\n".join(lines))
    _append_stats(
        {
            "timestamp": datetime.now().isoformat(timespec="seconds"),
            "command": command,
            "suite": suite,
            "rc": rc,
            "seconds": round(time.monotonic() - started, 3),
            "raw_bytes": log_path.stat().st_size if log_path.exists() else 0,
            "emitted_bytes": len(("\n".join(lines)).encode("utf-8")),
            "log": _rel(log_path),
            "failure_signature": failure_signature,
            "failure_label": failure_label,
            "repeat_count": repeat_count,
        }
    )
    return rc


def _warning_lines(text: str) -> list[str]:
    seen: list[str] = []
    for line in text.splitlines():
        if WARNING_RE.search(line):
            line = line.strip()
            if line not in seen:
                seen.append(line)
    return seen


def _diagnostic_blocks(text: str,
                       include: re.Pattern[str] | None = None) -> list[str]:
    lines = text.splitlines()
    ranges: list[tuple[int, int]] = []
    for index, line in enumerate(lines):
        if ERROR_RE.search(line):
            start = index
            while start > 0 and index - start < 2 and CONTEXT_RE.search(lines[start - 1]):
                start -= 1
            ranges.append((start, min(len(lines), index + 3)))
    merged: list[tuple[int, int]] = []
    for start, end in ranges:
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    out: list[str] = []
    for start, end in merged:
        block = "\n".join(lines[start:end])
        if include is not None and not include.search(block):
            continue
        out.extend(lines[start:end])
    return out


def _classify_build_error(text: str) -> str:
    for category, pattern in ERROR_CATEGORY_PATTERNS:
        if pattern.search(text):
            return category
    return "unknown"


def _tail(text: str, count: int = 40) -> list[str]:
    return text.splitlines()[-count:]


def _build_summary(alias: str, rc: int, seconds: float,
                   log_path: Path) -> list[str]:
    text = _read_body(log_path)
    warnings = _warning_lines(text)
    if rc == 0:
        label = "warning" if len(warnings) == 1 else "warnings"
        lines = [
            f"[PASS] build {alias} ({len(warnings)} {label}, {seconds:.1f}s)"
        ]
        lines.extend(f"  {line[:300]}" for line in warnings[:5])
        if len(warnings) > 5:
            lines.append(f"  ... {len(warnings) - 5} more warnings in log")
        return lines
    category = _classify_build_error(text)
    lines = [f"[FAIL] build {alias} category={category} rc={rc} ({seconds:.1f}s)"]
    blocks = _diagnostic_blocks(text)
    lines.extend(blocks if blocks else _tail(text))
    return lines


def _build_dir(alias: str, profile: str) -> Path:
    return BUILD_ROOT / "host" / alias / profile


def _validate_profile(suite: Suite, profile: str) -> None:
    if profile not in ("none", "address", "thread"):
        raise UsageError(f"unsupported sanitizer profile: {profile}")
    if profile != "none" and not suite.sanitizer_var:
        raise UsageError(
            f"suite {suite.alias} does not expose a *_SANITIZER CMake option"
        )


def _build_host(suite: Suite, profile: str, clean: bool,
                timeout: int, full: bool) -> tuple[int, list[str], Path, float]:
    build = _build_dir(suite.alias, profile)
    with _exclusive_lock(build.parent / ".lock"):
        return _build_host_locked(suite, profile, build, clean, timeout)


def _build_host_locked(suite: Suite, profile: str, build: Path, clean: bool,
                       timeout: int) -> tuple[int, list[str], Path, float]:
    _validate_profile(suite, profile)
    if "needs-idf" in suite.tags and not os.environ.get("IDF_PATH"):
        raise UsageError(
            f"{suite.alias} needs IDF_PATH; source the ESP-IDF export script"
        )
    if clean:
        shutil.rmtree(build, ignore_errors=True)
    log = _new_log(f"build-{suite.alias}-{profile}")
    configure = [
        "cmake", "-S", str(suite.source), "-B", str(build), "-G", "Ninja",
    ]
    if suite.product or suite.alias == "integration-p4":
        product = _product(suite.product or "p4_reference")
        configure.extend([f"-DMT_TARGET={product.target}", f"-DMT_BOARD={product.board}",
                          f"-DMT_PRODUCT={product.name}"])
    if suite.sanitizer_var:
        configure.append(f"-D{suite.sanitizer_var}={profile}")
    rc, seconds, _ = _run(configure, log, timeout)
    if rc != 0:
        lines = _build_summary(suite.alias, rc, seconds, log)
        return rc, lines, log, seconds
    rc, build_seconds, _ = _run(
        ["cmake", "--build", str(build), "--", "--quiet"], log, timeout, append=True,
    )
    return (
        rc,
        _build_summary(suite.alias, rc, seconds + build_seconds, log),
        log,
        seconds + build_seconds,
    )


def _sim_spec(name: str) -> SimBuild:
    for spec in SIM_BUILDS:
        if spec.product == name and spec.music_backend == "fake":
            return spec
    return SimBuild(f"{name}-fake", f"build/sim-gate/products/{name}", name, "fake")


def _firmware_build(spec: SimBuild | None) -> Path:
    if spec:
        isolated = products.workspace(ROOT, spec.product) / "build"
        if (isolated / "build-context.json").is_file():
            return isolated
    return ROOT / "build"


def _idf_lock(name: str | None = None) -> Path:
    if name:
        return products.workspace(ROOT, name) / ".lock"
    return ROOT / ".cache/agent/logs/.idf-build.lock"


@contextlib.contextmanager
def _sim_inputs(configurations, exclusive: bool = False):
    # Root fullclean removes build/sim and build/sim-gate. Product cleans
    # replace the SDK mirror and resource tree used by the parity check.
    with contextlib.ExitStack() as locks:
        locks.enter_context(_exclusive_lock(_idf_lock(), shared=True))
        names = {spec.product for spec in configurations if spec is not None}
        if names:
            locks.enter_context(_exclusive_lock(ROOT / "build/.sim-gate.lock", shared=not exclusive))
        for name in sorted(names):
            locks.enter_context(_exclusive_lock(_idf_lock(name), shared=True))
        yield


def _require_sim_env(configurations=SIM_BUILDS) -> None:
    if not os.environ.get("IDF_PATH"):
        raise UsageError("IDF_PATH is unset; source the ESP-IDF export script first")
    for spec in configurations:
        header = _firmware_build(spec) / "config/sdkconfig.h"
        if not header.is_file():
            command = f"mt.py build idf --product {spec.product}" if spec else "idf.py build"
            raise UsageError(f"{_rel(header)} is missing; run `{command}` once")


def _device_product() -> str:
    profile = ROOT / "build" / "mt_product_profile.h"
    try:
        with profile.open(encoding="utf-8", errors="replace") as handle:
            for line in handle:
                prefix = '#define MT_PRODUCT_NAME "'
                if line.startswith(prefix):
                    return line[len(prefix):].split('"', 1)[0]
    except OSError:
        pass
    config = ROOT / "build/config/sdkconfig.h"
    if config.is_file():
        lines = config.read_text().splitlines()
        if '#define CONFIG_IDF_TARGET "esp32p4"' in lines:
            return "p4_reference"
        if '#define CONFIG_IDF_TARGET "esp32s3"' in lines:
            return "s3_reference"
    return "mosaico_reference"


def _build_sim_configuration(spec: SimBuild | None, clean: bool, timeout: int,
                             log: Path, append: bool, workers: int = 1) -> tuple[int, float]:
    build = ROOT / (spec.directory if spec is not None else "build/sim")
    if clean:
        shutil.rmtree(build, ignore_errors=True)
    with _exclusive_lock(build / ".sim-ci-build.lock"):
        (build / "build-context.json").unlink(missing_ok=True)
        configure = ["cmake", "-S", str(ROOT / "sim"), "-B", str(build), "-G",
                     "Ninja", f"-DSIM_FIRMWARE_BUILD:PATH={_firmware_build(spec)}"]
        if spec is not None:
            configure.extend([
                f"-DSIM_PRODUCT={spec.product}",
                f"-DSIM_MUSIC_BACKEND={spec.music_backend}",
            ])
        else:
            product = _device_product()
            if product:
                configure.append(f"-DSIM_PRODUCT={product}")
        rc, seconds, _ = _run(configure, log, timeout, append=append)
        if rc != 0:
            return rc, seconds
        env = {}
        if workers > 1:
            env["CMAKE_BUILD_PARALLEL_LEVEL"] = verify.build_jobs(workers)
        rc, build_seconds, _ = _run(
            ["cmake", "--build", str(build), "--", "--quiet"],
            log,
            timeout,
            append=True,
            env=env,
        )
        if rc == 0 and _build_context_entry(build, build / "microtech_sim", "sim") is None:
            with log.open("a", encoding="utf-8") as handle:
                handle.write("error: failed to record simulator build context\n")
            rc = 1
    return rc, seconds + build_seconds


def _build_sim(clean: bool, timeout: int,
               spec: SimBuild | None = None) -> tuple[int, list[str], Path, float]:
    _require_sim_env([spec])
    log = _new_log("build-sim")
    rc, seconds = _build_sim_configuration(
        spec, clean, timeout, log, append=False
    )
    lines = _build_summary("sim", rc, seconds, log)
    if rc == 0 and spec:
        lines.append(f"  {spec.product}: {spec.directory}")
    return rc, lines, log, seconds


def _build_context_entry(build: Path, artifact: Path, kind: str) -> dict[str, object] | None:
    helper = ROOT / "sim/tools/build_context.py"
    out = build / "build-context.json"
    with contextlib.suppress(OSError):
        out.unlink()
    try:
        result = subprocess.run(
            [sys.executable, str(helper), "--build", str(build),
             "--artifact", str(artifact), "--out", str(out), "--kind", kind],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=30,
            check=False,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if result.returncode != 0 or not out.is_file():
        return None
    try:
        return json.loads(out.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None


def _build_sim_gate(clean: bool, timeout: int, jobs: int = 1) -> tuple[int, list[str], Path, float]:
    with _sim_inputs(SIM_BUILDS, exclusive=True):
        _require_sim_env()
        return _build_sim_gate_locked(clean, timeout, min(jobs, len(SIM_BUILDS)))


def _sim_build_results(timeout: int, log: Path, jobs: int):
    if jobs == 1:
        for index, spec in enumerate(SIM_BUILDS):
            rc, _ = _build_sim_configuration(spec, False, timeout, log, append=index != 0)
            yield spec, rc
        return

    # Keep concurrent CMake output separate, then publish one ordered gate log.
    with tempfile.TemporaryDirectory(dir=LOG_ROOT) as temp:
        def build(spec):
            return _build_sim_configuration(spec, False, timeout, Path(temp) / spec.name,
                                            append=False, workers=jobs)

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            results = list(pool.map(build, SIM_BUILDS))
        with _open_log(log) as handle:
            for spec in SIM_BUILDS:
                handle.write(f"\n# configuration: {spec.name}\n")
                handle.write(_read_log(Path(temp) / spec.name))
        for spec, (rc, _) in zip(SIM_BUILDS, results):
            yield spec, rc


def _build_sim_gate_locked(clean: bool, timeout: int, jobs: int) -> tuple[int, list[str], Path, float]:
    log = _new_log("build-sim-gate")
    started = time.monotonic()
    failed: SimBuild | None = None
    gate_root = ROOT / "build" / "sim-gate"
    if clean:
        shutil.rmtree(gate_root, ignore_errors=True)
    (gate_root / "build-context.json").unlink(missing_ok=True)
    for spec, rc in _sim_build_results(timeout, log, jobs):
        if rc != 0:
            failed = spec
            break
    seconds = time.monotonic() - started
    if failed is None:
        configs = []
        context_error = None
        for spec in SIM_BUILDS:
            build = ROOT / spec.directory
            try:
                entry = json.loads((build / "build-context.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                context_error = spec.name
                break
            configs.append(entry)
        if context_error is not None:
            return 1, [
                f"[FAIL] build sim gate context missing for {context_error}",
                "  the configuration built but did not produce build-context.json",
                f"  log: {_rel(log)}",
            ], log, seconds
        context_path = gate_root / "build-context.json"
        try:
            context_path.write_text(json.dumps({
                "schema": 1,
                "kind": "sim-gate",
                "generated_at": datetime.now().astimezone().isoformat(
                    timespec="seconds"),
                "configs": configs,
            }, ensure_ascii=False, indent=1) + "\n", encoding="utf-8")
        except OSError as error:
            return 1, [
                "[FAIL] build sim gate context write failed",
                f"  {error}",
                f"  log: {_rel(log)}",
            ], log, seconds
        lines = [
            f"[PASS] build sim gate ({len(SIM_BUILDS)} configurations, "
            f"{seconds:.1f}s)"
        ]
        lines.extend(f"  {spec.name}: {spec.directory} ({_context_targets(entry)})"
                     for spec, entry in zip(SIM_BUILDS, configs))
        lines.append(f"  context: {_rel(context_path)}")
        warnings = _warning_lines(_read_body(log))
        if warnings:
            lines.append(f"  {len(warnings)} warning(s); see log")
        return 0, lines, log, seconds
    lines = [
        f"[FAIL] build sim gate {failed.name} rc={rc} ({seconds:.1f}s)",
        f"  config: product={failed.product} music={failed.music_backend}",
    ]
    blocks = _diagnostic_blocks(_read_body(log))
    lines.extend(blocks if blocks else _tail(_read_body(log)))
    return rc, lines, log, seconds


def _idf_size(build: Path, log: Path, timeout: int) -> tuple[int, float, int]:
    """Run IDF's size report with a parser-compatible ESP-Hosted section name."""
    source = build / "microtech.map"
    data = source.read_bytes()
    # esp-idf-size 2.3.1 and 2.4.0 recognize only dotted names and COMMON.
    # Match the standalone input section, leaving linker expressions and symbols intact.
    section = b"\n eh_host_feat_descs\n"
    if section not in data:
        return _run(["cmake", "--build", str(build), "--target", "size"],
                    log, timeout, append=True)

    with tempfile.TemporaryDirectory(dir=build, prefix=".size-") as directory:
        report = Path(directory) / source.name
        report.write_bytes(data.replace(section, b"\n .eh_host_feat_descs\n"))
        # The size tool discovers the ELF and LTO settings relative to the map.
        for name in ("microtech.elf", "project_description.json", "config"):
            (report.parent / name).symlink_to(build / name)
        script = Path(os.environ["IDF_PATH"]) / "tools/cmake/run_size_tool.cmake"
        cmd = ["cmake", "-D", f"IDF_SIZE_TOOL={sys.executable};-m;esp_idf_size",
               "-D", f"MAP_FILE={report}", "-P", str(script)]
        with log.open("a", encoding="utf-8") as handle:
            handle.write("\n# IDF size: normalized eh_host_feat_descs in a temporary map\n")
        return _run(cmd, log, timeout, cwd=build, append=True)


def _build_idf(clean: bool, timeout: int, coredump: bool = False,
               idf_target: str | None = None,
               size: bool = False,
               display_diagnostics: bool = False,
               product: products.Product | None = None) -> tuple[int, list[str], Path, float]:
    if not shutil.which("idf.py") or not os.environ.get("IDF_PATH"):
        raise UsageError("idf.py/IDF_PATH is unavailable; source the export script first")
    log = _new_log("build-idf")
    # IDF preserves values in SDKCONFIG after overlays leave SDKCONFIG_DEFAULTS.
    # Use one generated config per target and overlay combination.
    overlays = []
    if coredump:
        overlays.append("coredump")
    if display_diagnostics:
        overlays.append("display-diagnostics")
    project = ROOT
    build = ROOT / "build"
    if product:
        workspace = products.workspace(ROOT, product.name)
        project = workspace / "project"
        build = workspace / ".".join(["build", *overlays])
        idf_target = product.target
        try:
            products.sync_project(ROOT, project, _fmt_repos())
        except (OSError, subprocess.SubprocessError) as error:
            raise UsageError(f"cannot prepare {product.name}: {error}") from error

    base = ["idf.py", "-B", str(build)]
    env = {"IDF_TARGET": product.target} if product else {}
    if clean and (not product or build.exists()):
        rc, seconds, _ = _run([*base, "fullclean"], log, timeout, cwd=project, env=env)
        if rc != 0:
            return rc, _build_summary("idf", rc, seconds, log), log, seconds
    if product:
        base.extend(["-D", f"IDF_TARGET={product.target}", "-D", f"MT_BOARD={product.board}",
                     "-D", f"MT_PRODUCT={product.name}"])
    elif idf_target:
        base.extend(["-D", f"IDF_TARGET={idf_target}", "-D", "MT_BOARD=",
                     "-D", "MT_PRODUCT="])
    sdkconfig = ROOT / "sdkconfig"
    defaults = ["sdkconfig.defaults"]
    if product:
        defaults.extend(products.board_defaults(project, product))
    if display_diagnostics and not idf_target and sdkconfig.is_file():
        # Match the local firmware's settings for an on-device comparison.
        defaults.append("sdkconfig")
    if idf_target or overlays:
        suffixes = ([idf_target] if idf_target else []) + overlays
        sdkconfig = build / ".".join(["sdkconfig", *suffixes])
    if display_diagnostics:
        # An existing generated SDKCONFIG wins over even a changed local
        # baseline. Recreate just this comparison config from its inputs.
        sdkconfig.unlink(missing_ok=True)
    defaults.extend(f"sdkconfig.{name}.defaults" for name in overlays)
    if product:
        marker = build / ".defaults-digest"
        digest = products.config_digest(project, product, defaults)
        if not marker.is_file() or marker.read_text() != digest:
            sdkconfig.unlink(missing_ok=True)
            marker.unlink(missing_ok=True)
        (build / "build-context.json").unlink(missing_ok=True)
        (build / "mt_build_context.json").unlink(missing_ok=True)
    base.extend(["-D", f"SDKCONFIG={sdkconfig}"])
    base.extend(["-D", "SDKCONFIG_DEFAULTS=" + ";".join(defaults)])
    rc, seconds, _ = _run([*base, "build"], log, max(timeout, 1800), cwd=project, env=env)
    if rc == 0 and size:
        rc, size_seconds, _ = _idf_size(build, log, timeout)
        seconds += size_seconds
    if rc == 0:
        actual_coredump = _device_coredump_enabled(build)
        actual_display = _device_display_config(build)["diagnostics"]
        if display_diagnostics and not actual_display:
            return 1, [
                "[FAIL] build idf display diagnostics configuration missing",
                f"  config: {_rel(sdkconfig)}",
                f"  log: {_rel(log)}",
            ], log, seconds
        if coredump and not actual_coredump:
            return 1, [
                "[FAIL] build idf coredump configuration missing",
                "  the firmware built but CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH "
                "is still disabled",
                f"  config: {_rel(sdkconfig)}",
                f"  log: {_rel(log)}",
            ], log, seconds
        entry = _build_context_entry(build, build / "microtech.bin", "idf")
        if entry is None:
            return 1, [
                "[FAIL] build idf context missing",
                "  the firmware built but build-context.json could not be written",
                f"  log: {_rel(log)}",
            ], log, seconds
        if product:
            if (entry["product"] != product.name or entry["target"] != product.target or
                    entry["config_target"] != product.target):
                (build / "build-context.json").unlink(missing_ok=True)
                return 1, [f"[FAIL] unexpected firmware identity for {product.name}"], log, seconds
            marker.write_text(digest)
        with contextlib.suppress(OSError):
            (build / "mt_build_context.json").write_text(
                json.dumps(entry, ensure_ascii=False, indent=1) + "\n",
                encoding="utf-8",
            )
        lines = _build_summary("idf", rc, seconds, log)
        if product:
            lines.append(f"  product: {product.name} ({_rel(build / 'build-context.json')})")
        if idf_target:
            lines.append(f"  target: {idf_target} ({_rel(sdkconfig)})")
        if size:
            report = _read_body(log).splitlines()
            for label in ("microtech.bin binary size", "Total image size"):
                last = next((line for line in reversed(report) if label in line), None)
                if last:
                    lines.append(f"  {last.strip()}")
        inventory = entry.get("flash_inventory", {})
        if inventory.get("complete") is False:
            lines.extend(f"  [WARN] flash inventory: {issue}" for issue in inventory["issues"])
        if coredump:
            lines.append(f"  coredump: enabled ({_rel(sdkconfig)})")
        elif actual_coredump:
            lines.append(
                "  [WARN] coredump is still enabled by the local sdkconfig; "
                "use `build idf --coredump` or reset that local setting")
        if actual_display:
            lines.append(f"  display diagnostics: enabled ({_rel(sdkconfig)})")
        return 0, lines, log, seconds
    return rc, _build_summary("idf", rc, seconds, log), log, seconds


def _junit_results(path: Path) -> tuple[int, list[tuple[str, str]], int]:
    total = 0
    failed: list[tuple[str, str]] = []
    skipped = 0
    root = ET.parse(path).getroot()
    for case in root.iter("testcase"):
        total += 1
        name = case.get("name") or "unnamed"
        problem = case.find("failure")
        if problem is None:
            problem = case.find("error")
        if problem is not None:
            detail = (problem.text or problem.get("message") or "").strip()
            output = case.findtext("system-out", "").strip()
            if not problem.text and output:
                detail = "\n".join([detail, *_tail(output, 10)])
            failed.append((name, detail))
        if case.find("skipped") is not None:
            skipped += 1
    return total, failed, skipped


def _load_last_test_log(build: Path) -> str:
    path = build / "Testing" / "Temporary" / "LastTest.log"
    return _read_log(path) if path.is_file() else ""


def _test_summary(alias: str, rc: int, seconds: float, build: Path,
                  xml: Path) -> list[str]:
    total = 0
    failed: list[tuple[str, str]] = []
    skipped = 0
    if xml.is_file():
        try:
            total, failed, skipped = _junit_results(xml)
        except ET.ParseError:
            total = 0
    if total == 0:
        text = _read_body(xml.with_suffix(".log")) or _load_last_test_log(build)
        lines = [f"[FAIL] test {alias} no tests found (rc={rc}, {seconds:.1f}s)"]
        lines.extend(_tail(text, 20))
        return lines
    if rc == 0 and not failed:
        extra = f", {skipped} skipped" if skipped else ""
        return [f"[PASS] test {alias} {total}/{total} ({seconds:.1f}s{extra})"]
    if not failed:
        return [
            f"[FAIL] test {alias} rc={rc} ({seconds:.1f}s)",
            *_tail(_load_last_test_log(build), 30),
        ]
    lines = [
        f"[FAIL] test {alias} {total - len(failed)}/{total} "
        f"({seconds:.1f}s)"
    ]
    for name, detail in failed[:5]:
        lines.append(f"FAILED {name}")
        detail_lines = [line for line in detail.splitlines() if line.strip()]
        lines.extend("  " + line[:300] for line in detail_lines[:12])
        if len(detail_lines) > 12:
            lines.append(f"  ... {len(detail_lines) - 12} more lines in log")
    if len(failed) > 5:
        lines.append(f"... {len(failed) - 5} more failing tests in log")
    return lines


def _test_host(suite: Suite, profile: str, clean: bool, timeout: int,
               filter_re: str | None, repeat: str | None,
               full: bool, no_build: bool = False
               ) -> tuple[int, list[str], Path, float]:
    build = _build_dir(suite.alias, profile)
    with _exclusive_lock(build.parent / ".lock"):
        return _test_host_locked(suite, profile, build, clean, timeout,
                                 filter_re, repeat, no_build)


def _test_host_locked(suite: Suite, profile: str, build: Path, clean: bool,
                      timeout: int, filter_re: str | None, repeat: str | None,
                      no_build: bool) -> tuple[int, list[str], Path, float]:
    if no_build:
        if not (build / "CTestTestfile.cmake").is_file():
            raise UsageError(
                f"build/agent/host/{suite.alias}/{profile} is not configured; "
                "run `mt.py build` or `mt.py test` without --no-build first"
            )
        build_lines: list[str] = []
        build_seconds = 0.0
    else:
        rc, build_lines, build_log, build_seconds = _build_host_locked(
            suite, profile, build, clean, timeout
        )
        if rc != 0:
            return rc, build_lines, build_log, build_seconds
    log = _new_log(f"test-{suite.alias}-{profile}")
    # CTest resolves relative JUnit paths under --test-dir, including when
    # MT_LOG_ROOT was passed as a relative path by a matrix caller.
    xml = log.with_suffix(".xml").resolve()
    cmd = [
        "ctest", "--test-dir", str(build), "--no-tests=error",
        "--output-on-failure", "--output-junit", str(xml),
    ]
    if filter_re:
        cmd.extend(["-R", filter_re])
    if repeat:
        cmd.extend(["--repeat", repeat])
    rc, seconds, _ = _run(cmd, log, timeout)
    summary = _test_summary(suite.alias, rc, seconds, build, xml)
    if rc == 0 and summary[0].startswith("[FAIL]"):
        rc = 1
    if build_lines and "0 warnings" not in build_lines[0]:
        summary.insert(1, build_lines[0])
    return (
        rc,
        summary,
        log,
        build_seconds + seconds,
    )


def _py_summary(groups: list[str], rc: int, seconds: float,
                log: Path) -> list[str]:
    text = _read_body(log)
    group_lines = [line for line in text.splitlines() if re.fullmatch(
        r"\[(?:PASS|FAIL|SKIP)\] [\w-]+ (?:tests=\d+ skipped=\d+ )?duration=[\d.]+s", line)]
    if rc == 0:
        if group_lines and all(line.startswith("[SKIP]") for line in group_lines):
            return group_lines
        return group_lines + [
            f"[PASS] py {' '.join(groups) if groups else 'all'} ({seconds:.1f}s)"
        ]
    lines = group_lines + [
        f"[FAIL] py {' '.join(groups) if groups else 'all'} ({seconds:.1f}s)"
    ]
    start = None
    for index, line in enumerate(text.splitlines()):
        if line.startswith("FAIL:") or line.startswith("ERROR:"):
            start = index
            break
    if start is None:
        lines.extend(_tail(text))
    else:
        trace = text.splitlines()[start:]
        end = next((index for index, line in enumerate(trace[2:], 2)
                    if line and set(line) in ({'-'}, {'='})), len(trace))
        lines.extend(trace[:end])
    return lines


def _fmt_repos() -> list[Path]:
    repos = [ROOT]
    try:
        output = subprocess.check_output(
            ["git", "-C", str(ROOT), "config", "--file", ".gitmodules",
             "--get-regexp", r"^submodule\..*\.path$"],
            text=True,
            stderr=subprocess.DEVNULL,
            timeout=5,
        )
    except (OSError, subprocess.SubprocessError):
        return repos
    for line in output.splitlines():
        parts = line.split()
        if len(parts) < 2:
            continue
        path = ROOT / parts[1]
        if (path / ".git").exists():
            repos.append(path)
    return repos


def _changed_sources(repo: Path, use_all: bool) -> list[str]:
    commands = [["ls-files"]] if use_all else [
        ["diff", "--name-only"], ["diff", "--cached", "--name-only"],
        ["ls-files", "--others", "--exclude-standard"],
    ]
    files = set()
    for command in commands:
        output = subprocess.check_output(["git", "-C", str(repo), *command,
                                          "-z", "--", "*.c", "*.h"], timeout=10)
        files.update(repo / os.fsdecode(name) for name in output.split(b"\0") if name)
    return [str(path) for path in sorted(files) if path.is_file() and not path.is_symlink()
            and not format_sources.excluded(path.relative_to(ROOT))]


def _run_fmt(names: list[str], use_all: bool, check: bool, timeout: int) -> tuple[int, list[str], Path, float]:
    if (not check and not names) or (use_all and (not check or names)):
        raise UsageError("use fmt <paths> to write, or fmt --check [--all | <paths>]")
    log = _new_log("fmt")
    started = time.monotonic()
    try:
        paths = names or [path for repo in _fmt_repos() for path in _changed_sources(repo, use_all)]
        files = format_sources.select_sources(ROOT, paths, git_selected=not names)
        if not files:
            log.touch(mode=0o600)
            return 0, ["[PASS] fmt (0 files)"], log, 0.0
        cmd = format_sources.format_command(files, check)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        raise UsageError(str(error)) from error
    rc, _, _ = _run(cmd, log, timeout)
    lines = [f"[{'FAIL' if rc else 'PASS'}] fmt {'check' if check else 'format'} ({len(files)} files)"]
    if rc:
        output = _read_body(log).splitlines()
        formatted = [line for line in output if line.startswith("Formatted ")]
        errors = [line for line in output if line.strip() and not line.startswith(("Unchanged ", "Formatted "))]
        lines.extend((errors + formatted)[:20] or output[-20:])
    return rc, lines, log, time.monotonic() - started


def _git_run(repo: Path, args: list[str], log: Path,
             timeout: int = 120) -> tuple[int, str]:
    rc, _, _ = _run(
        ["git", "-C", str(repo), "--no-pager", "-c", "color.ui=false", *args],
        log,
        timeout,
        append=log.exists(),
    )
    return rc, _read_body(log)


def _git_status(repo: Path, submodules: bool) -> tuple[int, list[str], Path, float]:
    started = time.monotonic()
    log = _new_log("git-status")
    rc, text = _git_run(repo, ["status", "--short", "--branch"], log)
    if not submodules:
        return rc, text.splitlines(), log, time.monotonic() - started
    lines = [line for line in text.splitlines() if not line.startswith("# command:")]
    if not lines:
        lines = ["[PASS] git status clean"]
    else:
        lines = ["git status:", *lines]

    sub_log = log.with_name(log.stem + "-sub.log")
    _git_run(repo, ["submodule", "status", "--recursive"], sub_log)
    subs = [
        line for line in _read_body(sub_log).splitlines()
        if not line.startswith("# ")
    ]
    if subs:
        lines.append("submodules:")
        lines.extend(subs)
        for entry in subs:
            parts = entry.split()
            if len(parts) < 2 or entry.startswith("-"):
                continue
            path = repo / parts[1]
            if not (path / ".git").exists():
                continue
            dirty = subprocess.run(
                ["git", "-C", str(path), "status", "--porcelain"],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                timeout=10,
                check=False,
            ).stdout.splitlines()
            if dirty:
                lines.append(f"  dirty {parts[1]}:")
                lines.extend(f"    {line}" for line in dirty[:5])
                if len(dirty) > 5:
                    lines.append(f"    ... {len(dirty) - 5} more paths")
    return rc, lines, log, time.monotonic() - started


def _git_diff(repo: Path, args: argparse.Namespace) -> tuple[int, list[str], Path, float]:
    started = time.monotonic()
    log = _new_log("git-diff")
    cmd = ["diff"]
    if args.staged:
        cmd.append("--cached")
    if args.check:
        cmd.append("--check")
    elif args.patch:
        cmd.extend(["-U2"])
    else:
        cmd.append("--stat")
    if args.paths:
        cmd.extend(["--", *args.paths])
    rc, text = _git_run(repo, cmd, log)
    body = [
        line for line in text.splitlines() if not line.startswith("# ")
    ]
    if args.check:
        if rc == 0:
            lines = ["[PASS] git diff --check clean"]
        else:
            lines = ["[FAIL] git diff --check", *body]
    elif not body:
        lines = ["[PASS] git diff clean"]
    elif args.patch:
        lines = body
        if len(lines) > PATCH_MAX_LINES and not args.full:
            lines = lines[:PATCH_MAX_LINES] + [
                f"... [patch truncated at {PATCH_MAX_LINES} lines; see log]"
            ]
    else:
        lines = body
    return rc, lines, log, time.monotonic() - started


def _git_log(repo: Path, count: int) -> tuple[int, list[str], Path, float]:
    started = time.monotonic()
    log = _new_log("git-log")
    rc, text = _git_run(
        repo, ["log", "--oneline", "--no-decorate", f"-n{count}"], log
    )
    lines = [
        line for line in text.splitlines() if not line.startswith("# ")
    ] or ["[PASS] no commits"]
    return rc, lines, log, time.monotonic() - started


def _git_show(repo: Path, rev: str, patch: bool) -> tuple[int, list[str], Path, float]:
    started = time.monotonic()
    log = _new_log("git-show")
    cmd = ["show", rev] if patch else ["show", "--stat", rev]
    rc, text = _git_run(repo, cmd, log)
    lines = [
        line for line in text.splitlines() if not line.startswith("# ")
    ]
    if patch and len(lines) > PATCH_MAX_LINES:
        lines = lines[:PATCH_MAX_LINES] + [
            f"... [patch truncated at {PATCH_MAX_LINES} lines; see log]"
        ]
    return rc, lines, log, time.monotonic() - started


def _context_targets(context: object) -> str:
    if not isinstance(context, dict):
        context = {}
    return (f"target={context.get('target', 'unknown')} "
            f"config_target={context.get('config_target', 'unknown')}")


def _sim_summary(rc: int, seconds: float, log: Path,
                 log_dir: Path) -> list[str]:
    text = _read_body(log)
    lines_in = text.splitlines()
    passed: list[str] = []
    failed: list[str] = []
    detail: dict[str, list[str]] = {}
    current: str | None = None
    for line in lines_in:
        match = re.match(r"^(\S+\.json)\s+(PASS|FAIL)\s*$", line)
        if match:
            current = match.group(1)
            if match.group(2) == "PASS":
                passed.append(current)
            else:
                failed.append(current)
                detail.setdefault(current, [])
            continue
        if current and line.strip().startswith("- "):
            detail.setdefault(current, []).append(line.strip())
    try:
        context = json.loads((log_dir / "build-context.json").read_text())
    except (OSError, ValueError):
        context = {}
    targets = _context_targets(context)
    if rc == 0 and not failed:
        return [
            f"[PASS] sim {len(passed)}/{len(passed)} scenarios "
            f"({seconds:.1f}s)",
            targets,
            f"logs: {_rel(log_dir)}",
        ]
    lines = [
        f"[FAIL] sim rc={rc} ({len(passed)} passed, {len(failed)} failed, "
        f"{seconds:.1f}s)"
    ]
    for name in failed[:5]:
        lines.append(f"FAILED {name}")
        lines.extend(f"  {item}" for item in detail.get(name, [])[:8])
    if not failed:
        lines.extend(_tail(text, 20))
    return lines + [targets, f"logs: {_rel(log_dir)}"]



def _ui_summary(rc: int, seconds: float, report: Path,
                shots: Path, log: Path) -> list[str]:
    if report.is_file():
        try:
            data = json.loads(report.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            data = None
        if (not isinstance(data, dict) or type(data.get("checked")) is not int or
                type(data.get("snapshots")) is not int or data["snapshots"] < 0 or
                not isinstance(data.get("failures"), list) or
                not isinstance(data.get("hardware_only", []), list)):
            return ["[FAIL] ui invalid report", f"report: {_rel(report)}"]
        checked = data["checked"]
        snapshots = data["snapshots"]
        failures = list(data["failures"])
        if checked <= 0:
            failures.append("no states verified")
        skipped = len(data.get("hardware_only", []))
        targets = _context_targets(data.get("build_context"))
        build_context_error = data.get("build_context_error")
        if (build_context_error and
                not any(str(item).startswith("build-context:")
                        for item in failures)):
            failures.append("build-context: %s" % build_context_error)
        if rc == 0 and not failures and snapshots != checked:
            failures.append("expected one snapshot per verified state")
        if rc == 0 and not failures:
            return [
                f"[PASS] ui {checked} states (snapshots={snapshots}, "
                f"hardware-only={skipped}, {seconds:.1f}s)",
                targets,
                f"shots: {_rel(shots)}",
            ]
        lines = [
            f"[FAIL] ui {checked} states, {snapshots} snapshots, "
            f"{len(failures)} failures, hardware-only={skipped} ({seconds:.1f}s)"
        ]
        lines.extend(f"  - {failure}" for failure in failures[:10])
        if len(failures) > 10:
            lines.append(f"  ... {len(failures) - 10} more failures in report")
        return lines + [targets, f"shots: {_rel(shots)}"]
    return [
        f"[FAIL] ui rc={rc} ({seconds:.1f}s); no report produced",
        *_tail(_read_body(log), 20),
        f"shots: {_rel(shots)}",
    ]


def _device_build_meta() -> dict[str, object]:
    meta: dict[str, object] = {
        "build_dir": str(ROOT / "build"),
        "target": "",
        "product": "",
        "app_version": "",
        "elf_sha256": "",
        "app_bin": "",
        "app_elf": "",
    }
    build_dir = ROOT / "build"
    description = build_dir / "project_description.json"
    if description.is_file():
        try:
            data = json.loads(description.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            data = {}
        if isinstance(data, dict):
            raw_build_dir = data.get("build_dir")
            if isinstance(raw_build_dir, str) and raw_build_dir:
                candidate = Path(raw_build_dir).expanduser()
                build_dir = (candidate if candidate.is_absolute()
                             else ROOT / candidate)
            meta["build_dir"] = str(build_dir)
            meta["target"] = data.get("target", "")
            meta["app_version"] = data.get("project_version", "")
            for key in ("app_bin", "app_elf"):
                name = data.get(key)
                if isinstance(name, str) and name:
                    candidate = Path(name).expanduser()
                    meta[key] = str(candidate if candidate.is_absolute()
                                    else build_dir / candidate)
    profile = build_dir / "mt_product_profile.h"
    if profile.is_file():
        for line in profile.read_text(encoding="utf-8",
                                      errors="replace").splitlines():
            prefix = '#define MT_PRODUCT_NAME "'
            if line.startswith(prefix):
                meta["product"] = line[len(prefix):].split('"', 1)[0]
                break
    if not meta["target"]:
        sdkconfig = build_dir / "config/sdkconfig.h"
        if not sdkconfig.is_file():
            sdkconfig = build_dir / "gen_inc/sdkconfig.h"
        if sdkconfig.is_file():
            match = re.search(r'^#define CONFIG_IDF_TARGET "([^"]+)"',
                              sdkconfig.read_text(encoding="utf-8",
                                                  errors="replace"),
                              re.MULTILINE)
            if match:
                meta["target"] = match.group(1)
    app_bin = str(meta.get("app_bin", ""))
    if app_bin and Path(app_bin).is_file() and not meta["elf_sha256"]:
        try:
            result = subprocess.run(
                [sys.executable, "-m", "esptool", "image-info", app_bin],
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                timeout=20,
                check=False,
            )
            text = result.stdout or ""
            match = re.search(r"^App version:\s*(.+)$", text, re.MULTILINE)
            if match:
                meta["app_version"] = match.group(1).strip()
            match = re.search(r"^ELF file SHA256:\s*([0-9a-fA-F]+)$",
                              text, re.MULTILINE)
            if match:
                meta["elf_sha256"] = match.group(1).lower()
        except (OSError, subprocess.SubprocessError):
            pass
    return meta


def _device_serial_ports() -> list[dict[str, str]]:
    try:
        ports = mosaico.serial_ports()
    except mosaico.PortScanError:
        return []
    except ImportError:
        dev = Path("/dev")
        return [{"device": str(path), "description": "serial"}
                for pattern in ("ttyUSB*", "ttyACM*")
                for path in sorted(dev.glob(pattern))]
    return [
        {"device": port.device, "description": port.description or ""}
        for port in ports
    ]


def _device_preferred_ports(ports: list[dict[str, str]]) -> list[dict[str, str]]:
    """Prefer USB-backed ports over anonymous legacy ttyS entries."""
    return [
        port for port in ports
        if port["device"].startswith(("/dev/ttyACM", "/dev/ttyUSB", "/dev/cu."))
        or port["description"].strip().lower() not in ("", "n/a")
    ]


def _device_port(explicit: str | None, required: bool = False) -> str | None:
    if explicit:
        return explicit
    ports = _device_serial_ports()
    preferred = _device_preferred_ports(ports)
    if len(preferred) == 1:
        return preferred[0]["device"]
    if len(preferred) > 1 and required:
        listing = ", ".join(f"{item['device']} ({item['description']})"
                            for item in preferred)
        raise UsageError(f"multiple serial ports found: {listing}; pass --port")
    if len(ports) == 1:
        return ports[0]["device"]
    if not ports:
        if required:
            raise UsageError("no serial port found; connect a board or pass --port")
        return None
    if not required:
        return None
    listing = ", ".join(f"{item['device']} ({item['description']})"
                        for item in ports)
    raise UsageError(f"multiple serial ports found: {listing}; pass --port")


def _device_partition_info(build_dir: Path | None = None) -> dict[str, str]:
    table_name = "partitions_16m_single_app_res_data.csv"
    build_dir = build_dir or ROOT / "build"
    sdkconfig = build_dir / "config/sdkconfig.h"
    if not sdkconfig.is_file():
        sdkconfig = build_dir / "gen_inc/sdkconfig.h"
    if sdkconfig.is_file():
        match = re.search(
            r'^#define CONFIG_PARTITION_TABLE_CUSTOM_FILENAME "([^"]+)"',
            sdkconfig.read_text(encoding="utf-8", errors="replace"),
            re.MULTILINE,
        )
        if match:
            table_name = match.group(1)
    table = ROOT / table_name
    if not table.is_file():
        return {}
    for line in table.read_text(encoding="utf-8", errors="replace").splitlines():
        parts = [part.strip() for part in line.split(",")]
        if len(parts) >= 5 and parts[:3] == ["coredump", "data", "coredump"]:
            return {"offset": parts[3], "size": parts[4]}
    return {}


def _device_config_header(build_dir: Path) -> str:
    sdkconfig = build_dir / "config/sdkconfig.h"
    if not sdkconfig.is_file():
        sdkconfig = build_dir / "gen_inc/sdkconfig.h"
    if not sdkconfig.is_file():
        return ""
    return sdkconfig.read_text(encoding="utf-8", errors="replace")


def _device_display_config(build_dir: Path) -> dict[str, int | bool | None]:
    header = _device_config_header(build_dir)

    def number(symbol: str) -> int | None:
        match = re.search(rf"^#define {symbol} (\d+)$", header, re.MULTILINE)
        return int(match[1]) if match else None

    return {
        "diagnostics": number("CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS") == 1,
        "partial_buffer_height": number("CONFIG_APP_MANAGER_LVGL_PARTIAL_BUFFER_HEIGHT"),
        "glyph_count": number("CONFIG_LV_FREETYPE_CACHE_FT_GLYPH_CNT"),
    }


def _device_coredump_enabled(build_dir: Path | None = None) -> bool:
    header = _device_config_header(build_dir or ROOT / "build")
    return "#define CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH 1" in header.splitlines()


def _device_monitor_command(port: str, reset: bool, elf: Path,
                            timestamps: bool = True) -> list[str]:
    meta = _device_build_meta()
    command = [
        sys.executable, "-m", "esp_idf_monitor", str(elf),
        "--port", port,
        "--baud", "115200",
        "--target", str(meta.get("target") or "esp32s31"),
        "--decode-panic", "backtrace",
        "--decode-coredumps", "info",
    ]
    if timestamps:
        command.append("--timestamps")
    if not reset:
        command.append("--no-reset")
    return command


def _run_with_input(cmd: list[str], log_path: Path, timeout: float | None,
                    script: str | None) -> tuple[int, float, int]:
    started = time.monotonic()
    with _open_log(log_path) as fh:
        fh.write(f"# command: {' '.join(cmd)}\n")
        fh.write(f"# cwd: {ROOT}\n\n")
        fh.flush()
        proc = subprocess.Popen(
            cmd,
            cwd=str(ROOT),
            stdout=fh,
            stderr=subprocess.STDOUT,
            stdin=subprocess.PIPE if script is not None else subprocess.DEVNULL,
            text=True,
            errors="replace",
            env=_base_env(),
            start_new_session=True,
        )
        try:
            # communicate() owns the stdin write and wait loop, so a child that
            # stops reading cannot block the wrapper past its timeout.
            proc.communicate(input=script, timeout=timeout)
            rc = proc.returncode if proc.returncode is not None else 0
        except subprocess.TimeoutExpired:
            rc = 124
            _terminate(proc)
            fh.write(f"\n# timeout after {timeout}s\n")
        except KeyboardInterrupt:
            _terminate(proc)
            raise
        finally:
            if proc.stdin is not None:
                with contextlib.suppress(OSError):
                    proc.stdin.close()
    return rc, time.monotonic() - started, log_path.stat().st_size


def _run_streaming(cmd: list[str], log_path: Path,
                   timeout: float | None = None) -> tuple[int, float, int]:
    """Run a monitor in the foreground while mirroring output to its log."""
    started = time.monotonic()
    with _open_log(log_path) as fh:
        fh.write(f"# command: {' '.join(cmd)}\n")
        fh.write(f"# cwd: {ROOT}\n\n")
        fh.flush()
        proc = subprocess.Popen(
            cmd,
            cwd=str(ROOT),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            stdin=subprocess.DEVNULL,
            text=False,
            env=_base_env(),
            start_new_session=True,
        )
        rc: int | None = None
        decoder = codecs.getincrementaldecoder("utf-8")(errors="replace")

        def emit(text: str) -> None:
            if not text:
                return
            fh.write(text)
            fh.flush()
            sys.stdout.write(text)
            sys.stdout.flush()

        try:
            assert proc.stdout is not None
            while True:
                if timeout is not None:
                    remaining = timeout - (time.monotonic() - started)
                    if remaining <= 0:
                        rc = 124
                        _terminate(proc)
                        fh.write(f"\n# timeout after {timeout}s\n")
                        break
                    wait = min(0.5, remaining)
                else:
                    wait = 0.5
                ready, _, _ = select.select([proc.stdout], [], [], wait)
                if not ready:
                    continue
                # Reading a chunk instead of readline() keeps a half-written
                # serial line from blocking past the timeout: select() only
                # guarantees that some bytes are available, not a full line.
                chunk = os.read(proc.stdout.fileno(), 4096)
                if not chunk:
                    # A multi-byte character split across the last read is
                    # still buffered in the incremental decoder. Flush it so
                    # the log contains exactly the bytes the monitor emitted.
                    emit(decoder.decode(b"", final=True))
                    break
                emit(decoder.decode(chunk))
            if rc is None:
                rc = proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            rc = 124
            _terminate(proc)
            fh.write(f"\n# timeout after {timeout}s\n")
        except KeyboardInterrupt:
            _terminate(proc)
            raise
        finally:
            if proc.stdout is not None:
                with contextlib.suppress(OSError):
                    proc.stdout.close()
    return rc if rc is not None else 124, time.monotonic() - started, \
        log_path.stat().st_size


def _device_status_data(args: argparse.Namespace) -> dict[str, object]:
    meta = _device_build_meta()
    build = Path(str(meta.get("build_dir") or ROOT / "build"))
    ports = _device_serial_ports()
    port = _device_port(args.port, required=bool(args.probe))
    data: dict[str, object] = {
        "port": port,
        "ports": ports,
        "build_dir": meta.get("build_dir", ""),
        "target": meta.get("target", ""),
        "product": meta.get("product", ""),
        "app": {
            "version": meta.get("app_version", ""),
            "elf_sha256": meta.get("elf_sha256", ""),
            "bin": meta.get("app_bin", ""),
            "elf": meta.get("app_elf", ""),
        },
        "display": _device_display_config(build),
        "coredump": {
            "enabled": _device_coredump_enabled(build),
            **_device_partition_info(build),
        },
    }
    app = data["app"]
    data["build_ready"] = bool(
        data["target"] and app["version"] and app["elf_sha256"] and
        app["bin"] and Path(str(app["bin"])).is_file() and
        app["elf"] and Path(str(app["elf"])).is_file()
    )
    if args.probe:
        if not port:
            raise UsageError("--probe needs a serial port; pass --port")
        if data["target"] == mosaico.TARGET:
            data["probe"] = mosaico.probe(port)
            return data
        log = _new_log("device-probe")
        rc, _, _ = _run(
            [sys.executable, "-m", "esptool", "--port", port, "read-mac"],
            log, 30,
        )
        probe: dict[str, str] = {}
        if rc == 0:
            match = re.search(r"(?:[0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}",
                              _read_body(log))
            probe["mac"] = match.group(0) if match else ""
        else:
            probe["error"] = "MAC probe failed"
        chip_log = _new_log("device-probe-chip")
        chip_rc, _, _ = _run(
            [sys.executable, "-m", "esptool", "--port", port, "chip-id"],
            chip_log, 30,
        )
        if chip_rc == 0:
            chip_text = _read_body(chip_log)
            match = re.search(r"Chip type:\s*([^\n(]+)", chip_text,
                              re.IGNORECASE)
            if match:
                probe["chip"] = match.group(1).strip()
            else:
                match = re.search(r"Chip ID:\s*([^\s]+)", chip_text,
                                  re.IGNORECASE)
                probe["chip"] = match.group(1) if match else ""
        else:
            probe["chip_error"] = "chip probe failed"
        data["probe"] = probe
    return data


def _device_probe_ok(data: dict[str, object]) -> bool:
    probe = data.get("probe")
    if not isinstance(probe, dict):
        return False
    mac = probe.get("mac")
    chip = probe.get("chip")
    if not mac or not chip:
        return False
    target = str(data.get("target") or "")
    if not target:
        return False
    normalize = lambda value: re.sub(r"[^a-z0-9]", "", value.lower())
    return normalize(target) == normalize(str(chip))


def _cmd_device_status(args: argparse.Namespace) -> int:
    data = _device_status_data(args)
    probe_failed = bool(args.probe) and not _device_probe_ok(data)
    build_failed = not bool(data.get("build_ready"))
    failed = probe_failed or build_failed
    if args.json:
        print(json.dumps(data, ensure_ascii=False, indent=1))
        return 1 if failed else 0
    app = data["app"]
    coredump = data["coredump"]
    print("[FAIL] device status" if failed else "[PASS] device status")
    print(f"  port: {data['port'] or '-'}")
    print(f"  target: {data['target']}  product: {data['product']}")
    print(f"  app: version={app['version']} elf={app['elf_sha256'][:16]}")
    print(f"  bin: {app['bin']}")
    print(f"  coredump: enabled={coredump['enabled']} "
          f"offset={coredump.get('offset', '-')} size={coredump.get('size', '-')}")
    if "probe" in data:
        probe = data["probe"]
        print(f"  probe: {probe}")
    if build_failed:
        print("  local build: incomplete (build and flash identity cannot be read)")
    return 1 if failed else 0


def _monitor_connection_failed(body: str) -> bool:
    for line in body.splitlines():
        stripped = line.strip()
        if (stripped.startswith("Could not configure port") or
                stripped.startswith("Failed to open port")):
            return True
        if (stripped.startswith("--- ERROR: Connection to") and
                " failed" in stripped):
            return True
    return False


def _normalize_monitor_rc(rc: int, log: Path) -> int:
    """Map esp-idf-monitor's non-fatal exits to wrapper statuses."""
    body = _read_body(log)
    if _monitor_connection_failed(body):
        return 1
    if rc == 110 and "Expect pattern" in body and "timed out" in body:
        return 124
    return rc


def _device_monitor_lines(rc: int, log: Path, expect: str | None,
                          require_output: bool = False) -> list[str]:
    body = _read_body(log)
    output_lines = [
        line for line in body.splitlines()
        if line.strip() and
        not line.lstrip().startswith("---") and
        "Command:" not in line and
        "Expect pattern" not in line
    ]
    match_lines = [_strip_monitor_timestamp(line) for line in output_lines]
    message_lines = [_strip_monitor_message_prefix(line) for line in match_lines]
    if _monitor_connection_failed(body):
        lines = ["[FAIL] device monitor: serial connection failed"]
    elif rc == 0 and expect is None:
        if output_lines or not require_output:
            lines = ["[PASS] device logs"]
        else:
            lines = ["[FAIL] device logs: no serial output captured"]
    elif rc == 0 and expect is not None:
        candidates = [*match_lines, *message_lines]
        if any(re.search(expect, line) for line in candidates):
            lines = [f"[PASS] device monitor matched {expect!r}"]
        else:
            lines = [f"[FAIL] device monitor did not find {expect!r} in output"]
    elif rc == 124:
        suffix = f" after {expect!r}" if expect is not None else ""
        lines = [f"[TIMEOUT] device monitor{suffix}"]
    elif rc == 130:
        lines = ["[INTERRUPTED] device monitor stopped by user"]
    else:
        lines = [f"[FAIL] device monitor rc={rc}"]
    lines.extend(f"  {line}" for line in _tail(body, 12))
    return lines


_NORMAL_BOOT_REASONS = watch_store.NORMAL_REASONS
_MONITOR_TIMESTAMP_RE = re.compile(
    r"^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}:\d{2}(?:[.,]\d+)?\s+"
)
_MONITOR_MESSAGE_RE = re.compile(r"^[A-Z] \(\d+\) [^:]+: ")


def _strip_monitor_timestamp(line: str) -> str:
    return _MONITOR_TIMESTAMP_RE.sub("", line, count=1)


def _strip_monitor_message_prefix(line: str) -> str:
    return _MONITOR_MESSAGE_RE.sub("", line, count=1)


def _boot_banner(log: Path) -> dict[str, str] | None:
    matches = list(re.finditer(
        r"boot id=([0-9a-fA-F]+)\s+reason=(\S+)\s+version=(\S+)\s+"
        r"elf=([0-9a-fA-F]+)\s+partition=(\S+)",
        _read_body(log),
    ))
    if not matches:
        return None
    match = matches[-1]
    return {
        "id": match.group(1).lower(),
        "reason": match.group(2),
        "version": match.group(3),
        "elf": match.group(4).lower(),
        "partition": match.group(5),
    }


def _boot_banner_check(log: Path, meta: dict[str, object]) -> tuple[list[str], bool]:
    """Validate the newest boot banner against the local build identity."""
    banner = _boot_banner(log)
    if banner is None:
        return ["[FAIL] malformed boot banner"], False
    lines = [
        "  boot: id=%s reason=%s version=%s elf=%s partition=%s" %
        (banner["id"], banner["reason"], banner["version"],
         banner["elf"], banner["partition"])
    ]
    issues: list[str] = []
    if banner["reason"] not in _NORMAL_BOOT_REASONS:
        issues.append("abnormal reset reason %s" % banner["reason"])
    expected_elf = str(meta.get("elf_sha256") or "").lower()
    booted_elf = banner["elf"]
    if not expected_elf:
        issues.append("local ELF SHA256 unavailable")
    elif not (booted_elf == expected_elf or
              (booted_elf and expected_elf.startswith(booted_elf))):
        issues.append(
            "booted ELF does not match local build "
            "(expected %s, booted %s)" % (expected_elf, booted_elf))
    if not banner["partition"] or banner["partition"] == "unknown":
        issues.append("boot partition is unknown")
    expected_version = str(meta.get("app_version") or "")
    if expected_version and banner["version"] != expected_version:
        issues.append(
            "booted version %s does not match local %s" %
            (banner["version"], expected_version))
    if issues:
        lines.extend("[FAIL] %s" % issue for issue in issues)
        return lines, False
    lines.append("  elf matches local build")
    return lines, True


def _mosaico_read(port: str, log: Path, reset: bool, seconds: float | None,
                  *, follow: bool = False, expect: str | None = None,
                  watch: device_watch.Client | None = None, since: float | None = None) -> int:
    """CDC needs asserted DTR for log delivery. Monitor reset pulses are unsafe here."""
    def matches(line: str) -> bool:
        raw = _strip_monitor_timestamp(_strip_ansi(line))
        return any(re.search(expect, text) for text in (raw, _strip_monitor_message_prefix(raw)))

    try:
        match = matches if expect is not None else None
        if watch:
            cursor = watch.request("reset" if reset else "status")

            def chunks():
                if since is not None:
                    session = watch.device / "sessions" / cursor["session"]
                    yield from watch_store.history(watch.device, since,
                                                   (session, cursor["index"], cursor["offset"]))
                    if not follow:
                        return
                yield from watch.chunks(cursor, seconds)

            ok = mosaico.consume(chunks(), log, boot=False, follow=follow, match=match)
        else:
            port = mosaico.console(port, reset=reset)
            ok = mosaico.capture(port, log, seconds, boot=False, follow=follow, match=match)
        return 0 if ok else 124
    except OSError as error:
        with _open_log(log, append=True) as stream:
            stream.write(f"\nCDC capture failed: {error}\n")
        return 1


def _mosaico_boot_check(log: Path, meta: dict[str, object], *,
                        software_reset: bool = False) -> tuple[list[str], bool]:
    lines, ok = _boot_banner_check(log, meta)
    banner = _boot_banner(log) or {}
    body = _read_body(log)
    current = body.rpartition("boot id=")[2]
    if (banner.get("partition") != "factory" or body.count("boot id=") != 1 or
            f"runtime ready: {mosaico.PRODUCT}" not in current or
            "runtime startup failed" in body):
        lines.append("[FAIL] expected one Mosaico factory boot and a ready runtime")
        ok = False
    if software_reset and banner.get("reason") != "SW":
        lines.append("[FAIL] expected software restart")
        ok = False
    return lines, ok


def _watch_log_summary(log: Path, rc: int, pattern: re.Pattern | None) -> tuple[int, list[str]]:
    """Bound memory for a full history replay or a long --follow capture."""
    tail = deque(maxlen=12)
    matches = []
    seen = False
    with log.open(encoding="utf-8", errors="replace") as stream:
        while line := stream.readline(65536):
            line = _strip_ansi(line.rstrip("\r\n"))
            seen |= bool(line.strip())
            if pattern is None:
                tail.append(_cap_line(line))
            elif len(matches) <= SUMMARY_MAX_LINES and pattern.search(line):
                matches.append(_cap_line(line))
    if rc == 0 and not seen:
        return 1, ["[FAIL] device logs: no serial output captured"]
    headline = {0: "[PASS] device logs", 124: "[TIMEOUT] device monitor",
                130: "[INTERRUPTED] device monitor stopped by user"}.get(rc, f"[FAIL] device logs rc={rc}")
    return rc, [headline, *(f"  {line}" for line in (tail if pattern is None else matches))]


def _cmd_device_logs(args: argparse.Namespace) -> int:
    if args.timeout is not None and args.timeout <= 0:
        raise UsageError("--timeout must be greater than zero")
    if not args.follow and args.seconds <= 0:
        raise UsageError("--seconds must be greater than zero")
    pattern = None
    if args.grep:
        try:
            pattern = re.compile(args.grep)
        except re.error as error:
            raise UsageError(f"invalid --grep: {error}") from error
    watch = getattr(args, "watch", None)
    since = None
    if getattr(args, "since", None) is not None:
        duration = re.fullmatch(r"([1-9][0-9]{0,7})([smh]?)", args.since)
        if not duration or args.reset:
            raise UsageError("--since needs a duration such as 30s, 5m or 1h without --reset")
        since = time.time() - int(duration[1]) * {"": 1, "s": 1, "m": 60, "h": 3600}[duration[2]]
        if not watch and args.follow:
            raise UsageError("--since --follow requires an active watch")
    port = args.port if watch or since is not None else _device_port(args.port, required=True)
    meta = {} if watch or since is not None else _device_build_meta()
    elf = Path(str(meta.get("app_elf") or ROOT / "build/microtech.elf"))
    if not watch and since is None and not elf.is_file():
        raise UsageError(f"ELF not found: {_rel(elf)}; build the firmware first")
    log = _new_log("device-logs")
    started = time.monotonic()
    try:
        if since is not None and not watch:
            device = _history_device(args.port)
            mosaico.consume(watch_store.history(device, since), log, boot=False)
            rc = 0
        elif watch or meta.get("target") == mosaico.TARGET:
            seconds = args.timeout if args.follow else min(args.seconds, args.timeout or args.seconds)
            rc = _mosaico_read(port, log, args.reset, seconds, follow=args.follow,
                               watch=watch, since=since)
            if rc == 0 and args.timeout and (args.follow or (since is None and args.timeout < args.seconds)):
                rc = 124
        elif args.follow:
            command = _device_monitor_command(port, args.reset, elf)
            rc, seconds, _ = _run_streaming(command, log,
                                            timeout=args.timeout)
        else:
            command = _device_monitor_command(port, args.reset, elf)
            timeout = (args.timeout if args.timeout is not None
                       else args.seconds + 10)
            rc, seconds, _ = _run_with_input(
                command, log, timeout,
                f"sleep {args.seconds}\nexit\n",
            )
    except KeyboardInterrupt:
        rc = 130
    if watch or since is not None:
        rc, lines = _watch_log_summary(log, rc, pattern)
        return _finish(lines, log, "device logs", "follow" if args.follow else "snapshot", rc, started)
    rc = _normalize_monitor_rc(rc, log)
    # A log capture with no device output is not evidence, even when the
    # monitor process itself exits cleanly (for example on a disconnected
    # board or an incompatible ELF).
    lines = _device_monitor_lines(rc, log, None, require_output=True)
    if rc == 0 and lines and lines[0].startswith("[FAIL]"):
        rc = 1
    if pattern is not None:
        body = _read_body(log)
        # --grep is a filter, not a second copy of the log: keep the status
        # headline and only the matching output lines.
        lines = lines[:1] + [
            f"  {line}" for line in body.splitlines() if pattern.search(line)
        ]
    return _finish(lines, log, "device logs",
                   "follow" if args.follow else "snapshot", rc, started)


def _monitor_command_expect(expect: str) -> str:
    """Remove only the outer anchors that the monitor cannot see past its
    ANSI/log prefix; the wrapper still applies the original regex to cleaned
    output lines."""
    pattern = expect
    if pattern.startswith("^"):
        pattern = pattern[1:]
    if pattern.endswith("$") and not pattern.endswith("\\$"):
        pattern = pattern[:-1]
    return pattern or ".*"


def _cmd_device_monitor(args: argparse.Namespace) -> int:
    if args.timeout <= 0:
        raise UsageError("--timeout must be greater than zero")
    watch = getattr(args, "watch", None)
    port = _device_port(args.port, required=not watch)
    meta = {} if watch else _device_build_meta()
    elf = Path(str(meta.get("app_elf") or ROOT / "build/microtech.elf"))
    if not watch and not elf.is_file():
        raise UsageError(f"ELF not found: {_rel(elf)}; build the firmware first")
    try:
        re.compile(args.expect)
    except re.error as error:
        raise UsageError(f"invalid --expect expression: {error}") from error
    log = _new_log("device-monitor")
    started = time.monotonic()
    if watch or meta.get("target") == mosaico.TARGET:
        rc = _mosaico_read(port, log, args.reset, args.timeout, expect=args.expect, watch=watch)
    else:
        # Match the raw line so anchored expressions such as ^boot id= work.
        command = _device_monitor_command(port, args.reset, elf, timestamps=False)
        rc, _, _ = _run_with_input(
            command, log, args.timeout + 10,
            "expect --timeout %d %s\n" %
            (args.timeout, _monitor_command_expect(args.expect)),
        )
    rc = _normalize_monitor_rc(rc, log)
    lines = _device_monitor_lines(rc, log, args.expect)
    if rc == 0 and lines and lines[0].startswith("[FAIL]"):
        rc = 1
    return _finish(lines, log, "device monitor", args.expect, rc, started)


def _decode_mosaico(raw: Path, elf: Path, log: Path, timeout: int, core: Path | None,
                    *, append: bool = False) -> int:
    command = [sys.executable, "-m", "esp_coredump", "--chip", mosaico.TARGET,
               "info_corefile", "--core", str(raw), "--core-format", "raw"]
    # IDE terminals can predate the installation of the S31 toolchain.
    name = "riscv32-esp-elf-gdb"
    if not shutil.which(name) and os.getenv("IDF_PATH"):
        manifest = watch_store.read_json(Path(os.environ["IDF_PATH"]) / "tools/tools.json")
        tools = Path(os.environ.get("IDF_TOOLS_PATH", Path.home() / ".espressif"))
        for tool in manifest.get("tools", []):
            if tool.get("name") == name:
                for version in tool["versions"]:
                    gdb = tools / "tools" / name / version["name"] / name / "bin" / name
                    if version["status"] == "recommended" and os.access(gdb, os.X_OK):
                        command += ["--gdb", str(gdb)]
                        break
    if core:
        command += ["--save-core", str(core)]
    return _run(command + [str(elf)], log, timeout, append=append)[0]


def _mosaico_crash(port: str, build: Path, elf: Path, log: Path,
                   timeout: int, save_core: str | None, *,
                   watch: device_watch.Client | None = None,
                   partition: dict | None = None) -> tuple[int, list[str]]:
    """Read the dump in one ROM session. The IDF decoder sees only local files."""
    details = []
    try:
        offset, size = mosaico.coredump_region(partition or _device_partition_info(build))
        probe = mosaico.probe(port)
        with tempfile.TemporaryDirectory(prefix="mt-coredump-") as tmp:
            raw = Path(tmp) / "flash.raw"
            with watch.claim("crash") if watch else contextlib.nullcontext() as cursor:
                if watch and (probe.get("mac") != cursor["mac"] or port != cursor["port"] or
                              probe.get("mode") != cursor["mode"]):
                    raise OSError("device changed before coredump read")
                rom, tool = mosaico.rom_command(port, probe)
                rc, _, _ = _run(tool + ["read-flash", hex(offset), str(size), str(raw)],
                                log, timeout)
                if rc:
                    if watch:
                        raise OSError(f"ROM read failed on {rom} (rc={rc})")
                    return rc, [f"  ROM read failed on {rom}"]
                # The next application may fail to enumerate. Preserve the
                # completed read before waiting for it or launching a decoder.
                invalid = None
                try:
                    mosaico.trim_coredump(raw, size)
                except ValueError as error:
                    invalid = error
                if watch and not invalid:
                    saved = watch_store.save_dump(watch.device, cursor, raw)
                    details.append(f"  raw coredump: {_rel(saved)}")
                    if saved.parent.name == cursor["session"]:
                        details.append("  dump saved without attributing it to a new incident")
                try:
                    console = mosaico.wait_for(probe["mac"], mosaico.APP, 60)
                    details.append(f"  ROM: {rom}  CDC: {console}")
                except OSError as error:
                    # A crashing application may never expose its CDC interface.
                    details.append(f"[WARN] dump read, application unavailable: {error}")
            if invalid:
                raise invalid
            core = Path(tmp) / "decoded.core"
            rc = _decode_mosaico(raw, elf, log, timeout, core if save_core else None, append=True)
            if rc and not watch:
                # Keep evidence when the selected ELF does not match this boot.
                saved = log.with_suffix(".raw")
                raw.chmod(0o600)
                shutil.move(raw, saved)
                details.append(f"  raw coredump: {_rel(saved)}")
            elif not rc and save_core:
                core.chmod(0o600)
                shutil.move(core, save_core)
                details.append(f"  saved core: {save_core}")
            return rc, details
    except (ValueError, OSError) as error:
        with _open_log(log, append=True) as stream:
            stream.write(f"\nCoredump capture failed: {error}\n")
        return 1, details


def _cmd_device_crash(args: argparse.Namespace) -> int:
    if args.timeout <= 0:
        raise UsageError("--timeout must be greater than zero")
    if args.save_core is not None:
        output = Path(args.save_core)
        if not output.parent.is_dir() or not os.access(output.parent, os.W_OK) or output.is_dir():
            raise UsageError("--save-core needs a file in a writable directory")
    if getattr(args, "incident", None) is not None:
        device = _history_device(args.port, incident=args.incident)
        folder = device / "incidents" / str(args.incident)
        raw = folder / "dump.raw"
        event = watch_store.read_json(folder / "incident.json")
        if not raw.is_file() or not event.get("stored_dump"):
            raise UsageError("incident has no associated raw dump")
        image = watch_images.resolve(device, event["stored_dump"]["elf"])
        if not image:
            raise UsageError("matching archived ELF unavailable")
        if args.save_core and output.resolve() in (raw.resolve(), (image / "microtech.elf").resolve()):
            raise UsageError("--save-core would replace the archived input")
        log = _new_log("device-crash")
        started = time.monotonic()
        with tempfile.TemporaryDirectory(prefix="mt-offline-") as tmp:
            core = Path(tmp) / "decoded.core" if args.save_core else None
            rc = _decode_mosaico(raw, image / "microtech.elf", log, args.timeout, core)
            if not rc and core:
                core.chmod(0o600)
                shutil.move(core, args.save_core)
        return _crash_result(rc, log, started, f"incident {args.incident}",
                             [f"  offline ELF: {image.name[:16]}"])
    meta = _device_build_meta()
    build = Path(str(meta.get("build_dir") or ROOT / "build"))
    watch = getattr(args, "watch", None)
    elf = Path(str(meta.get("app_elf") or ROOT / "build/microtech.elf"))
    partition = None
    if watch:
        status = watch.request()
        running = status["boot"].get("elf")
        stored = status["dump"].get("elf")
        image = watch_images.resolve(watch.device, running) if running else None
        if image:
            partition = watch_store.read_json(image / "build-context.json").get("coredump")
            elf = image / "microtech.elf"
        elif meta.get("target") != mosaico.TARGET:
            raise UsageError("Mosaico build or matching archived partition layout required")
        if stored and stored != running:
            dump_image = watch_images.resolve(watch.device, stored)
            if dump_image:
                elf = dump_image / "microtech.elf"
    if not (partition.get("enabled") if partition else _device_coredump_enabled(build)):
        print("[ENV] flash coredump is disabled; build with "
              "`mt.py build idf --coredump` or enable "
              "CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH in local sdkconfig")
        return 2
    port = _device_port(args.port, required=True)
    if not elf.is_file():
        raise UsageError(f"ELF not found: {_rel(elf)}; build the firmware first")
    log = _new_log("device-crash")
    started = time.monotonic()
    timeout = max(args.timeout, 60)
    details = []
    if watch or meta.get("target") == mosaico.TARGET:
        rc, details = _mosaico_crash(port, build, elf, log, timeout, args.save_core,
                                     watch=watch, partition=partition)
    else:
        command = ["idf.py", "-B", str(build), "coredump-info", "-p", port]
        if args.save_core:
            command.extend(["--save-core", args.save_core])
        rc, _, _ = _run(command, log, timeout)
    return _crash_result(rc, log, started, port, details)


def _crash_result(rc: int, log: Path, started: float, port: str, details: list[str]) -> int:
    if rc == 0:
        lines = ["[PASS] coredump decoded"]
    else:
        lines = [f"[FAIL] coredump decode rc={rc}"]
    lines.extend(details)
    body = _read_body(log)
    if rc == 0 and "CURRENT THREAD STACK" in body:
        # The tail lists unrelated tasks and memory segments.
        header, _, stack = body.partition("CURRENT THREAD STACK")
        lines.extend(f"  {line}" for line in header.splitlines()
                     if line.startswith(("Crashed task", "Panic reason:", "Crash happened in")))
        for line in stack.splitlines()[1:]:
            if line.startswith("="):
                break
            if line.startswith("#"):
                lines.append(f"  {line}")
    else:
        lines.extend(f"  {line}" for line in _tail(body, 15))
    return _finish(lines, log, "device crash", port, rc, started)


def _archive_image(device: Path, meta: dict) -> Path:
    build = Path(meta["build_dir"])
    context = watch_store.read_json(build / "build-context.json")
    context.update(target=meta["target"], product=meta["product"],
                   version=meta["app_version"], elf_sha256=meta["elf_sha256"],
                   coredump={"enabled": _device_coredump_enabled(build),
                             **_device_partition_info(build)})
    return watch_images.archive(device, Path(meta["app_elf"]), meta["elf_sha256"], context)


def _flash_mosaico(args: argparse.Namespace, before: dict[str, object],
                   log: Path, started: float) -> int:
    """Use one ROM session. An independent esptool probe may exit S31 download mode."""
    port = str(before["port"])
    probe = before["probe"]
    mac = probe["mac"]
    build = Path(str(before["build_dir"]))
    written = False
    watch = getattr(args, "watch", None)
    details: list[str] = []
    try:
        if before["product"] != mosaico.PRODUCT or not (build / "flash_args").is_file():
            raise ValueError("expected the complete mosaico_reference build")
        tool = [sys.executable, "-m", "esptool", "--chip", mosaico.TARGET]
        with tempfile.TemporaryDirectory(prefix="mt-mosaico-") as tmp:
            image = ["@flash_args"]
            if getattr(args, "app_only", False):
                if not (build / "flash_app_args").is_file():
                    raise ValueError("missing application flash arguments")
                image = ["@flash_app_args"]
            if getattr(args, "initialize_nor", False):
                # --erase-all needs a stub. This ROM instead writes one image
                # padded with erased bytes across all NOR partitions.
                merged = str(Path(tmp) / "microtech-nor.bin")
                rc, _, _ = _run(tool + ["merge-bin", "--pad-to-size", "16MB",
                                        "-o", merged, "@flash_args"], log, 60, cwd=build)
                if rc or Path(merged).stat().st_size != 16 * 1024 * 1024:
                    raise ValueError("could not prepare a 16 MiB NOR image")
                image = ["--flash-size", "16MB", "0x0", merged]
            if watch:
                archive = _archive_image(watch.device, _device_build_meta())
                details.append(f"  image archive: {_rel(archive)}")
            with watch.claim("flash") if watch else contextlib.nullcontext() as cursor:
                if watch and (cursor["mac"] != mac or cursor["port"] != port or
                              cursor["mode"] != probe["mode"]):
                    raise OSError("selected device changed during flash preparation")
                rom, session = mosaico.rom_command(port, probe)
                cmd = session + ["write-flash", "--compress", *image]
                rc, _, _ = _run(cmd, log, args.timeout, cwd=build)
                if rc:
                    if watch:
                        raise OSError(f"device flash rc={rc}")
                    return _finish([f"[FAIL] device flash rc={rc}", *_tail(_read_body(log), 18)],
                                   log, "device flash", port, rc, time.monotonic() - started)
                written = True
                console = mosaico.wait_for(mac, mosaico.APP, 60)
        details.append(f"  mac: {mac}  ROM: {rom}  CDC: {console}")
        if args.monitor:
            monitor_log = log.with_name(log.stem + "-monitor.log")
            details.append(f"  monitor: {_rel(monitor_log)}")
            if watch:
                mosaico.consume(watch.chunks(cursor, args.monitor_timeout), monitor_log)
            else:
                mosaico.capture(console, monitor_log, args.monitor_timeout)
            banner_lines, ok = _mosaico_boot_check(monitor_log, _device_build_meta())
            details.extend(banner_lines)
            if not ok:
                raise ValueError(f"check the log, then verify a fresh boot with device smoke --port {console}")
    except (OSError, ValueError) as error:
        if not log.exists():
            with _open_log(log) as out:
                out.write(str(error) + "\n")
        state = "verify (image written)" if written else "preparation"
        return _finish([f"[FAIL] device flash {state}", *details, str(error)],
                       log, "device flash", port, 1, time.monotonic() - started)
    return _finish(["[PASS] device flash", *details], log, "device flash", port, 0,
                   time.monotonic() - started)


def _cmd_device_flash(args: argparse.Namespace) -> int:
    if not args.yes:
        print("[ENV] device flash requires --yes. Supply it for a requested flash "
              "or a board assigned for development or debugging.")
        return 2
    # Validate every flash-adjacent option before the first write. A bad
    # monitor timeout must never leave the board flashed but unverified.
    monitor_timeout = getattr(args, "monitor_timeout", 20)
    if args.monitor and monitor_timeout <= 0:
        raise UsageError("--monitor-timeout must be greater than zero")
    if args.timeout <= 0:
        raise UsageError("--timeout must be greater than zero")
    port = _device_port(args.port, required=True)
    log = _new_log("device-flash")
    started = time.monotonic()
    before = _device_status_data(
        argparse.Namespace(port=port, probe=False, json=True))
    if not before.get("build_ready"):
        lines = [
            "[FAIL] device flash refused: local build is incomplete",
            f"  build: {before.get('build_dir', ROOT / 'build')}",
        ]
        return _finish(lines, log, "device flash", port, 1,
                       time.monotonic() - started)
    if (getattr(args, "initialize_nor", False) or getattr(args, "app_only", False)) and \
            before.get("target") != mosaico.TARGET:
        raise UsageError("--initialize-nor and --app-only apply only to ESP-Mosaico")
    before = _device_status_data(argparse.Namespace(port=port, probe=True, json=True))
    if not _device_probe_ok(before):
        lines = [
            "[FAIL] device flash refused: pre-flash identity probe failed",
            f"  probe: {before.get('probe')}",
        ]
        return _finish(lines, log, "device flash", port, 1,
                       time.monotonic() - started)
    if before.get("target") == mosaico.TARGET:
        return _flash_mosaico(args, before, log, started)
    build_dir = str(before.get("build_dir") or ROOT / "build")
    rc, seconds, _ = _run(
        ["idf.py", "-B", build_dir, "-p", port, "flash"], log, args.timeout)
    if rc != 0:
        lines = [f"[FAIL] device flash rc={rc}", *_tail(_read_body(log), 20)]
        return _finish(lines, log, "device flash", port, rc,
                       time.monotonic() - started)
    after = _device_status_data(
        argparse.Namespace(port=port, probe=True, json=True))
    before_mac = (before.get("probe") or {}).get("mac")
    after_mac = (after.get("probe") or {}).get("mac")
    details: list[str] = []
    verify_failed = False
    if (not _device_probe_ok(before) or not _device_probe_ok(after) or
            not after.get("build_ready")):
        details.append("[FAIL] post-flash identity probe failed")
        verify_failed = True
    else:
        details.append(f"  mac: {before_mac} -> {after_mac}")
        if before_mac != after_mac:
            details.append("[FAIL] device identity changed during flash")
            verify_failed = True
    if args.monitor:
        meta = _device_build_meta()
        elf = Path(str(meta.get("app_elf") or
                       ROOT / "build/microtech.elf"))
        monitor_log = log.with_name(log.stem + "-monitor.log")
        monitor_rc = _run_with_input(
            _device_monitor_command(port, True, elf, timestamps=False),
            monitor_log, monitor_timeout + 10,
            f"expect --timeout {monitor_timeout} boot id=\nexit\n")[0]
        monitor_rc = _normalize_monitor_rc(monitor_rc, monitor_log)
        if monitor_rc != 0:
            details.append(f"[FAIL] device monitor rc={monitor_rc}")
            details.extend(f"  {line}" for line in
                           _tail(_read_body(monitor_log), 12))
            verify_failed = True
        else:
            banner_lines, banner_ok = _boot_banner_check(monitor_log, meta)
            details.extend(banner_lines)
            if not banner_ok:
                verify_failed = True
    rc = 1 if verify_failed else 0
    if verify_failed:
        # The flash command itself succeeded; keep that fact separate from a
        # boot/identity/monitor verification failure.
        lines = ["[FAIL] device flash verify (image written)", *details]
    else:
        lines = ["[PASS] device flash", *details]
    return _finish(lines, log, "device flash", port, rc,
                   time.monotonic() - started)


def _cmd_device_smoke(args: argparse.Namespace) -> int:
    if args.seconds <= 0:
        raise UsageError("--seconds must be greater than zero")
    port = _device_port(args.port, required=True)
    status = _device_status_data(
        argparse.Namespace(port=port, probe=False, json=True))
    if not status.get("build_ready"):
        raise UsageError(
            "local firmware build is incomplete; run `mt.py build idf` first")
    meta = _device_build_meta()
    elf = Path(str(meta.get("app_elf") or ROOT / "build/microtech.elf"))
    if not elf.is_file():
        raise UsageError(f"ELF not found: {_rel(elf)}; build the firmware first")
    log = _new_log("device-smoke")
    started = time.monotonic()
    if meta.get("target") == mosaico.TARGET:
        try:
            watch = getattr(args, "watch", None)
            if watch:
                cursor = watch.request("reset")
                mosaico.consume(watch.chunks(cursor, args.seconds), log)
            else:
                console = mosaico.console(port, reset=True)
                mosaico.capture(console, log, args.seconds)
            details, ok = _mosaico_boot_check(log, meta, software_reset=True)
        except OSError as error:
            details, ok = [str(error)], False
            if not log.exists():
                with _open_log(log) as out:
                    out.write(str(error) + "\n")
        lines = ["[PASS] device smoke" if ok else "[FAIL] device smoke", *details]
        return _finish(lines, log, "device smoke", port, 0 if ok else 1, started)
    rc, seconds, _ = _run_with_input(
        _device_monitor_command(port, True, elf), log, args.seconds + 10,
        f"expect --timeout {args.seconds} boot id=\n",
    )
    rc = _normalize_monitor_rc(rc, log)
    lines = _device_monitor_lines(rc, log, "boot id=")
    if rc == 0 and lines and lines[0].startswith("[PASS]"):
        banner_lines, banner_ok = _boot_banner_check(log, meta)
        lines = ["[PASS] device smoke" if banner_ok else "[FAIL] device smoke",
                 *banner_lines]
        if not banner_ok:
            rc = 1
    elif rc == 0:
        rc = 1
    return _finish(lines, log, "device smoke", port, rc, started)


def _doctor_check(check_id: str, status: str, detail: str,
                  required: bool = True) -> dict[str, object]:
    return {
        "id": check_id,
        "status": status,
        "detail": detail,
        "required": required,
    }


def _doctor_checks() -> list[dict[str, object]]:
    checks: list[dict[str, object]] = []
    checks.append(_doctor_check(
        "python",
        "pass" if sys.version_info >= (3, 10) else "fail",
        f"{sys.version.split()[0]} (need >= 3.10)",
    ))
    idf_path = os.environ.get("IDF_PATH")
    if idf_path and Path(idf_path).is_dir():
        version = _tool_version("idf.py")
        checks.append(_doctor_check(
            "idf",
            "pass" if "v6.1" in version else "fail",
            f"{version} ({_rel(Path(idf_path))})",
        ))
    else:
        checks.append(_doctor_check("idf", "fail", "IDF_PATH is unset or invalid"))

    for tool, minimum in (("cmake", "3.22"), ("ninja", ""), ("astyle", "3.6.19")):
        version = _tool_version(tool)
        if version == "unknown":
            checks.append(_doctor_check(tool, "fail", f"{tool} not found"))
            continue
        if tool == "astyle" and minimum not in version:
            checks.append(_doctor_check(tool, "fail", f"{version} (need {minimum})"))
        elif tool == "cmake":
            match = re.search(r"(\d+)\.(\d+)", version)
            actual = (int(match.group(1)), int(match.group(2))) if match else (0, 0)
            wanted = tuple(int(part) for part in minimum.split("."))
            checks.append(_doctor_check(
                tool, "pass" if actual >= wanted else "fail",
                f"{version} (need >= {minimum})",
            ))
        else:
            checks.append(_doctor_check(tool, "pass", version))

    try:
        result = subprocess.run(
            ["git", "-C", str(ROOT), "submodule", "status", "--recursive"],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            timeout=10, check=False,
        )
        if result.returncode != 0:
            checks.append(_doctor_check(
                "submodules", "fail",
                (result.stdout or "git submodule status failed").strip()))
        else:
            missing = [line for line in result.stdout.splitlines()
                       if line.startswith("-")]
            checks.append(_doctor_check(
                "submodules",
                "pass" if not missing else "fail",
                "all initialized" if not missing
                else f"{len(missing)} uninitialized",
            ))
    except (OSError, subprocess.SubprocessError) as error:
        checks.append(_doctor_check("submodules", "fail", str(error)))
    checks.append(_doctor_check(
        "device-link-contract",
        "pass" if (ROOT / "contracts/device_link/.git").exists() else "fail",
        "contracts/device_link initialized"
        if (ROOT / "contracts/device_link/.git").exists()
        else "run git submodule update --init --recursive",
    ))

    sdkconfig = ROOT / "build/config/sdkconfig.h"
    checks.append(_doctor_check(
        "sdkconfig",
        "pass" if sdkconfig.is_file() else "fail",
        "build/config/sdkconfig.h present"
        if sdkconfig.is_file() else "run idf.py build once",
    ))

    sdl = _tool_version("sdl2-config")
    if sdl == "unknown":
        try:
            sdl = subprocess.run(
                ["pkg-config", "--modversion", "sdl2"], text=True,
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                timeout=5, check=False,
            ).stdout.strip() or "unknown"
        except (OSError, subprocess.SubprocessError):
            pass
    checks.append(_doctor_check(
        "sdl2",
        "pass" if sdl != "unknown" else "fail",
        sdl,
    ))
    curl = _tool_version("curl-config")
    if curl == "unknown":
        try:
            curl = subprocess.run(
                ["pkg-config", "--modversion", "libcurl"], text=True,
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                timeout=5, check=False,
            ).stdout.strip() or "unknown"
        except (OSError, subprocess.SubprocessError):
            pass
    checks.append(_doctor_check(
        "libcurl",
        "pass" if curl != "unknown" else "fail",
        curl,
    ))
    try:
        import ctypes.util
        sndfile = ctypes.util.find_library("sndfile") or "not found"
        checks.append(_doctor_check(
            "libsndfile",
            "pass" if sndfile != "not found" else "warn",
            sndfile,
            required=False,
        ))
    except Exception as error:  # optional runtime library
        checks.append(_doctor_check("libsndfile", "warn", str(error),
                                    required=False))
    checks.append(_doctor_check(
        "pillow",
        "pass" if importlib.util.find_spec("PIL") is not None else "fail",
        "Pillow importable" if importlib.util.find_spec("PIL") is not None
        else "pip install -r requirements-asset-pipeline.txt",
    ))

    for module, required in (("esp_idf_monitor", True),
                             ("esp_coredump", True),
                             ("esptool", True)):
        found = importlib.util.find_spec(module) is not None
        checks.append(_doctor_check(
            module,
            "pass" if found else ("fail" if required else "warn"),
            "importable" if found else "not installed",
            required=required,
        ))

    ports = _device_serial_ports()
    preferred_ports = _device_preferred_ports(ports)
    checks.append(_doctor_check(
        "serial-ports",
        "pass" if preferred_ports else "warn",
        "no USB serial port detected" if not preferred_ports
        else ", ".join(item["device"] for item in preferred_ports),
        required=False,
    ))
    for path in (LOG_ROOT, ROOT / "build"):
        try:
            path.mkdir(parents=True, exist_ok=True)
            probe = path / f".mt-write-probe-{os.getpid()}"
            probe.write_bytes(b"")
            probe.unlink()
            checks.append(_doctor_check(
                f"writable:{_rel(path)}", "pass", "writable"))
        except OSError as error:
            checks.append(_doctor_check(
                f"writable:{_rel(path)}", "fail", str(error)))
    return checks


def _cmd_doctor(args: argparse.Namespace) -> int:
    started = time.monotonic()
    checks = _doctor_checks()
    failed = [item for item in checks
              if item["required"] and item["status"] == "fail"]
    ok = not failed
    failure_label: str | None = None
    failure_signature: str | None = None
    repeat_count = 0
    loop_line: str | None = None
    if not ok:
        first = failed[0]
        subject = f"doctor: {first['id']}: {first['detail']}"
        failure_label = _normalize_failure(subject, keep_numbers=True) or None
        failure_signature = _failure_signature([subject])
        repeat_count, previous = _failure_streak(
            "doctor", "", failure_signature
        )
        loop_line = _loop_hint("doctor", "", repeat_count, previous)
    if args.json:
        print(json.dumps({"ok": ok, "checks": checks},
                         ensure_ascii=False, indent=1))
    else:
        print("[PASS] doctor" if ok else "[FAIL] doctor")
        if loop_line:
            print(loop_line)
        for item in checks:
            print(f"  [{str(item['status']).upper()}] {item['id']}: "
                  f"{item['detail']}")
    _append_stats({
        "timestamp": datetime.now().isoformat(timespec="seconds"),
        "command": "doctor",
        "suite": "",
        "rc": 0 if ok else 1,
        "seconds": round(time.monotonic() - started, 3),
        "raw_bytes": 0,
        "emitted_bytes": 0,
        "log": "",
        "failure_signature": failure_signature,
        "failure_label": failure_label,
        "repeat_count": repeat_count,
    })
    return 0 if ok else 1


def _history_device(port: str | None, *, incident: int | None = None) -> Path:
    if port and incident is None:
        info = mosaico.probe(port)
        if info.get("mac"):
            return watch_store.base() / info["mac"].replace(":", "")
    devices = []
    for path in watch_store.base().glob("*/state.json"):
        if not watch_store.DEVICE_KEY.fullmatch(path.parent.name):
            continue
        state = watch_store.read_json(path)
        # Archived incidents survive the owning session. Their offline
        # selector uses only recorded ports, even when the board is present.
        if incident is not None:
            if not (path.parent / "incidents" / str(incident) / "incident.json").is_file():
                continue
        elif state.get("owner") != watch_store.owner():
            continue
        if port is None or port in (state.get("port"), state.get("initial")):
            devices.append(path.parent)
    if len(devices) != 1:
        raise UsageError("select one recorded device with --port")
    return devices[0]


def _cmd_watch(args: argparse.Namespace) -> int:
    who = watch_store.owner()
    if args.action in ("start", "rules"):
        port = _device_port(args.port, required=True)
        if args.action == "rules":
            info = mosaico.probe(port)
            if not info.get("mac"):
                raise UsageError(info["error"])
            rules = watch_wsl.udev_rules(info["mac"], os.getuid())
            print(json.dumps({"rules": rules}) if args.json else rules.rstrip())
            return 0
        state = device_watch.start(port, who)
        device = watch_store.base() / state["mac"].replace(":", "")
        # Capturing does not depend on the checkout having a local build.
        meta = _device_build_meta()
        if meta["target"] == mosaico.TARGET and meta["elf_sha256"]:
            try:
                _archive_image(device, meta)
            except (OSError, ValueError) as exc:
                state["archive_warning"] = str(exc)
    else:
        client = device_watch.find(args.port)
        if args.action == "stop":
            if client:
                result = client.request("stop")
                if result["operation"] in ("flash", "crash"):
                    print(json.dumps(result) if args.json else "[PASS] watch stopping after " + result["operation"])
                    return 0
                deadline = time.monotonic() + 3
                while watch_store.read_json(client.device / "state.json").get("running"):
                    if time.monotonic() > deadline:
                        raise TimeoutError("watch is still stopping")
                    time.sleep(0.05)
            print(json.dumps({"running": False}) if args.json else "[PASS] watch stopped")
            return 0
        state = client.request() if client else {"running": False}
    state.pop("owner", None)
    state["pending"] = len(watch_store.pending(who, state.get("mac", "").replace(":", "") or None))
    if args.json:
        print(json.dumps(state))
    elif state["running"]:
        print(f"[PASS] device watch {state['operation'] or state['mode']} on {state['port']}")
        print(f"  session: {state['session']}  pending: {state['pending']}")
        if state["boot"]:
            print(f"  boot: {state['boot']['id']} reason={state['boot']['reason']} elf={state['boot']['elf']}")
        if state.get("dump"):
            print(f"  stored dump: elf={state['dump']['elf']} {state.get('dump_status', '')}")
        for key in ("error", "usb", "archive_warning"):
            if state.get(key):
                print(f"[WARN] {state[key]}")
    else:
        print(f"watch stopped, pending: {state['pending']}")
    return 0


def _cmd_events(args: argparse.Namespace) -> int:
    who = watch_store.owner()
    device = _history_device(args.port).name if args.port else None
    if args.wait is not None and args.wait <= 0:
        raise UsageError("--wait must be greater than zero")
    deadline = time.monotonic() + (args.wait or 0)
    while True:
        events = watch_store.pending(who, device)
        if events or time.monotonic() >= deadline:
            break
        time.sleep(0.2)
    if args.ack is not None:
        matches = [e for e in events if e["id"] == args.ack]
        if len(matches) != 1:
            raise UsageError("select one pending event by id and, if needed, --port")
        watch_store.acknowledge(who, matches[0])
        print(json.dumps({"ack": args.ack}) if args.json else f"[PASS] acknowledged #{args.ack}")
        return 0
    if args.json:
        print(json.dumps(events))
    elif events:
        for event in events[-10:]:
            print(device_watch.alert(event))
    else:
        print("no pending device alerts")
    return 124 if args.wait and not events else 0


def _cmd_device(args: argparse.Namespace) -> int:
    try:
        if (args.device_command in ("watch", "events") or getattr(args, "incident", None) is not None
                or (args.device_command == "status" and not args.probe)
                or (args.device_command == "flash" and not args.yes)):
            return int(args.device_func(args))
        args.watch = device_watch.find(args.port)
        if args.watch:
            args.port = args.watch.request()["port"]
            if args.device_command in ("flash", "smoke") or getattr(args, "probe", False):
                with _exclusive_lock(_idf_lock(), shared=True):
                    if _device_build_meta()["target"] != mosaico.TARGET:
                        raise UsageError("watched board requires the Mosaico build for this command")
                    return int(args.device_func(args))
        return int(args.device_func(args))
    except (OSError, EOFError, ValueError, ImportError) as exc:
        raise UsageError(f"device {args.device_command}: {exc}") from exc


def _cmd_list(args: argparse.Namespace) -> int:
    if args.products:
        for product in _products():
            role = " (test fixture)" if product.fixture else ""
            print(f"{product.name:20} {product.target:10} {product.board} {product.design_target}{role}")
        return 0
    print(f"{'alias':24} {'sanitizer':34} tags")
    for suite in SUITES.values():
        print(
            f"{suite.alias:24} {suite.sanitizer_var or '-':34} "
            f"{','.join(suite.tags)}"
        )
    return 0


def _matrix(batches: list[verify.Batch], jobs: int, label: str, full: bool,
            plan_only: bool = False) -> int:
    batches = verify.schedule(batches, jobs)
    if not batches:
        print("No matching verification tasks.")
        return 0
    if plan_only:
        for index, batch in enumerate(batches, 1):
            for cmd in batch:
                print(f"{index}  {verify.display(cmd)}")
        return 0
    started = time.monotonic()
    log = _new_log(label)
    with _open_log(log) as handle:
        rc, lines = verify.run(ROOT, batches, jobs, handle)
    status = "FAIL" if rc else "PASS"
    lines.insert(0, f"[{status}] {label} ({time.monotonic() - started:.1f}s)")
    return _finish(lines, log, label, "", rc, started, full)


def _cmd_verify(args: argparse.Namespace) -> int:
    repos = _fmt_repos()
    try:
        paths = (verify.selected_paths(ROOT, repos, args.paths)
                 if args.paths else verify.changed_paths(ROOT, repos))
        batches = verify.plan(ROOT, repos, paths, _products(), SUITES,
                              {spec.product for spec in SIM_BUILDS}, args.quick, args.accept)
    except (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError) as error:
        raise UsageError(f"cannot plan verification: {error}") from error
    return _matrix(batches, args.jobs, "verify", args.full, args.plan)


def _cmd_build(args: argparse.Namespace) -> int:
    started = time.monotonic()
    if args.coredump and args.target != "idf":
        raise UsageError("--coredump is only valid with `build idf`")
    if args.display_diagnostics and args.target != "idf":
        raise UsageError("--display-diagnostics is only valid with `build idf`")
    if (args.idf_target or args.size) and args.target != "idf":
        raise UsageError("--idf-target and --size are only valid with `build idf`")
    if args.product is not None and args.target not in ("idf", "sim"):
        raise UsageError("--product requires build idf or build sim")
    if args.all or args.products is not None:
        if args.target != "idf" or args.idf_target:
            raise UsageError("--products and --all require build idf without --idf-target")
        options = ["--timeout", str(args.timeout)]
        for flag in ("clean", "size", "coredump", "display_diagnostics"):
            if getattr(args, flag):
                options.append("--" + flag.replace("_", "-"))
        batch = [["build", "idf", "--product", item.name, *options]
                 for item in _products(args.products)]
        return _matrix([batch], args.jobs or 3, "build-idf-products", args.full)
    product = _product(args.product) if args.product is not None else None
    if args.target == "idf":
        if product and args.idf_target:
            raise UsageError("the product selects its IDF target")
        with _exclusive_lock(_idf_lock(product.name if product else None)):
            rc, lines, log, _ = _build_idf(args.clean, args.timeout,
                                           coredump=args.coredump,
                                           display_diagnostics=args.display_diagnostics,
                                           idf_target=args.idf_target, size=args.size,
                                           product=product)
    elif args.target == "sim":
        if product:
            spec = _sim_spec(product.name)
            with _sim_inputs([spec], exclusive=args.clean):
                rc, lines, log, _ = _build_sim(args.clean, args.timeout, spec)
        else:
            rc, lines, log, _ = _build_sim_gate(args.clean, args.timeout, args.jobs or 1)
    else:
        suite = SUITES.get(args.target)
        if suite is None:
            raise UsageError(
                f"unknown suite {args.target!r}; run `mt.py list`"
            )
        rc, lines, log, _ = _build_host(
            suite, args.profile, args.clean, args.timeout, args.full
        )
    suite = f"{args.target}/{product.name}" if product else args.target
    return _finish(lines, log, "build", suite, rc, started, args.full)


def _cmd_test(args: argparse.Namespace) -> int:
    suite = SUITES.get(args.suite)
    if suite is None:
        raise UsageError(f"unknown suite {args.suite!r}; run `mt.py list`")
    if args.product is not None:
        if args.suite != "integration":
            raise UsageError("--product requires test integration")
        product = _product(args.product)
        alias = {"s3_reference": "integration", "p4_reference": "integration-p4"}.get(
            product.name, f"integration.{product.name}")
        suite = Suite(alias, suite.source, suite.sanitizer_var, suite.tags, product.name)
    if args.clean and args.no_build:
        raise UsageError("--clean and --no-build cannot be combined")
    started = time.monotonic()
    rc, lines, log, _ = _test_host(
        suite, args.profile, args.clean, args.timeout,
        args.filter, args.repeat, args.full, args.no_build,
    )
    return _finish(lines, log, "test", suite.alias, rc, started, args.full)


def _cmd_py(args: argparse.Namespace) -> int:
    requested = args.groups
    runner = [sys.executable, str(ROOT / "tests/run_python_tests.py")]
    if not requested:
        return subprocess.call(runner)
    needs_contract = ("all" in requested
                      or bool({"configuration", "contracts"} & set(requested)))
    if needs_contract and not (ROOT / "contracts/device_link/.git").exists():
        raise UsageError(
            "contracts/device_link is not initialized; run "
            "`git submodule update --init --recursive`"
        )
    started = time.monotonic()
    log = _new_log("py")
    cmd = [*runner, *requested]
    rc, seconds, _ = _run(cmd, log, args.timeout)
    return _finish(
        _py_summary(requested, rc, seconds, log),
        log, "py", " ".join(requested) or "all", rc, started, args.full,
    )


def _cmd_git(args: argparse.Namespace) -> int:
    repo = (ROOT / args.repo).resolve() if args.repo else ROOT
    started = time.monotonic()
    if args.git_command == "status":
        rc, lines, log, _ = _git_status(repo, args.submodules)
    elif args.git_command == "diff":
        rc, lines, log, _ = _git_diff(repo, args)
    elif args.git_command == "log":
        rc, lines, log, _ = _git_log(repo, args.count)
    else:
        rc, lines, log, _ = _git_show(repo, args.rev, args.patch)
    return _finish(lines, log, f"git {args.git_command}", "", rc, started, args.full)


def _cmd_fmt(args: argparse.Namespace) -> int:
    started = time.monotonic()
    rc, lines, log, _ = _run_fmt(args.paths, args.all, args.check, args.timeout)
    return _finish(lines, log, "fmt", "", rc, started, args.full)


def _cmd_simulator(args: argparse.Namespace) -> int:
    run = _cmd_ui if args.command == "ui" else _cmd_sim
    spec = _sim_spec(_product(args.product).name) if args.product is not None else None
    with _sim_inputs([spec]):
        return run(args, spec)


def _cmd_sim(args: argparse.Namespace, spec: SimBuild | None = None) -> int:
    started = time.monotonic()
    cases = args.scenario
    if spec and not cases:
        try:
            cases = verify.scenarios(ROOT, _product(spec.product))
        except (OSError, ValueError, TypeError) as error:
            raise UsageError(f"cannot select scenarios for {spec.product}: {error}") from error
        if not cases:
            raise UsageError(f"no simulator scenarios for {spec.product}")
    if not args.no_build:
        if spec:
            rc, lines, build_log, _ = _build_sim(False, args.timeout, spec)
            if rc != 0:
                return _finish(lines, build_log, "sim build", spec.product, rc, started, args.full)
        else:
            _require_sim_env([None])
    _prune_run_dirs("*-sim", 10)
    log = _new_log("sim")
    log_dir = _new_run_dir("sim")
    cmd = [
        "sh", str(ROOT / "sim/ci/run_ci.sh"), "--log-dir", str(log_dir),
    ]
    if spec:
        cmd.extend([str(ROOT / spec.directory), "--product", spec.product])
    if args.no_build or spec:
        cmd.append("--no-build")
    if args.jobs != 1:
        cmd.extend(["--jobs", str(args.jobs)])
    if args.keep_going:
        cmd.append("--keep-going")
    for scenario in cases:
        cmd.extend(["--scenario", scenario])
    rc, seconds, _ = _run(cmd, log, args.timeout)
    lines = _sim_summary(rc, seconds, log, log_dir)
    if rc == 0 and args.no_build:
        lines.insert(0, f"build reused: {spec.directory if spec else 'build/sim'}")
    suite = ",".join(args.scenario) or "all"
    return _finish(
        lines, log, "sim", f"{spec.product}/{suite}" if spec else suite, rc, started,
        args.full,
    )


def _cmd_ui(args: argparse.Namespace, spec: SimBuild | None = None) -> int:
    if importlib.util.find_spec("PIL") is None:
        raise UsageError(
            "Pillow is missing; install requirements-asset-pipeline.txt"
        )
    started = time.monotonic()
    _prune_run_dirs("*-ui-shots", 5)
    build = ROOT / (spec.directory if spec else "build/sim")
    if args.no_build and not (build / "microtech_sim").is_file():
        raise UsageError(
            f"{_rel(build)}/microtech_sim is missing; run `mt.py ui` without "
            "--no-build first"
        )
    if not args.no_build:
        rc, lines, build_log, _ = _build_sim(False, args.timeout, spec)
        if rc != 0:
            return _finish(
                lines, build_log, "ui build", "sim", rc, started, args.full
            )
    shots = _new_run_dir("ui-shots")
    context = shots / "build-context.json"
    report = shots / "report.json"
    log = _new_log("ui")
    cmd = [
        sys.executable, str(ROOT / "sim/tools/review_pages.py"),
        "--build", str(build), "--jobs", str(args.jobs),
        "--port", "0", "--report", str(report),
        "--shots", str(shots), "--build-context", str(context),
    ]
    if args.pages:
        cmd.extend(["--pages", args.pages])
    if args.save_trees:
        cmd.append("--save-trees")
    for state in args.state:
        cmd.extend(["--state", state])
    with _exclusive_lock(build / ".sim-ci-build.lock", shared=True):
        try:
            build_context.copy_sim_context(build, spec.product if spec else _device_product(), context)
        except (OSError, ValueError) as error:
            raise UsageError(f"{error}; run `mt.py ui` without --no-build") from error
        rc, seconds, _ = _run(cmd, log, args.timeout)
    lines = _ui_summary(rc, seconds, report, shots, log)
    if lines[0].startswith("[FAIL]") and rc == 0:
        rc = 1
    suite = args.pages or "all"
    return _finish(lines, log, "ui", f"{spec.product}/{suite}" if spec else suite,
                   rc, started, args.full)


def _cmd_inspect(args: argparse.Namespace) -> int:
    logs = sorted(LOG_ROOT.glob("*.log"), key=_mtime)
    if args.log:
        path = Path(args.log).expanduser()
        if not path.is_absolute():
            path = ROOT / path
    elif logs:
        path = logs[-1]
    else:
        print("[ENV] no agent logs yet")
        return 2
    if not path.is_file():
        print(f"[ENV] log not found: {path}")
        return 2
    text = _read_body(path)
    lines = text.splitlines()
    pattern = None
    if args.grep:
        try:
            pattern = re.compile(args.grep)
        except re.error as error:
            print(f"[ENV] invalid --grep expression: {error}")
            return 2
    surrounding = min(16, max(0, args.context or 2))
    indexes = (index for index, line in enumerate(lines) if ERROR_RE.search(line))
    matches = [index for index in indexes if pattern is None or pattern.search(
        "\n".join(lines[max(0, index - surrounding):index + surrounding + 1]))]
    matches = [index for index in matches if not lines[index].upper().startswith("FAILED:")] or matches
    first = matches[0] if matches else None
    blocks = [] if first is None else [lines[index] for index in range(
        max(0, first - surrounding), min(len(lines), first + surrounding + 1))
        if index != first]
    first_error = lines[first] if first is not None else "unknown"
    category = _classify_build_error(first_error)
    data = {
        "category": category if category != "unknown" else _classify_build_error("\n".join(blocks)),
        "first_error": _cap_line(first_error),
        "diagnostics": [_cap_line(line) for line in blocks],
        "remaining_matches": max(0, len(matches) - 1),
        "log": _rel(path),
    }
    while True:
        if args.json:
            output = json.dumps(data, ensure_ascii=False)
        else:
            output = "\n".join([f"category: {data['category']}", f"first error: {data['first_error']}",
                                *data['diagnostics'], f"remaining matches: {data['remaining_matches']}",
                                f"log: {data['log']}"])
        if len(output.encode("utf-8")) + 1 <= SUMMARY_MAX_BYTES and len(output.splitlines()) <= SUMMARY_MAX_LINES:
            break
        if data['diagnostics']:
            data['diagnostics'].pop()
        else:
            key = max(('first_error', 'log'), key=lambda field: len(data[field]))
            data[key] = data[key][:len(data[key]) // 2] + '...'
    print(output)
    return 0


def _cmd_log(args: argparse.Namespace) -> int:
    logs = sorted(LOG_ROOT.glob("*.log"), key=_mtime)
    if not logs:
        print("[ENV] no agent logs yet")
        return 2
    path = logs[-1]
    if args.log:
        path = Path(args.log)
        if not path.is_file():
            print(f"[ENV] log not found: {path}")
            return 2
    text = _read_body(path)
    lines = text.splitlines()
    if args.grep:
        try:
            pattern = re.compile(args.grep)
        except re.error as error:
            print(f"[ENV] invalid --grep expression: {error}")
            return 2
        lines = [line for line in lines if pattern.search(line)]
    if args.tail:
        lines = lines[-args.tail:]
    print(f"log: {_rel(path)}")
    print("\n".join(_cap_lines(lines, max_lines=200, max_bytes=16384)))
    return 0


def _cmd_stats(args: argparse.Namespace) -> int:
    if not STATS_PATH.is_file():
        print("[ENV] no stats yet")
        return 2
    entries = _load_stats()
    if not entries:
        print("[ENV] no stats yet")
        return 2
    since = getattr(args, "since", None)
    if since:
        if not re.fullmatch(r"\d{4}-\d{2}-\d{2}", since):
            print("[ENV] --since must be YYYY-MM-DD")
            return 2
        try:
            datetime.strptime(since, "%Y-%m-%d")
        except ValueError:
            print("[ENV] --since must be YYYY-MM-DD")
            return 2
        entries = [
            entry for entry in entries
            if str(entry.get("timestamp", ""))[:10] >= since
        ]
    last = getattr(args, "last", 0)
    if last:
        entries = entries[-last:]
    failures = [
        entry for entry in entries
        if int(entry.get("rc", 0) or 0) != 0
    ]
    raw = sum(int(entry.get("raw_bytes", 0) or 0) for entry in entries)
    emitted = sum(int(entry.get("emitted_bytes", 0) or 0) for entry in entries)
    ratio = (1 - emitted / raw) * 100 if raw else 0.0
    legacy = sum(
        1 for entry in failures if not entry.get("failure_signature")
    )
    groups: list[dict[str, object]] = []
    if getattr(args, "failures", False):
        grouped: dict[tuple[str, str, str], dict[str, object]] = {}
        for entry in failures:
            command = str(entry.get("command", ""))
            suite = str(entry.get("suite", ""))
            signature = str(entry.get("failure_signature") or "")
            key = (command, suite, signature)
            record = grouped.get(key)
            if record is None:
                record = {
                    "command": command,
                    "suite": suite,
                    "signature": signature or None,
                    "label": str(entry.get("failure_label") or
                                 ("(legacy: no signature)" if not signature
                                  else "(unlabeled)")),
                    "count": 0,
                    "first": "",
                    "last": "",
                    "last_log": "",
                }
                grouped[key] = record
            record["count"] = int(record["count"]) + 1
            timestamp = str(entry.get("timestamp", ""))
            if not str(record["first"]) or timestamp < str(record["first"]):
                record["first"] = timestamp
            if not str(record["last"]) or timestamp >= str(record["last"]):
                record["last"] = timestamp
                record["last_log"] = str(entry.get("log") or "")
        groups = list(grouped.values())
        groups.sort(key=lambda item: str(item["last"]), reverse=True)
        groups.sort(key=lambda item: int(item["count"]), reverse=True)

    if getattr(args, "json", False):
        print(json.dumps(
            {
                "runs": len(entries),
                "failures": len(failures),
                "legacy": legacy,
                "raw_bytes": raw,
                "emitted_bytes": emitted,
                "reduction": round(ratio, 1),
                "groups": groups,
            },
            ensure_ascii=False,
            indent=1,
        ))
        return 0

    print(
        f"runs={len(entries)} failures={len(failures)} raw={raw} B "
        f"emitted={emitted} B reduction={ratio:.1f}%"
    )
    if getattr(args, "failures", False):
        print(
            f"[FAILURES] failed={len(failures)} groups={len(groups)} "
            f"legacy={legacy}"
        )
        for item in groups[:FAILURE_GROUP_LIMIT]:
            label = str(item["label"]).replace("\n", " ")[:FAILURE_LABEL_MAX]
            print(
                f"  {item['count']}x {item['command']} {item['suite']} "
                f"{item['first']} -> {item['last']} \"{label}\""
            )
        if len(groups) > FAILURE_GROUP_LIMIT:
            print(f"  ... {len(groups) - FAILURE_GROUP_LIMIT} more groups")
    else:
        for entry in entries[-10:]:
            print(
                f"  {entry.get('timestamp')} {entry.get('command')} "
                f"{entry.get('suite')} rc={entry.get('rc')} "
                f"{entry.get('raw_bytes')}->{entry.get('emitted_bytes')} B"
            )
    return 0


def _add_common(parser: argparse.ArgumentParser) -> None:
    parser.add_argument("--full", action="store_true",
                        help="print the complete log instead of the summary")
    parser.add_argument("--timeout", type=int, default=600,
                        help="seconds before the whole command is terminated")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="mt.py",
        description="Token-efficient wrapper around repository build/test tools.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    listing = sub.add_parser("list", help="list host suites or products")
    listing.add_argument("--products", action="store_true")
    listing.set_defaults(func=_cmd_list)

    build = sub.add_parser(
        "build", help="build a host suite, idf, or all simulator configurations"
    )
    build.add_argument("target")
    build.add_argument("--profile", default="none",
                       choices=("none", "address", "thread"))
    build.add_argument("--clean", action="store_true")
    selection = build.add_mutually_exclusive_group()
    selection.add_argument("--product", help="use an isolated product configuration")
    selection.add_argument("--products", help="comma-separated products for build idf")
    selection.add_argument("--all", action="store_true", help="build idf for all registered products")
    build.add_argument("--jobs", type=int, choices=range(1, 9),
                       help="parallel IDF products (default 3) or simulator configurations (default 1)")
    build.add_argument("--idf-target", choices=("esp32p4", "esp32s3", "esp32s31"),
                       help="build the target's default product with an isolated sdkconfig; use --clean when switching targets")
    build.add_argument("--size", action="store_true",
                       help="include the IDF firmware size report")
    build.add_argument("--coredump", action="store_true",
                       help="build idf with sdkconfig.coredump.defaults overlay")
    build.add_argument("--display-diagnostics", action="store_true",
                       help="build idf with display timing and heap diagnostics")
    _add_common(build)
    build.set_defaults(func=_cmd_build)

    test = sub.add_parser("test", help="build and run a host suite")
    test.add_argument("suite")
    test.add_argument("--product", help="select a product for the integration suite")
    test.add_argument("--profile", default="none",
                      choices=("none", "address", "thread"))
    test.add_argument("--clean", action="store_true")
    test.add_argument("--no-build", action="store_true",
                      help="run CTest in the existing build without rebuilding")
    test.add_argument("--filter", default=None,
                      help="ctest -R regular expression")
    test.add_argument("--repeat", default=None,
                      help="ctest --repeat argument, e.g. until-fail:3")
    _add_common(test)
    test.set_defaults(func=_cmd_test, timeout=300)

    check = sub.add_parser("verify", help="plan and run checks for affected files and products")
    check.add_argument("--plan", action="store_true", help="show commands without running them")
    check.add_argument("--paths", nargs="+", help="select repo-relative files or directories")
    check.add_argument("--jobs", type=int, choices=range(1, 9), default=4,
                       help="maximum simultaneous tasks, shared by UI and scenario workers")
    check.add_argument("--full", action="store_true")
    tier = check.add_mutually_exclusive_group()
    tier.add_argument("--quick", action="store_true", help="run only format, host and Python checks")
    tier.add_argument("--accept", action="store_true", help="include acceptance gates and Git checks")
    check.set_defaults(func=_cmd_verify)

    py = sub.add_parser("py", help="run Python test groups")
    py.add_argument("groups", nargs="*")
    _add_common(py)
    py.set_defaults(func=_cmd_py, timeout=300)

    fmt = sub.add_parser("fmt", help="format named files or check changed C sources")
    fmt.add_argument("paths", nargs="*")
    fmt.add_argument("--all", action="store_true")
    fmt.add_argument("--check", action="store_true")
    _add_common(fmt)
    fmt.set_defaults(func=_cmd_fmt, timeout=120)

    sim = sub.add_parser("sim", help="run simulator CI scenarios")
    sim.add_argument("--product", help="use this product's isolated fake simulator")
    sim.add_argument("--scenario", action="append", default=[])
    sim.add_argument("--no-build", action="store_true",
                     help="reuse the selected simulator and its build context")
    sim.add_argument("--jobs", type=int, choices=range(1, 9), default=1,
                     help="run up to N scenarios concurrently")
    sim.add_argument("--keep-going", action="store_true",
                     help="continue after a scenario failure for diagnosis")
    _add_common(sim)
    sim.set_defaults(func=_cmd_simulator, timeout=1800)

    ui = sub.add_parser("ui", help="run page review")
    ui.add_argument("--product", help="use this product's isolated fake simulator")
    ui.add_argument("--jobs", type=int, choices=range(1, 9), default=1,
                    help="review up to N pages concurrently")
    ui.add_argument("--pages", default=None)
    ui.add_argument("--save-trees", action="store_true",
                    help="save each composed LVGL tree alongside its review screenshot")
    ui.add_argument("--state", action="append", default=[],
                    help="review only this state name (repeatable)")
    ui.add_argument("--no-build", action="store_true")
    _add_common(ui)
    ui.set_defaults(func=_cmd_simulator, timeout=1200)

    git = sub.add_parser("git", help="compact git operations")
    git.add_argument("--repo", default=None)
    git.add_argument("--full", action="store_true")
    git_sub = git.add_subparsers(dest="git_command", required=True)
    status = git_sub.add_parser("status")
    status.add_argument("--submodules", action="store_true", help="expand submodule status")
    status.set_defaults(func=_cmd_git)
    diff = git_sub.add_parser("diff")
    diff.add_argument("--stat", action="store_true", help="stat output (default)")
    diff.add_argument("--patch", action="store_true")
    diff.add_argument("--staged", action="store_true")
    diff.add_argument("--check", action="store_true")
    diff.add_argument("paths", nargs="*")
    diff.set_defaults(func=_cmd_git)
    log = git_sub.add_parser("log")
    log.add_argument("-n", "--count", type=int, default=10)
    log.set_defaults(func=_cmd_git)
    show = git_sub.add_parser("show")
    show.add_argument("rev", nargs="?", default="HEAD")
    show.add_argument("--stat", action="store_true", help="stat output (default)")
    show.add_argument("--patch", action="store_true")
    show.set_defaults(func=_cmd_git)

    logs = sub.add_parser("log", help="read the latest or a named log")
    logs.add_argument("log", nargs="?")
    logs.add_argument("--last", action="store_true",
                      help="read the most recent log (default when no path)")
    logs.add_argument("--grep", default=None)
    logs.add_argument("--tail", type=int, default=40)
    logs.set_defaults(func=_cmd_log)

    inspect = sub.add_parser(
        "inspect", help="extract the first build error and its context")
    inspect.add_argument("--last", action="store_true",
                         help="read the most recent log (default)")
    inspect.add_argument("--log", default=None)
    inspect.add_argument("--grep", default=None)
    inspect.add_argument("--context", type=int, default=0)
    inspect.add_argument("--json", action="store_true")
    inspect.set_defaults(func=_cmd_inspect)

    doctor = sub.add_parser("doctor", help="check the local development environment")
    doctor.add_argument("--json", action="store_true")
    doctor.set_defaults(func=_cmd_doctor)

    device = sub.add_parser("device", help="inspect and debug a connected board")
    device_sub = device.add_subparsers(dest="device_command", required=True)

    watch = device_sub.add_parser("watch", help="manage a persistent Mosaico console")
    watch.add_argument("action", choices=("start", "status", "stop", "rules"))
    watch.add_argument("--port")
    watch.add_argument("--json", action="store_true")
    watch.set_defaults(device_func=_cmd_watch)
    events = device_sub.add_parser("events", help="list, wait for or acknowledge watch incidents")
    events.add_argument("--port")
    events.add_argument("--json", action="store_true")
    event_mode = events.add_mutually_exclusive_group()
    event_mode.add_argument("--wait", type=int, metavar="SECONDS")
    event_mode.add_argument("--ack", type=int, metavar="ID")
    events.set_defaults(device_func=_cmd_events)

    device_status = device_sub.add_parser("status", help="show build and board identity")
    device_status.add_argument("--port", default=None)
    device_status.add_argument("--probe", action="store_true",
                               help="read MAC/chip ID (USB descriptors on S31, reset on S3/P4)")
    device_status.add_argument("--json", action="store_true")
    device_status.set_defaults(device_func=_cmd_device_status)

    device_logs = device_sub.add_parser("logs", help="capture device logs")
    device_logs.add_argument("--port", default=None)
    device_logs.add_argument("--since", help="read watch history, e.g. 30s, 5m or 1h")
    log_mode = device_logs.add_mutually_exclusive_group()
    log_mode.add_argument("--snapshot", action="store_true",
                          help="capture and exit (default)")
    log_mode.add_argument("--follow", action="store_true",
                          help="stream until interrupted")
    device_logs.add_argument("--seconds", type=int, default=5)
    device_logs.add_argument("--timeout", type=int, default=None,
                             help="capture timeout in seconds; overrides the "
                                  "snapshot default, follow is otherwise unbounded")
    device_logs.add_argument("--reset", action="store_true",
                             help="reset the board when the monitor starts")
    device_logs.add_argument("--grep", default=None)
    device_logs.set_defaults(device_func=_cmd_device_logs)

    device_monitor = device_sub.add_parser(
        "monitor", help="wait for a pattern on the device console")
    device_monitor.add_argument("--port", default=None)
    device_monitor.add_argument("--expect", required=True,
                                help="regular expression to wait for")
    device_monitor.add_argument("--timeout", type=int, default=20)
    device_monitor.add_argument("--reset", action="store_true")
    device_monitor.set_defaults(device_func=_cmd_device_monitor)

    device_crash = device_sub.add_parser("crash", help="decode the flash coredump")
    device_crash.add_argument("--port", default=None)
    device_crash.add_argument("--save-core", default=None)
    device_crash.add_argument("--incident", type=int, help="decode a saved incident offline")
    device_crash.add_argument("--timeout", type=int, default=300)
    device_crash.set_defaults(device_func=_cmd_device_crash)

    device_flash = device_sub.add_parser(
        "flash", help="write firmware to the selected board (requires --yes)")
    device_flash.add_argument("--port", default=None)
    device_flash.add_argument("--yes", action="store_true",
                              help="use the current task's authorization to flash this board")
    flash_scope = device_flash.add_mutually_exclusive_group()
    flash_scope.add_argument("--app-only", action="store_true",
                             help="Mosaico firmware only, requires matching resources and partition layout")
    flash_scope.add_argument("--initialize-nor", action="store_true",
                              help="Mosaico first install only, replace the entire 16 MiB NOR including settings")
    device_flash.add_argument("--monitor", action="store_true")
    device_flash.add_argument("--monitor-timeout", type=int, default=20,
                              help="seconds to wait for the boot banner with --monitor")
    device_flash.add_argument("--timeout", type=int, default=600)
    device_flash.set_defaults(device_func=_cmd_device_flash)

    device_smoke = device_sub.add_parser(
        "smoke", help="reset and verify the boot banner")
    device_smoke.add_argument("--port", default=None)
    device_smoke.add_argument("--seconds", type=int, default=12)
    device_smoke.set_defaults(device_func=_cmd_device_smoke)

    device.set_defaults(func=_cmd_device)

    stats = sub.add_parser("stats", help="show wrapper output statistics")
    stats.add_argument("--last", type=int, default=0)
    stats.add_argument("--failures", action="store_true",
                       help="group repeated failures by signature")
    stats.add_argument("--since", default=None,
                       help="only include entries on or after YYYY-MM-DD")
    stats.add_argument("--json", action="store_true",
                       help="print machine-readable statistics")
    stats.set_defaults(func=_cmd_stats)
    return parser


def main() -> int:
    args = build_parser().parse_args()
    who = watch_store.owner()
    try:
        with device_watch.command_lease(who):
            return int(args.func(args))
    except UsageError as error:
        print(f"[ENV] {error}")
        return 2
    except KeyboardInterrupt:
        print("[ENV] interrupted")
        return 130
    finally:
        # Also surface pending incidents without a trusted project hook.
        if not getattr(args, "json", False) and getattr(args, "device_command", "") != "events":
            with contextlib.suppress(OSError):
                alerts = watch_store.pending(who)
                if alerts:
                    print(device_watch.alert(alerts[-1]), file=sys.stderr)
                    print(f"  {len(alerts)} pending. Run mt.py device events.", file=sys.stderr)


if __name__ == "__main__":
    raise SystemExit(main())
