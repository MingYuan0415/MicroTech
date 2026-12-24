#!/usr/bin/env python3
"""Static checks that skill instructions stay style and panel neutral."""

from __future__ import annotations

import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).parents[4]
SKILLS = ROOT / ".agents" / "skills"
DESIGN = ROOT / "doc" / "design"
ACTIVE = json.loads((DESIGN / "active.json").read_text(encoding="utf-8"))
CURRENT_PROFILE = json.loads(
    (DESIGN / "profiles" / f"{ACTIVE['profile']}.json").read_text(encoding="utf-8"))
CURRENT_LITERALS = "|".join(
    re.escape(value) for value in CURRENT_PROFILE["roles"].values())
BANNED = re.compile(
    r"(?:\b368\b|\b448\b|AMOLED|PLUME|AZURE|\b#000000\b|\b#14191E\b|"
    r"\b#43C6DB\b|64 px|420 px|" + CURRENT_LITERALS + ")",
    re.IGNORECASE,
)


class SkillNeutralityTest(unittest.TestCase):
    def test_all_skill_docs_have_no_current_panel_or_palette_literals(self) -> None:
        for name in ("design-contract", "visual-design", "aesthetic-review",
                     "motion-interaction", "ux-heuristics"):
            base = SKILLS / name
            docs = [base / "SKILL.md"] + sorted((base / "references").glob("*.md"))
            for path in docs:
                self.assertIsNone(
                    BANNED.search(path.read_text(encoding="utf-8")),
                    f"{path} contains a current-UI literal")


if __name__ == "__main__":
    unittest.main()
