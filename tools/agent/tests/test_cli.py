"""Command-line smoke tests that do not build or run repository suites."""

from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve()
MT = HERE.parents[1] / "mt.py"


class CliTest(unittest.TestCase):
    def _run(self, *args: str, env: dict[str, str] | None = None):
        return subprocess.run(
            [sys.executable, str(MT), *args],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
            env=env,
        )

    def test_help(self):
        result = self._run("--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("build", result.stdout)
        self.assertIn("test", result.stdout)

    def test_sim_help_exposes_fast_flags(self):
        result = self._run("sim", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--no-build", "--jobs", "--keep-going", "--product"):
            self.assertIn(flag, result.stdout)

    def test_test_help_exposes_no_build(self):
        result = self._run("test", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("--no-build", result.stdout)

    def test_ui_help_exposes_state(self):
        result = self._run("ui", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--state", "--jobs", "--product"):
            self.assertIn(flag, result.stdout)

    def test_build_help_exposes_product_flags(self):
        result = self._run("build", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--product", "--products", "--all"):
            self.assertIn(flag, result.stdout)

    def test_verify_help_exposes_planning_flags(self):
        result = self._run("verify", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--plan", "--quick", "--accept", "--jobs"):
            self.assertIn(flag, result.stdout)

    def test_stats_help_exposes_failure_flags(self):
        result = self._run("stats", "--help")
        self.assertEqual(result.returncode, 0, result.stdout)
        for flag in ("--failures", "--since", "--json"):
            self.assertIn(flag, result.stdout)

    def test_ui_rejects_invalid_jobs(self):
        for jobs in ("0", "9"):
            with self.subTest(jobs=jobs):
                result = self._run("ui", "--jobs", jobs)
                self.assertEqual(result.returncode, 2, result.stdout)
                self.assertIn("jobs", result.stdout.lower())

    def test_build_rejects_invalid_product_before_idf(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = os.environ.copy()
            env.pop("IDF_PATH", None)
            env["MT_LOG_ROOT"] = str(Path(tmp) / "logs")
            env["MT_STATS_PATH"] = str(Path(tmp) / "stats.jsonl")
            result = self._run(
                "build", "idf", "--product", "../bad", env=env
            )
        self.assertEqual(result.returncode, 2, result.stdout)
        self.assertIn("product", result.stdout.lower())

    def test_verify_plan_quick_uses_isolated_state(self):
        with tempfile.TemporaryDirectory() as tmp:
            logs = Path(tmp) / "logs"
            stats = Path(tmp) / "stats.jsonl"
            env = os.environ.copy()
            env["MT_LOG_ROOT"] = str(logs)
            env["MT_STATS_PATH"] = str(stats)
            result = self._run(
                "verify", "--plan", "--quick",
                "--paths", "doc/agent-workflow.md", env=env,
            )
            self.assertEqual(result.returncode, 0, result.stdout)
            self.assertIn("py docs", result.stdout)
            self.assertFalse(stats.exists())
            self.assertFalse(logs.exists())

    def test_stats_failures_json_reads_isolated_stats(self):
        with tempfile.TemporaryDirectory() as tmp:
            stats = Path(tmp) / "stats.jsonl"
            stats.write_text(
                "\n".join(json.dumps(entry) for entry in [
                    {
                        "timestamp": "2026-11-01T10:00:00",
                        "command": "test",
                        "suite": "apps",
                        "rc": 0,
                        "failure_signature": None,
                        "failure_label": None,
                        "repeat_count": 0,
                    },
                    {
                        "timestamp": "2026-11-01T10:01:00",
                        "command": "test",
                        "suite": "apps",
                        "rc": 1,
                        "failure_signature": "abc",
                        "failure_label": "AssertionError: boom",
                        "repeat_count": 1,
                    },
                    {
                        "timestamp": "2026-11-01T10:02:00",
                        "command": "test",
                        "suite": "apps",
                        "rc": 1,
                        "failure_signature": "abc",
                        "failure_label": "AssertionError: boom",
                        "repeat_count": 2,
                    },
                    {
                        "timestamp": "2026-11-01T10:03:00",
                        "command": "test",
                        "suite": "apps",
                        "rc": 1,
                    },
                ]) + "\n",
                encoding="utf-8",
            )
            env = os.environ.copy()
            env["MT_STATS_PATH"] = str(stats)
            result = self._run("stats", "--failures", "--json", env=env)
        self.assertEqual(result.returncode, 0, result.stdout)
        payload = json.loads(result.stdout)
        self.assertEqual(payload["runs"], 4)
        self.assertEqual(payload["failures"], 3)
        self.assertEqual(payload["legacy"], 1)
        self.assertEqual(len(payload["groups"]), 2)
        self.assertEqual(payload["groups"][0]["count"], 2)
        self.assertEqual(payload["groups"][0]["signature"], "abc")

    def test_stats_rejects_invalid_since(self):
        with tempfile.TemporaryDirectory() as tmp:
            stats = Path(tmp) / "stats.jsonl"
            stats.write_text("{}\n", encoding="utf-8")
            env = os.environ.copy()
            env["MT_STATS_PATH"] = str(stats)
            result = self._run("stats", "--since", "not-a-date", env=env)
        self.assertEqual(result.returncode, 2, result.stdout)
        self.assertIn("--since must be YYYY-MM-DD", result.stdout)

    def test_py_without_groups_lists_without_running(self):
        result = self._run("py")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('groups: agent', result.stdout)
        self.assertNotIn('[PASS]', result.stdout)

    def test_format_requires_explicit_write_scope(self):
        for flags in ([], ['--all']):
            result = self._run('fmt', *flags)
            self.assertEqual(result.returncode, 2, result.stdout)
            self.assertIn('fmt <paths>', result.stdout)

    def test_list_and_git_status_use_isolated_logs(self):
        with tempfile.TemporaryDirectory() as tmp:
            env = os.environ.copy()
            env["MT_LOG_ROOT"] = str(Path(tmp) / "logs")
            env["MT_STATS_PATH"] = str(Path(tmp) / "stats.jsonl")
            listed = self._run("list", env=env)
            self.assertEqual(listed.returncode, 0, listed.stdout)
            status = self._run("git", "status", env=env)
            self.assertEqual(status.returncode, 0, status.stdout)
            self.assertIn("log:", status.stdout)
            self.assertTrue(list((Path(tmp) / "logs").glob("*.log")))


if __name__ == "__main__":
    unittest.main()
