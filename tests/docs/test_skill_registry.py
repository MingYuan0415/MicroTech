#!/usr/bin/env python3
"""Check skill discovery metadata and bundled resources."""

from __future__ import annotations

import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SKILLS = ROOT / ".agents" / "skills"


class SkillRegistryTest(unittest.TestCase):
    def _skill_dirs(self):
        return sorted(path for path in SKILLS.iterdir() if path.is_dir())

    def test_every_skill_has_matching_frontmatter_and_links(self) -> None:
        for skill in self._skill_dirs():
            with self.subTest(skill=skill.name):
                text = (skill / "SKILL.md").read_text(encoding="utf-8")
                frontmatter = re.match(r"\A---\n(.*?)\n---\n", text, re.DOTALL)
                self.assertIsNotNone(frontmatter)
                self.assertIn(f"name: {skill.name}", frontmatter[1].splitlines())
                self.assertRegex(frontmatter[1], r"(?m)^description: \S")
                linked = set(re.findall(
                    r"(?:references|assets)/[A-Za-z0-9_.-]+\.md", text))
                files = {
                    str(path.relative_to(skill))
                    for folder in ("assets", "references")
                    for path in (skill / folder).glob("*.md")
                }
                self.assertEqual(files - linked, set(),
                                 f"{skill.name} has unlinked references")
                for reference in linked:
                    self.assertTrue((skill / reference).is_file())
                agents = skill / "agents" / "openai.yaml"
                if agents.is_file():
                    self.assertIn("display_name", agents.read_text(
                        encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
