import os
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

from tools.agent import mosaico


class ConsumeTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.output = Path(self.tmp.name) / "capture.bin"

    def test_raw_bytes_and_partial_line_match(self):
        raw = b"\xff\xc3\xa9\r\nbeta-tail"
        seen = []
        result = mosaico.consume(
            [b"\xff\xc3", b"\xa9\r\nbeta", b"-tail"],
            self.output,
            boot=False,
            match=lambda line: seen.append(line) or False,
        )
        self.assertFalse(result)
        self.assertEqual(seen, ["\ufffdé", "beta-tail"])
        self.assertEqual(self.output.read_bytes(), raw)

    def test_match_short_circuits_before_later_chunks(self):
        pulled = []

        def chunks():
            pulled.append("first")
            yield b"hit\r\n"
            pulled.append("later")
            yield b"must not be written"

        self.assertTrue(mosaico.consume(chunks(), self.output, boot=False,
                                        match=lambda line: line == "hit"))
        self.assertEqual(pulled, ["first"])
        self.assertEqual(self.output.read_bytes(), b"hit\r\n")

    def test_empty_stream_with_nonmatching_predicate(self):
        self.assertFalse(mosaico.consume([], self.output, boot=False,
                                         match=lambda line: False))
        self.assertEqual(self.output.read_bytes(), b"")

    def test_boot_ready_settles_on_idle_chunks_with_fake_clock(self):
        clock = [100.0]
        yielded = []
        ready = b"runtime ready: ok\r\n"

        def chunks():
            for index, chunk in enumerate((ready, b"", b"", b"after break")):
                clock[0] += 0.6
                yielded.append(index)
                yield chunk

        with mock.patch.object(mosaico.time, "monotonic", side_effect=lambda: clock[0]):
            self.assertTrue(mosaico.consume(chunks(), self.output, boot=True))
        self.assertEqual(yielded, [0, 1, 2])
        self.assertEqual(self.output.read_bytes(), ready)

    def test_boot_false_continues_and_permissions_are_0600(self):
        payload = b"runtime ready: ok\r\nmore\x00"
        old_umask = os.umask(0o000)
        try:
            self.assertTrue(mosaico.consume([payload[:12], payload[12:]],
                                            self.output, boot=False))
        finally:
            os.umask(old_umask)
        self.assertEqual(self.output.read_bytes(), payload)
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o600)


if __name__ == "__main__":
    unittest.main()
