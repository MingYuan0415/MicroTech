import hashlib
import json
import os
import shutil
import stat
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[3]))
from tools.agent.watch_images import archive, resolve  # noqa: E402


class WatchImagesTests(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.root = Path(self.td.name)
        self.device = self.root / "device"
        self.elf = self.root / "microtech.elf"
        self.blob = b"\x7fELF synthetic image bytes\n"
        self.elf.write_bytes(self.blob)
        self.sha = hashlib.sha256(self.blob).hexdigest()
        self.ctx = {"board": "synth", "flags": [1, 2]}

    def tearDown(self):
        self.td.cleanup()

    def test_roundtrip_and_reuse(self):
        d1 = archive(self.device, self.elf, self.sha.upper(), self.ctx)
        self.assertEqual(d1, self.device / "images" / self.sha)
        self.assertEqual((d1 / "microtech.elf").read_bytes(), self.blob)
        self.assertFalse((d1 / "microtech.elf").is_symlink())
        self.assertEqual(json.loads((d1 / "build-context.json").read_text()), self.ctx)
        self.elf.write_bytes(b"changed local file")
        d2 = archive(self.device, self.elf, self.sha, self.ctx)
        self.assertEqual(d1, d2)
        self.assertEqual(resolve(self.device, self.sha[:12].upper()), d1)
        self.assertIsNone(resolve(self.device, "0" * 16))

    def test_changed_build_separate_dir(self):
        other = b"other elf"
        sha2 = hashlib.sha256(other).hexdigest()
        d1 = archive(self.device, self.elf, self.sha, self.ctx)
        self.elf.write_bytes(other)
        d2 = archive(self.device, self.elf, sha2, {"board": "other"})
        self.assertNotEqual(d1, d2)
        self.assertEqual((d1 / "microtech.elf").read_bytes(), self.blob)
        self.assertEqual(resolve(self.device, sha2[:8]), d2)

    def test_permissions(self):
        d = archive(self.device, self.elf, self.sha, self.ctx)
        self.assertEqual(stat.S_IMODE(d.stat().st_mode), 0o700)
        self.assertEqual(stat.S_IMODE((d / "microtech.elf").stat().st_mode), 0o600)
        self.assertEqual(stat.S_IMODE((d / "build-context.json").stat().st_mode), 0o600)

    def test_concurrent_rename_race(self):
        winner = archive(self.device, self.elf, self.sha, self.ctx)
        shutil.rmtree(winner)

        real_rename = os.rename

        def racy_rename(src, dst):
            real_rename(src, dst)  # concurrent winner publishes first
            raise OSError("simulated rename race after winner published")

        with mock.patch("os.rename", side_effect=racy_rename):
            got = archive(self.device, self.elf, self.sha, self.ctx)
        self.assertEqual(got, winner)
        self.assertEqual(list((self.device / "images").iterdir()), [winner])

    def test_corrupt_archive_rejected(self):
        d = archive(self.device, self.elf, self.sha, self.ctx)
        (d / "microtech.elf").write_bytes(b"corrupted")
        with self.assertRaises(ValueError):
            archive(self.device, self.elf, self.sha, self.ctx)
        with self.assertRaises(ValueError):
            resolve(self.device, self.sha[:16])

    def test_build_context_must_identify_the_archived_elf(self):
        wrong = {"elf_sha256": "0" * 64}
        with self.assertRaises(ValueError):
            archive(self.device, self.elf, self.sha, wrong)
        image = archive(self.device, self.elf, self.sha, {"elf_sha256": self.sha})
        (image / "build-context.json").write_text(json.dumps(wrong))
        with self.assertRaisesRegex(ValueError, "disagree"):
            resolve(self.device, self.sha[:9])

        (image / "build-context.json").write_text("[1,2]")
        with self.assertRaises(ValueError):
            resolve(self.device, self.sha[:16])

    def test_invalid_and_ambiguous_prefix_and_mismatch(self):
        archive(self.device, self.elf, self.sha, self.ctx)
        for bad in ("abc", "g" * 10, "../" + "a" * 8, "a" * 65, ""):
            with self.assertRaises(ValueError):
                resolve(self.device, bad)
        with self.assertRaises(ValueError):
            archive(self.device, self.elf, "zz", self.ctx)
        with self.assertRaises(ValueError):
            archive(self.device, self.elf, "0" * 64, self.ctx)

        # Ambiguous synthetic dirs sharing first 8 hex chars.
        for suffix in ("1" * 56, "2" * 56):
            p = self.device / "images" / ("abcdef01" + suffix)
            p.mkdir()
            (p / "microtech.elf").write_bytes(self.blob)
            (p / "build-context.json").write_text("{}")
        with self.assertRaises(ValueError):
            resolve(self.device, "abcdef01")

    def test_failed_publication_cleanup(self):
        images = self.device / "images"
        with mock.patch("os.rename", side_effect=OSError("disk full")):
            with self.assertRaises(OSError):
                archive(self.device, self.elf, self.sha, self.ctx)
        self.assertFalse((images / self.sha).exists())
        self.assertEqual(list(images.iterdir()), [])


if __name__ == "__main__":
    unittest.main()
