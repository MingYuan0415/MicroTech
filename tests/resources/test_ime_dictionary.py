"""Validate the static pinyin dictionary used by app_ui_ime.

The dictionary is generated from the MIT-licensed 100ask data.  The app-owned
T9 engine assumes each entry has a lowercase pinyin key and that every
candidate string is valid UTF-8 Chinese; a malformed entry would make a pinyin
syllable silently lose candidates.
"""

from pathlib import Path
import re
import unittest


PROJECT_ROOT = Path(__file__).resolve().parents[2]
DICT_PATH = (PROJECT_ROOT / "layers" / "apps" / "common" / "src" /
             "app_ui_ime_dict.c")
ENTRY_RE = re.compile(r'\{\s*"([a-z]+)"\s*,\s*"([^"]*)"\s*\}')
MIN_ENTRIES = 390
MIN_CHARS = 4000


class ImeDictionaryTest(unittest.TestCase):
    def setUp(self) -> None:
        self.text = DICT_PATH.read_text(encoding="utf-8")
        self.entries = ENTRY_RE.findall(self.text)

    def test_dictionary_is_complete(self) -> None:
        self.assertGreaterEqual(len(self.entries), MIN_ENTRIES)
        characters = sum(len(chars) for _, chars in self.entries)
        self.assertGreaterEqual(characters, MIN_CHARS)

    def test_entries_are_sorted_and_unique(self) -> None:
        pinyin = [py for py, _ in self.entries]
        self.assertEqual(pinyin, sorted(pinyin))
        self.assertEqual(len(pinyin), len(set(pinyin)))
        self.assertIn("{ NULL, NULL },", self.text)

    def test_candidates_are_common_cjk(self) -> None:
        for pinyin, chars in self.entries:
            self.assertTrue(chars, pinyin)
            for char in chars:
                self.assertGreaterEqual(ord(char), 0x4E00, pinyin)
                self.assertLessEqual(ord(char), 0x9FFF, pinyin)


if __name__ == "__main__":
    unittest.main()
