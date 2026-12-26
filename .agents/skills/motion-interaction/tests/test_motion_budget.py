#!/usr/bin/env python3
"""Tests for the embedded motion budget validator."""

from __future__ import annotations

import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).parents[4]
PROFILE_SCRIPT = ROOT / ".agents" / "skills" / "design-contract" / "scripts" / "design_profile.py"
BUDGET_SCRIPT = Path(__file__).parents[1] / "scripts" / "motion_budget.py"


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


DESIGN = _load("design_profile_motion", PROFILE_SCRIPT)
BUDGET = _load("motion_budget", BUDGET_SCRIPT)
PROFILES = ROOT / "doc" / "design" / "profiles"
TARGETS = ROOT / "doc" / "design" / "targets"


def _context(profile: str = "dark_sparse", target: str = "panel_368x448_touch_60hz") -> dict:
    profile_data = json.loads((PROFILES / f"{profile}.json").read_text(encoding="utf-8"))
    target_data = json.loads((TARGETS / f"{target}.json").read_text(encoding="utf-8"))
    return DESIGN.resolve(profile_data, target_data)


def _codes(result: dict) -> set[str]:
    return {finding["code"] for finding in result["findings"]}


def _advisory_codes(result: dict) -> set[str]:
    return {finding["code"] for finding in result["advisories"]}


