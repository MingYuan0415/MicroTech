"""Validate the checked-in theme font resource and its manifest selection."""

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib


class ThemeFontTest(unittest.TestCase):
    def test_checked_in_font_resources(self):
        root = Path(__file__).resolve().parents[2]
        theme = root / 'layers/app_manager/app_theme'
        with tempfile.TemporaryDirectory() as tmp:
            script = Path(tmp) / 'probe.cmake'
            out = Path(tmp) / 'records'
            script.write_text(
                'include("${MANIFEST}")\n'
                'file(WRITE "${OUT}" "${MICROTECH_THEME_RESOURCE_RECORDS}")\n',
                encoding='utf-8',
            )
            subprocess.run(
                ['cmake', f'-DMANIFEST={theme / "resource_manifest.cmake"}',
                 f'-DOUT={out}', '-P', str(script)],
                check=True,
            )
            records = out.read_text(encoding='utf-8').split(';')

        font = f'{theme}/assets/font.mtf|font.mtf|0|0|0|FONT'
        self.assertEqual(records.count(font), 1)
        self.assertEqual(sum(record.endswith('|FONT') for record in records), 1)
        self.assertTrue(any('/assets/charging.svg|charging.png|' in record for record in records))
        self.assertFalse((theme / 'assets/font.ttf').exists())

        pack = theme / 'assets/font.mtf'
        data = pack.read_bytes()
        self.assertEqual(data[:4], b'MTF2')
        length, crc = struct.unpack_from('<II', data, 4)
        self.assertEqual(length, len(data))
        self.assertEqual(crc, zlib.crc32(data[12:]) & 0xFFFFFFFF)
        glyph_count = struct.unpack_from('<I', data, 24)[0]
        range_count = struct.unpack_from('<I', data, 28)[0]
        ranges_offset = struct.unpack_from('<I', data, 36)[0]
        metadata_offset = struct.unpack_from('<I', data, 60)[0]
        self.assertEqual(glyph_count, 28123)

        # Use the bundled reader to check the frequency guides, block lengths
        # and templates. Inspecting a pack needs only the standard library.
        result = subprocess.run(
            [sys.executable, '-B', '-S', '-m', 'mtfont', 'inspect', pack, '--metadata'],
            cwd=root / 'libs/mtfont', text=True, stdout=subprocess.PIPE, check=True,
        )
        info = json.loads(result.stdout)
        self.assertEqual(info['format'], 'MTF2')
        self.assertEqual(info['characters'], glyph_count)
        self.assertEqual(info['han_basic_and_a'], 27558)
        self.assertEqual(info['grid'], 320)
        self.assertEqual(info['metrics']['units'], 1000)

        ranges = [
            struct.unpack_from('<III', data, ranges_offset + i * 12)
            for i in range(range_count)
        ]
        lines = (theme / 'font-ranges.txt').read_text(encoding='utf-8').splitlines()
        self.assertEqual(len(lines), 1)
        expected = []
        for item in lines[0].split(','):
            item = item.strip()
            self.assertRegex(item, r'^U\+[0-9A-F]+(?:-U\+[0-9A-F]+)?$')
            bounds = item.split('-')
            lo = int(bounds[0][2:], 16)
            hi = int(bounds[-1][2:], 16)
            expected.append((lo, hi))
        self.assertEqual([(lo, hi) for lo, hi, _ in ranges], expected)

        total = 0
        for lo, hi, first in ranges:
            self.assertEqual(first, total)
            total += hi - lo + 1
        self.assertEqual(total, glyph_count)
        metadata = json.loads(data[metadata_offset:])
        self.assertEqual(json.loads(info['metadata']), metadata)
        self.assertEqual(metadata['weight'], 400)
        self.assertEqual(metadata['source_sha256'],
                         '763146584cf0710223441356b4395e279021b0806c196614377a7a0174ae074a')
        self.assertEqual(metadata['fit_ranges'], 'U+3400-U+4DB5,U+4E00-U+9FEF')
        notice = (theme / 'font-OFL.txt').read_text(encoding='utf-8')
        self.assertEqual(metadata['notice'], notice)
