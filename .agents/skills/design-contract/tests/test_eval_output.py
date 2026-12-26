#!/usr/bin/env python3
"""Check evidence handling without making a visual verdict from prose."""

from __future__ import annotations

import json
import runpy
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).parents[4]
EVALS = ROOT / "doc" / "design" / "evals"
SCRIPT = EVALS / "check_output.py"
check_output = runpy.run_path(str(SCRIPT))["check_output"]


def _case(name: str) -> dict:
    return json.loads((EVALS / "cases" / f"{name}.json").read_text(encoding="utf-8"))


class EvalOutputTest(unittest.TestCase):
    def test_keyword_lists_and_explanations_both_need_review(self) -> None:
        case = _case("warm-dark-transport")
        for output in (
                "profile_id:warm_dark target_id:panel_368x448_touch_60hz previous play/pause next icon volume",
                "Keep previous and next visible. Avoid an inline volume slider.",
                "Conserver les commandes de lecture ensemble.",
                "The captured S3 panel is 368 by 448. Compare #123456 against the rendered backdrop."):
            with self.subTest(output=output):
                result = check_output(case, output)
                self.assertEqual(result["status"], "needs_review")
                self.assertEqual(result["checked"], [])
                self.assertEqual(result["conflicts"], [])
                self.assertEqual(result["review"], case["review"])

    def test_open_case_target_conflict_detected_with_arbitrary_style(self) -> None:
        case = _case("open-weather")
        data = {"profile_id": "invented_style", "target_id": "generic_constrained"}
        result = check_output(case, json.dumps(data))
        self.assertEqual(result["status"], "conflict")
        self.assertEqual(result["checked"], ["target_id"])
        self.assertEqual([item["field"] for item in result["conflicts"]], ["target_id"])

    def test_audit_metadata_does_not_establish_visual_success(self) -> None:
        case = _case("condition-background")
        data = {"profile_id": case["profile"], "target_id": case["target"], "findings": []}
        result = check_output(case, json.dumps(data))
        self.assertEqual(result["status"], "needs_review")
        self.assertEqual(set(result["checked"]), {"profile_id", "target_id"})
        data["target_id"] = "generic_constrained"
        result = check_output(case, json.dumps(data))
        self.assertEqual(result["status"], "conflict")
        self.assertEqual(result["conflicts"][0]["field"], "target_id")

    def test_resolver_product_and_profile_conflicts_are_identified(self) -> None:
        case = _case("panel-p4-settings")
        data = {"profile": {"id": "paper_light"}, "target": {"id": case["target"]},
                "selection": {"product": "minimal"}}
        result = check_output(case, json.dumps(data))
        self.assertEqual({item["field"] for item in result["conflicts"]},
                         {"selection.product", "profile.id"})

    def test_resolution_error_compared_by_code(self) -> None:
        case = _case("dark-sparse-on-mono-target")
        result = check_output(case, json.dumps({"ok": False, "error": "COLOR_MODE_UNSUPPORTED: requires RGB"}))
        self.assertEqual(result["status"], "needs_review")
        self.assertEqual(result["checked"], ["error"])
        for data in ({"ok": False, "error": "UNKNOWN_TARGET: missing"}, {"resolved": {}}, {"ok": True}):
            self.assertEqual(check_output(case, json.dumps(data))["status"], "conflict")

    def test_empty_structured_response_counts_as_missing_evidence(self) -> None:
        for data in (None, {}, [], "  "):
            result = check_output(_case("overlay-input"), json.dumps(data))
            self.assertEqual(result["status"], "conflict")
            self.assertEqual(result["conflicts"][0]["field"], "output")

    def test_cli_reports_empty_input_and_unscored_prose(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory, "response.txt")
            for text, status in (("  ", 1), ("Never persist every move.", 0)):
                path.write_text(text, encoding="utf-8")
                result = subprocess.run([sys.executable, str(SCRIPT), "--case",
                                         str(EVALS / "cases" / "warm-dark-precision.json"),
                                         "--output", str(path)], capture_output=True, text=True)
                self.assertEqual(result.returncode, status, result.stderr)
                self.assertEqual(json.loads(result.stdout)["status"], "conflict" if status else "needs_review")


if __name__ == "__main__":
    unittest.main()