class MotionBudgetTest(unittest.TestCase):
    def test_clean_micro_plan_passes(self) -> None:
        plan = {
            "profile_id": "dark_sparse",
            "target_id": "panel_240x320_touch_30hz",
            "items": [{
                "id": "button-press", "trigger": "press", "property": "opacity",
                "duration_ms": 120, "objects": 1, "loop": False,
                "mechanism": "style_transition",
            }],
        }
        result = BUDGET.validate_plan(plan, _context("dark_sparse", "panel_240x320_touch_30hz"))
        self.assertEqual(result["findings"], [])

    def test_version_pins_must_match_context(self) -> None:
        case = {
            "profile_id": "dark_sparse",
            "target_id": "panel_240x320_touch_30hz",
            "items": [],
        }
        for key, code in (("profile_version", "PROFILE_VERSION_MISMATCH"),
                          ("target_version", "TARGET_VERSION_MISMATCH")):
            plan = dict(case)
            plan[key] = 99
            result = BUDGET.validate_plan(
                plan, _context("dark_sparse", "panel_240x320_touch_30hz"))
            self.assertIn(code, _codes(result), key)

    def test_invalid_version_pin_is_rejected(self) -> None:
        plan = {"profile_version": True, "items": []}
        result = BUDGET.validate_plan(plan, _context())
        self.assertIn("INVALID_PROFILE_VERSION", _codes(result))

    def test_duration_over_budget(self) -> None:
        plan = {"items": [{"id": "page-enter", "trigger": "navigate", "property": "translate_y",
                           "duration_ms": 300, "objects": 1, "loop": False,
                           "mechanism": "lv_anim"}]}
        result = BUDGET.validate_plan(plan, _context("dark_sparse", "panel_240x320_touch_30hz"))
        self.assertIn("DURATION_EXCEEDS_BUDGET", _codes(result))

    def test_too_many_objects(self) -> None:
        plan = {"items": [{"id": "stagger", "trigger": "navigate", "property": "translate_y",
                           "duration_ms": 100, "objects": 5, "loop": False,
                           "mechanism": "lv_anim"}]}
        result = BUDGET.validate_plan(plan, _context("dark_sparse", "panel_240x320_touch_30hz"))
        self.assertIn("TOO_MANY_OBJECTS", _codes(result))

    def test_cumulative_objects_are_limited(self) -> None:
        plan = {"items": [
            {"id": str(index), "trigger": "navigate", "property": "opacity",
             "duration_ms": 100, "objects": 2, "loop": False,
             "mechanism": "style_transition"}
            for index in range(3)
        ]}
        result = BUDGET.validate_plan(
            plan, _context("dark_sparse", "panel_240x320_touch_30hz"))
        self.assertIn("TOTAL_OBJECTS_EXCEEDS_BUDGET", _codes(result))

    def test_exclusive_phases_share_the_peak_budget(self) -> None:
        context = _context("dark_sparse", "panel_368x448_touch_60hz")
        item = {"mechanism": "lv_anim", "property": "opacity", "objects": 1}
        plan = {"items": [dict(item, exclusive_phase=phase) for phase in ("enter", "exit", "error")]}
        plan["items"].append(item)
        result = BUDGET.validate_plan(plan, context)
        self.assertEqual(result["limits"]["peak_objects"], 2)
        self.assertEqual(result["findings"], [])
        plan["items"].extend(item for _ in range(3))
        result = BUDGET.validate_plan(plan, context)
        self.assertEqual(result["limits"]["peak_objects"], 5)
        self.assertIn("TOTAL_OBJECTS_EXCEEDS_BUDGET", _codes(result))

    def test_none_target_accepts_instant_plan(self) -> None:
        plan = {"items": [{"id": "press", "trigger": "press",
                           "duration_ms": 0, "objects": 0, "loop": False,
                           "mechanism": "none"}]}
        result = BUDGET.validate_plan(plan, _context("mono_industrial", "panel_128x64_mono_keypad"))
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["limits"]["peak_objects"], 0)

    def test_none_target_rejects_animated_or_looping_plan(self) -> None:
        plan = {"items": [{"id": "press", "trigger": "press", "property": "opacity",
                           "duration_ms": 100, "objects": 1, "loop": False,
                           "mechanism": "style_transition"}]}
        result = BUDGET.validate_plan(plan, _context("mono_industrial", "panel_128x64_mono_keypad"))
        self.assertIn("MOTION_NOT_ALLOWED", _codes(result))
        plan = {"items": [{"id": "press", "trigger": "press",
                           "duration_ms": 0, "objects": 0, "loop": True,
                           "mechanism": "none"}]}
        result = BUDGET.validate_plan(plan, _context("mono_industrial", "panel_128x64_mono_keypad"))
        self.assertIn("INVALID_LOOP", _codes(result))

    def test_instant_plan_cannot_have_nonzero_duration_or_objects(self) -> None:
        plan = {"items": [{"id": "press", "trigger": "press",
                           "duration_ms": 100, "objects": 1, "loop": False,
                           "mechanism": "none"}]}
        result = BUDGET.validate_plan(plan, _context())
        self.assertIn("INSTANT_DURATION_NONZERO", _codes(result))
        self.assertIn("INSTANT_OBJECTS_NONZERO", _codes(result))

    def test_keypad_and_list_are_high_frequency(self) -> None:
        for trigger in ("keypad", "list", "list_navigation"):
            plan = {"items": [{"id": trigger, "trigger": trigger,
                               "property": "opacity", "duration_ms": 100,
                               "objects": 1, "loop": False,
                               "mechanism": "style_transition"}]}
            result = BUDGET.validate_plan(plan, _context())
            self.assertEqual(result["findings"], [], trigger)
            self.assertEqual(result["advisories"][0]["code"], "HIGH_FREQUENCY_ANIMATION")

    def test_layout_property_is_advisory(self) -> None:
        plan = {"items": [{"id": "grow", "trigger": "navigate", "property": "width",
                           "duration_ms": 100, "objects": 1, "loop": False,
                           "mechanism": "lv_anim"}]}
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertIn("PROPERTY_EXPENSIVE", _advisory_codes(result))

    def test_custom_mechanism_and_arbitrary_properties_are_advisory(self) -> None:
        plan = {"items": [{"id": "arc", "trigger": "navigate",
                           "property": "arc_angle", "duration_ms": 100,
                           "objects": 1, "loop": False,
                           "mechanism": "custom"}]}
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertIn("PROPERTY_UNMODELED", _advisory_codes(result))
        plan["items"][0]["property"] = "rotation"
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertIn("PROPERTY_UNMODELED", _advisory_codes(result))
        plan["items"][0]["property"] = "opacity"
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertIn("VERIFY_CUSTOM_MOTION", _advisory_codes(result))
        for property_value in (None, "", "   "):
            plan = {"items": [{"id": "bad", "mechanism": "custom",
                               "property": property_value, "objects": 1}]}
            result = BUDGET.validate_plan(plan, _context())
            self.assertIn("PROPERTY_UNKNOWN", _codes(result))

    def test_looping_animations_are_accepted_with_lifecycle_advisory(self) -> None:
        for mechanism, prop in (("lv_anim", "opacity"), ("style_transition", "translate_y"),
                                ("custom", "arc_angle")):
            plan = {"items": [{"id": "pulse", "trigger": "idle", "property": prop,
                               "duration_ms": 250, "objects": 1, "loop": True,
                               "mechanism": mechanism}]}
            result = BUDGET.validate_plan(plan, _context())
            self.assertEqual(result["findings"], [], mechanism)
            self.assertIn("VERIFY_LOOP_LIFECYCLE", _advisory_codes(result), mechanism)

    def test_loading_spinner_counts_against_peak_and_motion_level(self) -> None:
        spinner = {"id": "progress", "trigger": "loading", "mechanism": "spinner", "loop": True}
        plan = {"items": [spinner]}
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["limits"]["peak_objects"], 1)
        self.assertEqual(result["advisories"][0]["code"], "VERIFY_SPINNER_LIFETIME")
        mono = _context("mono_industrial", "panel_128x64_mono_keypad")
        self.assertIn("MOTION_NOT_ALLOWED", _codes(BUDGET.validate_plan(plan, mono)))
        plan["items"].append({"mechanism": "lv_anim", "objects": 4, "property": "opacity"})
        self.assertIn("TOTAL_OBJECTS_EXCEEDS_BUDGET", _codes(BUDGET.validate_plan(plan, _context())))

    def test_spinner_cannot_mask_other_loops_or_skip_object_cost(self) -> None:
        spinner = {"trigger": "loading", "mechanism": "spinner", "loop": True}
        for changes, expected in [({"objects": 0}, "INVALID_OBJECT_COUNT"),
                                  ({"loop": "true"}, "INVALID_LOOP"),
                                  ({"property": "width"}, "INVALID_SPINNER"),
                                  ({"trigger": "idle"}, "INVALID_SPINNER")]:
            result = BUDGET.validate_plan({"items": [dict(spinner, **changes)]}, _context())
            self.assertIn(expected, _codes(result))
        looped = BUDGET.validate_plan(
            {"items": [dict(spinner, mechanism="lv_anim", property="opacity")]}, _context())
        self.assertEqual(looped["findings"], [])
        self.assertIn("VERIFY_LOOP_LIFECYCLE", _advisory_codes(looped))

    def test_non_finite_duration_and_invalid_items_are_rejected(self) -> None:
        for value in (False, float("nan"), float("inf")):
            plan = {"items": [{"mechanism": "lv_anim", "property": "opacity", "duration_ms": value}]}
            self.assertIn("INVALID_DURATION", _codes(BUDGET.validate_plan(plan, _context())))
        self.assertIn("INVALID_PLAN", _codes(BUDGET.validate_plan({"items": {}}, _context())))

    def test_cli_rejects_an_item_passed_as_the_whole_plan(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            plan = Path(directory, "plan.json")
            context = Path(directory, "context.json")
            context.write_text(json.dumps(_context()))
            spinner = {"mechanism": "spinner", "trigger": "loading", "loop": True}
            for data, status in ((spinner, 2), ([spinner], 2), ({"items": [spinner]}, 0)):
                plan.write_text(json.dumps(data))
                result = subprocess.run([sys.executable, str(BUDGET_SCRIPT), "--check",
                                         "--plan", str(plan), "--context", str(context)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, status, result.stderr)
                self.assertNotIn("Traceback", result.stderr)
                if status == 0:
                    self.assertEqual(json.loads(result.stdout)["limits"]["peak_objects"], 1)

    def test_back_animation_is_advisory_within_budget(self) -> None:
        plan = {"items": [{"id": "back", "trigger": "back", "property": "translate_x",
                           "duration_ms": 100, "objects": 1, "loop": False,
                           "mechanism": "lv_anim"}]}
        result = BUDGET.validate_plan(plan, _context())
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["advisories"][0]["code"], "HIGH_FREQUENCY_ANIMATION")
        plan["items"][0]["duration_ms"] = 1000
        self.assertIn("DURATION_EXCEEDS_BUDGET", _codes(BUDGET.validate_plan(plan, _context())))

    def test_blur_shadow_and_gradient_require_explicit_target_permission(self) -> None:
        for prop in ("blur", "shadow", "background_gradient"):
            plan = {"items": [{"id": prop, "trigger": "navigate", "property": prop,
                               "duration_ms": 100, "objects": 1, "loop": False,
                               "mechanism": "lv_anim"}]}
            result = BUDGET.validate_plan(plan, _context())
            self.assertIn("PROPERTY_NOT_ALLOWED", _codes(result))
        permissive = _context("dark_sparse", "panel_480x480_touch_60hz")
        for prop in ("shadow", "background_gradient"):
            plan = {"items": [{"id": prop, "trigger": "navigate", "property": prop,
                               "duration_ms": 100, "objects": 1, "loop": False,
                               "mechanism": "lv_anim"}]}
            result = BUDGET.validate_plan(plan, permissive)
            self.assertEqual(result["findings"], [], prop)
            self.assertIn("PROPERTY_EXPENSIVE", _advisory_codes(result), prop)
        plan["items"][0]["property"] = "blur"
        self.assertIn("PROPERTY_NOT_ALLOWED", _codes(BUDGET.validate_plan(plan, permissive)))

    def test_home_arc_angle_uses_target_budget_and_optional_style_advisory(self) -> None:
        plan = {"items": [{"id": "home-arc", "trigger": "home", "mechanism": "lv_anim",
                           "property": "arc_angle", "duration_ms": 250, "objects": 1,
                           "loop": False}]}
        for target in ("panel_320x480_touch_30hz", "panel_368x448_touch_60hz"):
            context = _context("warm_dark", target)
            result = BUDGET.validate_plan(plan, context)
            self.assertEqual(result["findings"], [], target)
            self.assertEqual(result["motion_level"], "standard")
            self.assertEqual(result["limits"]["max_motion_ms"], 250)
            self.assertEqual(result["limits"]["max_animated_objects"], 4)
            self.assertFalse(any(code.startswith("STYLE_") for code in _advisory_codes(result)))
            style = BUDGET.validate_plan(plan, context, compare_style=True)
            self.assertEqual(style["findings"], [], target)
            self.assertIn("STYLE_DURATION_LIMIT", _advisory_codes(style))
            self.assertNotIn("STYLE_PEAK_LIMIT", _advisory_codes(style))

            over = dict(plan, items=[dict(plan["items"][0], duration_ms=251)])
            self.assertIn("DURATION_EXCEEDS_BUDGET", _codes(BUDGET.validate_plan(over, context)))
            too_many = dict(plan, items=[dict(plan["items"][0], objects=5)])
            self.assertIn("TOO_MANY_OBJECTS", _codes(BUDGET.validate_plan(too_many, context)))
            peak = dict(plan, items=[dict(plan["items"][0]) for _ in range(5)])
            self.assertIn("TOTAL_OBJECTS_EXCEEDS_BUDGET",
                          _codes(BUDGET.validate_plan(peak, context)))

    def test_style_comparison_only_reports_actual_departures(self) -> None:
        item = {"mechanism": "lv_anim", "property": "opacity", "duration_ms": 100}
        plan = {"items": [item]}
        context = _context("warm_dark")
        result = BUDGET.validate_plan(plan, context, compare_style=True)
        self.assertEqual(result["advisories"], [])
        item["objects"] = 3
        result = BUDGET.validate_plan(plan, context, compare_style=True)
        self.assertEqual(_advisory_codes(result), {"STYLE_PEAK_LIMIT"})
        result = BUDGET.validate_plan(plan, _context("neutral"), compare_style=True)
        self.assertEqual(result["findings"], [])
        self.assertIn("STYLE_LEVEL_LIMIT", _advisory_codes(result))

    def test_cli_compare_style_is_advisory_only(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            plan = Path(directory, "plan.json")
            context = Path(directory, "context.json")
            plan.write_text(json.dumps({"items": [{
                "id": "home-arc", "trigger": "home", "mechanism": "lv_anim",
                "property": "arc_angle", "duration_ms": 250, "objects": 1, "loop": False,
            }]}))
            context.write_text(json.dumps(_context("warm_dark", "panel_368x448_touch_60hz")))
            base = [sys.executable, str(BUDGET_SCRIPT), "--check",
                    "--plan", str(plan), "--context", str(context)]
            result = subprocess.run(base, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertNotIn("STYLE_DURATION_LIMIT",
                             _advisory_codes(json.loads(result.stdout)))
            result = subprocess.run(base + ["--compare-style"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            output = json.loads(result.stdout)
            self.assertEqual(output["findings"], [])
            self.assertIn("STYLE_DURATION_LIMIT", _advisory_codes(output))
            plan.write_text(json.dumps({"items": [{
                "id": "home-arc", "trigger": "home", "mechanism": "lv_anim",
                "property": "arc_angle", "duration_ms": 251, "objects": 1, "loop": False,
            }]}))
            result = subprocess.run(base + ["--compare-style"], capture_output=True, text=True)
            self.assertEqual(result.returncode, 2, result.stderr)

    def test_older_resolved_only_context_falls_back_to_resolved_limits(self) -> None:
        legacy = _context("warm_dark", "panel_368x448_touch_60hz")
        del legacy["target"]["resources"]
        item = {"id": "home-arc", "trigger": "home", "mechanism": "lv_anim",
                "property": "arc_angle", "objects": 1, "loop": False}
        plan = {"items": [dict(item, duration_ms=150)]}
        result = BUDGET.validate_plan(plan, legacy)
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["limits"]["max_motion_ms"], 150)
        self.assertEqual(result["motion_level"], "micro")
        result = BUDGET.validate_plan(plan, legacy, compare_style=True)
        self.assertFalse(any(code.startswith("STYLE_") for code in _advisory_codes(result)))
        plan["items"][0]["duration_ms"] = 151
        self.assertIn("DURATION_EXCEEDS_BUDGET", _codes(BUDGET.validate_plan(plan, legacy)))


if __name__ == "__main__":
    unittest.main()
