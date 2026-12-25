"""Wire format and RGB565 conversion tests. Run with unittest discover."""

from argparse import ArgumentTypeError
from binascii import crc32
import unittest

from capture import HEADER, parse_action, rgb565, unpack


class CaptureTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.records = [bytes(2457600), bytes(307200), b'\x42' * 307200, b'']
        fields = [v for data in cls.records for v in (len(data), crc32(data))]
        cls.packet = HEADER.pack(b'CAM1', 19, *fields) + b''.join(cls.records)

    def test_frame(self):
        self.assertEqual(unpack(self.packet), (19, self.records))

    def test_controls(self):
        for action in ("trace", "isp", "ae 46", "isp 1120 1130 124 116"):
            self.assertEqual(parse_action(action), action)
        for action in ("ae 19", "ae 101", "ae 46\ncam shot", "isp 1000 1000 110",
                       "isp 1000 1000 120 170", "isp 699 1100 120 120"):
            with self.assertRaises(ArgumentTypeError):
                parse_action(action)

    def test_incomplete_or_corrupt(self):
        for bad in (self.packet[:39], self.packet[:-1], self.packet + b'!',
                    self.packet[:-1] + b'!', b'CAM0' + self.packet[4:]):
            with self.assertRaises(ValueError):
                unpack(bad)

    def test_rgb565(self):
        expected = bytes.fromhex('ff0000 00ff00 0000ff ffffff 000000')
        for wire, swap in [('00f8 e007 1f00 ffff 0000', False),
                           ('f800 07e0 001f ffff 0000', True)]:
            self.assertEqual(rgb565(bytes.fromhex(wire), (5, 1), swap).tobytes(), expected)


if __name__ == "__main__":
    unittest.main()
