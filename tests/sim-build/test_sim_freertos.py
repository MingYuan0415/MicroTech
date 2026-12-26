"""Host queue regression tests for the simulator FreeRTOS port."""

import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


class SimQueueTest(unittest.TestCase):
    def test_queue_lifecycle_and_storage_rules(self):
        with tempfile.TemporaryDirectory() as temp:
            binary = Path(temp) / "sim_queue_test"
            subprocess.run(
                [
                    "cc", "-std=gnu11", "-pthread", "-Isim/ports", "-Isim/stubs/include",
                    "sim/ports/sim_freertos.c", "tests/sim-build/sim_queue_test.c",
                    "-o", binary,
                ],
                cwd=ROOT,
                check=True,
            )
            subprocess.run([binary], check=True, timeout=10)
