#!/usr/bin/env python3
"""Run repository Python test groups from one deterministic entry point."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]

# name -> (source directory or directories, pattern, working directory). The
# working directory is what the group's tests import their modules relative to:
# the contract submodule exposes `tooling.check` from its own root.
GROUPS = {
    "agent": ([ROOT / "tools" / "agent" / "tests", ROOT / "tools" / "tests"], "test_*.py", ROOT),
    "configuration": (ROOT / "tests" / "configuration", "test_*.py", ROOT),
    "contracts": (ROOT / "contracts" / "device_link" / "tests", "test_*.py",
                  ROOT / "contracts" / "device_link"),
    "docs": (ROOT / "tests" / "docs", "test_*.py", ROOT),
    "resources": (ROOT / "tests" / "resources", "test_*.py", ROOT),
    "sim-tools": (ROOT / "sim", "test_*.py", ROOT),
    "sim-build": (ROOT / "tests" / "sim-build", "test_*.py", ROOT),
    "skill-tools": ([
        ROOT / ".agents" / "skills" / "lvgl-ui-layout" / "tests",
        ROOT / ".agents" / "skills" / "codesize" / "tests",
    ], "test_*.py", ROOT),
    "design-skills": ([
        ROOT / ".agents" / "skills" / "design-contract" / "tests",
        ROOT / ".agents" / "skills" / "aesthetic-review" / "tests",
        ROOT / ".agents" / "skills" / "motion-interaction" / "tests",
    ], "test_*.py", ROOT),
}


class GroupResult(unittest.TextTestResult):
    passed = 0

    def addSuccess(self, test):
        super().addSuccess(test)
        self.passed += 1


def _run_group(name: str, verbose: bool) -> int:
    start = time.monotonic()
    source, pattern, working_directory = GROUPS[name]
    sources = source if isinstance(source, (list, tuple)) else [source]
    return_code = 0
    skipped = 0
    total = 0
    executed = 0
    with tempfile.TemporaryDirectory() as temp:
        for index, source_dir in enumerate(sources):
            report = Path(temp) / f"{index}.json"
            command = [sys.executable, str(Path(__file__).resolve()), "--discover",
                       str(source_dir), pattern, str(report), str(int(verbose))]
            result = subprocess.run(command, cwd=working_directory, check=False)
            ran, omitted, exercised = json.loads(report.read_text()) if report.exists() else (0, 0, 0)
            total += ran
            skipped += omitted
            executed += exercised
            return_code = return_code or result.returncode or int(ran == 0 and not omitted)
    elapsed = time.monotonic() - start
    status = "FAIL" if return_code else ("SKIP" if not executed else "PASS")
    print(f"[{status}] {name} tests={total} skipped={skipped} duration={elapsed:.2f}s")
    return return_code


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "groups",
        nargs="*",
        help="test groups to run; omit to list groups",
    )
    parser.add_argument(
        "--verbose",
        action="store_true",
        help="print every passing unittest case (default: quiet)",
    )
    args = parser.parse_args()
    if not args.groups:
        print("groups: " + " ".join([*GROUPS, "all"]))
        return 0
    unknown = set(args.groups) - {*GROUPS, "all"}
    if unknown:
        parser.error("unknown groups: " + ", ".join(sorted(unknown)))
    groups = list(GROUPS) if "all" in args.groups else list(dict.fromkeys(args.groups))

    failures = False
    for group in groups:
        failures = _run_group(group, args.verbose) != 0 or failures
    return 1 if failures else 0


if __name__ == "__main__":
    if sys.argv[1:2] == ["--discover"]:
        source, pattern, report, verbose = sys.argv[2:]
        sys.path.insert(0, str(Path.cwd()))
        suite = unittest.defaultTestLoader.discover(source, pattern)
        result = unittest.TextTestRunner(verbosity=2 if int(verbose) else 0, resultclass=GroupResult).run(suite)
        Path(report).write_text(json.dumps([result.testsRun, len(result.skipped),
                                           result.passed + len(result.expectedFailures)]))
        raise SystemExit(0 if result.wasSuccessful() else 1)
    raise SystemExit(main())
