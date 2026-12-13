"""Registry and command-line smoke tests for the agent wrapper."""

from __future__ import annotations

import subprocess
import sys
import unittest
from pathlib import Path

HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1]))

import mt  # noqa: E402


class RegistryTest(unittest.TestCase):
    def test_connectivity_uses_host_dependencies(self):
        self.assertNotIn("needs-idf", mt.SUITES["connectivity"].tags)

    def test_list_command_runs(self):
        result = subprocess.run(
            [sys.executable, str(HERE.parents[1] / "mt.py"), "list"],
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            check=False,
        )
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn("apps", result.stdout)
        self.assertIn("weather", result.stdout)


if __name__ == "__main__":
    unittest.main()
