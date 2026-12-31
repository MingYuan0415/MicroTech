#!/usr/bin/env python3
"""Tests for the profile-aware LVGL tree audit."""

from __future__ import annotations

import copy
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).parents[4]
PROFILE_SCRIPT = ROOT / ".agents" / "skills" / "design-contract" / "scripts" / "design_profile.py"
AUDIT_SCRIPT = Path(__file__).parents[1] / "scripts" / "style_audit.py"


def _load(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


DESIGN = _load("design_profile", PROFILE_SCRIPT)
AUDIT = _load("style_audit", AUDIT_SCRIPT)
PROFILES = ROOT / "doc" / "design" / "profiles"
TARGETS = ROOT / "doc" / "design" / "targets"


def _context(profile: str = "dark_sparse", target: str = "panel_368x448_touch_60hz") -> dict:
    profile_data = json.loads((PROFILES / f"{profile}.json").read_text(encoding="utf-8"))
    target_data = json.loads((TARGETS / f"{target}.json").read_text(encoding="utf-8"))
    return DESIGN.resolve(profile_data, target_data)


def _node(kind: str = "lv_obj", x: int = 0, y: int = 0, w: int = 100, h: int = 100,
          **styles) -> dict:
    return {
        "type": kind,
        "coords": {"x": x, "y": y, "w": w, "h": h},
        "styles": styles,
        "children": [],
    }


def _codes(result: dict) -> set[str]:
    return {finding["code"] for finding in result["findings"]}


def _advice(result: dict) -> set[str]:
    return {item["code"] for item in result["advisories"]}


class StyleAuditTest(unittest.TestCase):
    def test_clean_tree_passes(self) -> None:
        context = _context()
        display = context["target"]["display"]
        root = _node("lv_obj", w=display["width"], h=display["height"],
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        label = _node("lv_label", x=16, y=16, w=200, h=30,
                      text="Settings", text_color=context["resolved"]["colors"]["ink"], bg_opa=0)
        root["children"].append(label)
        result = AUDIT.audit_tree(root, context)
        self.assertEqual(result["findings"], [])

    def test_rounded_content_check_ignores_gesture_root_but_not_corner_text(self) -> None:
        context = _context(target="panel_480x480_touch_30hz")
        colors = context["resolved"]["colors"]
        root = _node("lv_obj", w=480, h=480, bg_color=colors["canvas"], bg_opa=255)
        root["flags"] = {"clickable": True}
        label = _node(
            "lv_label", x=8, y=8, w=160, h=30,
            text_color=colors["ink"], bg_opa=0)
        label["text"] = "Title"
        root["children"].append(label)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("OUTSIDE_SAFE_AREA", _advice(result))
        self.assertEqual(result["summary"]["advisories"], 1)

        root["children"][0]["coords"] = {"x": 30, "y": 30, "w": 160, "h": 30}
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("OUTSIDE_SAFE_AREA", _advice(result))

    def test_safe_area_respects_scroll_travel_and_floating_controls(self) -> None:
        context = _context(target="panel_480x480_touch_30hz")
        page = _node(w=480, h=480)
        page["flags"] = {"clickable": True, "scrollable": True}
        label = _node("lv_label", x=30, y=450, w=120, h=24)
        label["text"] = "Last item"
        page["children"].append(label)
        for travel, floating, outside in ((17, False, False), (16, False, True), (17, True, True)):
            with self.subTest(travel=travel, floating=floating):
                page["scroll"] = {"dir": 12, "bottom": travel}
                label["flags"] = {"floating": floating}
                self.assertEqual("OUTSIDE_SAFE_AREA" in _advice(AUDIT.audit_tree(page, context)), outside)

    def test_safe_area_uses_effective_click_padding(self) -> None:
        context = _context(target="panel_480x480_touch_30hz")
        row = _node(x=23, y=405, w=434, h=52)
        key = _node("lv_button", x=23, y=405, w=69, h=52, ext_click_pad=2)
        key["flags"] = {"clickable": True}
        row["children"].append(key)
        self.assertNotIn("OUTSIDE_SAFE_AREA", _advice(AUDIT.audit_tree(row, context)))
        row["coords"]["x"] = 21
        self.assertIn("OUTSIDE_SAFE_AREA", _advice(AUDIT.audit_tree(row, context)))

    def test_colour_outside_profile_is_reported(self) -> None:
        context = _context()
        root = _node("lv_obj", w=200, h=100, bg_color="#123456", bg_opa=255)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("BG_COLOR_NOT_IN_PROFILE", _advice(result))
        self.assertEqual(result["findings"], [])

    def test_palette_differences_are_grouped_at_painting_nodes(self) -> None:
        root = _node(bg_color="#102441", bg_opa=255)
        for _ in range(4):
            root["children"].append(_node("lv_label", text_color="#EEEEEE", bg_opa=0))
        result = AUDIT.audit_tree(root, _context("warm_dark"), compare_style=True)
        self.assertEqual(result["findings"], [])
        self.assertEqual({item["code"]: item["count"] for item in result["advisories"]},
                         {"BG_COLOR_NOT_IN_PROFILE": 1, "TEXT_COLOR_NOT_IN_PROFILE": 4})

    def test_small_covered_descendant_does_not_hide_parent_fill(self) -> None:
        root = _node(bg_color="#123456", bg_opa=255)
        nested = _node(w=20, h=20)
        nested["children"].append(_node(w=20, h=20, bg_color="#000000", bg_opa=255))
        root["children"].append(nested)
        self.assertIn("BG_COLOR_NOT_IN_PROFILE",
                      _advice(AUDIT.audit_tree(root, _context(), compare_style=True)))

    def test_artwork_needs_inspection_only_behind_exposed_text(self) -> None:
        root = _node(bg_color="#FFFFFF", bg_opa=255)
        art = _node("lv_image", w=50)
        art["image_semantic_id"] = "dynamic"
        panel = _node(bg_color="#FFFFFF", bg_opa=204)
        panel["children"].append(_node("lv_label", w=40, text_color="#FFFFFF"))
        panel["children"].append(_node("lv_label", x=50, w=40, text_color="#FFFFFF"))
        root["children"].extend([art, panel])
        result = AUDIT.audit_tree(root, _context())
        self.assertIn("CONTRAST_UNVERIFIED", _advice(result))
        self.assertEqual([f["node"] for f in result["findings"]], ["lv_label@50,0"])
        panel["styles"]["bg_opa"] = 255
        result = AUDIT.audit_tree(root, _context())
        self.assertNotIn("CONTRAST_UNVERIFIED", _advice(result))
        self.assertEqual([f["code"] for f in result["findings"]], ["CONTRAST_FAIL"] * 2)

    def test_translucent_fill_over_solid_is_composited(self) -> None:
        root = _node(bg_color="#000000", bg_opa=255)
        child = _node("lv_label", bg_color="#FFFFFF", bg_opa=180, text_color="#FFFFFF")
        root["children"].append(child)
        self.assertIn("CONTRAST_FAIL", _codes(AUDIT.audit_tree(root, _context())))
        child["styles"]["bg_opa"] = 32
        self.assertNotIn("CONTRAST_FAIL", _codes(AUDIT.audit_tree(root, _context())))

    def test_check_keeps_measurable_failures_separate_from_style(self) -> None:
        root = _node(bg_color="#102441", bg_opa=255, radius=13, pad_top=13)
        button = _node("lv_button", w=60, h=60)
        button["flags"] = {"clickable": True}
        root["children"].append(button)
        with tempfile.TemporaryDirectory() as directory:
            tree = Path(directory, "tree.json")
            context = Path(directory, "context.json")
            context.write_text(json.dumps(_context("warm_dark")))
            for w, expected in [(60, 0), (20, 2)]:
                button["coords"]["w"] = w
                tree.write_text(json.dumps(root))
                run = subprocess.run([sys.executable, str(AUDIT_SCRIPT), "--check",
                                      "--compare-style", "--tree", str(tree),
                                      "--context", str(context)],
                                     capture_output=True, text=True)
                self.assertEqual(run.returncode, expected, run.stderr)
                result = json.loads(run.stdout)
                self.assertEqual(result["summary"]["advisories"], 3)
                self.assertEqual(_codes(result), {"TOUCH_TARGET_SMALL"} if expected else set())

    def test_low_contrast_is_a_blocker(self) -> None:
        context = copy.deepcopy(_context())
        context["resolved"]["colors"]["ink"] = "#777777"
        root = _node("lv_obj", w=200, h=100, bg_color="#FFFFFF", bg_opa=255)
        label = _node("lv_label", w=100, h=30, text="Low", text_color="#777777", bg_opa=0)
        root["children"].append(label)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("CONTRAST_FAIL", _codes(result))

    def test_contrast_size_estimate_follows_the_resolved_scale(self) -> None:
        context = _context("warm_dark")
        root = _node("lv_label", bg_color="#FFFFFF", bg_opa=255,
                     text_color="#888888", line_height=34)
        for heading, requires_body in ((36, True), (30, False)):
            context["resolved"]["type_px"]["heading"] = heading
            result = AUDIT.audit_tree(root, context)
            self.assertEqual("CONTRAST_FAIL" in _codes(result), requires_body)

    def test_touch_target_below_profile_minimum(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        button = _node("lv_button", w=40, h=40, bg_color="#000000", bg_opa=255)
        button["flags"] = {"clickable": True}
        root["children"].append(button)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_off_scale_radius_and_spacing(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        card = _node("lv_obj", x=16, y=16, w=300, h=100,
                     bg_color=context["resolved"]["colors"]["surface_1"], bg_opa=255, radius=13,
                     pad_left=13, pad_right=13, pad_top=16, pad_bottom=16)
        root["children"].append(card)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("OFF_SCALE_RADIUS", _advice(result))
        self.assertIn("OFF_SCALE_SPACING", _advice(result))

    def test_profile_mismatch_is_reported(self) -> None:
        context = _context("dark_sparse")
        tree = {"profile_id": "paper_light", "tree": _node("lv_obj")}
        result = AUDIT.audit_tree(tree, context)
        self.assertIn("PROFILE_MISMATCH", _codes(result))

    def test_composed_screen_size_must_match_even_behind_an_overlay(self) -> None:
        context = _context("warm_dark", "panel_320x480_touch_30hz")
        root = _node(w=368, h=448)
        self.assertEqual(_codes(AUDIT.audit_tree(root, context)), set())
        top = dict(_node(w=320, h=480), covers_screen=True)
        for tree in (dict(root, overlays=[]), {"tree": root, "overlays": [top]},
                     {"ok": True, "result": {"tree": dict(root, overlays=[top])}}):
            self.assertEqual(_codes(AUDIT.audit_tree(tree, context)), {"TARGET_MISMATCH"})

    def test_hidden_covering_layer_does_not_suppress_visible_findings(self) -> None:
        root = _node(w=368, h=448)
        root["children"] = [dict(_node("lv_button", w=20, h=20), flags={"clickable": True})]
        root["overlays"] = [dict(_node(), flags={"hidden": True}, covers_screen=True)]
        self.assertIn("TOUCH_TARGET_SMALL", _codes(AUDIT.audit_tree(root, _context())))

    def test_overlay_roots_are_audited(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        overlay = _node("lv_obj", w=368, h=448,
                        bg_color="#123456", bg_opa=255)
        composed = dict(root, overlays=[overlay])
        for tree in (composed, {"tree": composed}, {"result": {"tree": composed}},
                     {"id": 1, "ok": True, "result": {"tree": composed}},
                     {"tree": root, "overlays": [overlay]}):
            result = AUDIT.audit_tree(tree, context, compare_style=True)
            self.assertEqual(_advice(result), {"BG_COLOR_NOT_IN_PROFILE"})
            self.assertEqual(result["findings"], [])

    def test_check_rejects_failed_or_missing_tree_evidence(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            tree = Path(directory) / "tree.json"
            context = Path(directory) / "context.json"
            context.write_text(json.dumps(_context()))
            for capture, diagnostic in (
                    ({"id": 1, "ok": False, "error": "tree dump failed"}, "tree dump failed"),
                    ({"ok": True}, "result.tree"), ({"result": {}}, "result.tree"),
                    ({"result": {"tree": None}}, "node type"), ({}, "node type"),
                    ([], "capture object"), (dict(_node(), overlays=[{}]), "overlay root")):
                with self.subTest(capture=capture):
                    tree.write_text(json.dumps(capture))
                    result = subprocess.run([sys.executable, str(AUDIT_SCRIPT), "--check",
                                             "--tree", str(tree), "--context", str(context)],
                                            capture_output=True, text=True)
                    self.assertEqual(result.returncode, 2)
                    self.assertIn(diagnostic, result.stderr)
                    self.assertEqual(result.stdout, "")

    def test_opaque_layer_excludes_only_lower_layers_from_budgets(self) -> None:
        context = _context()
        context["resolved"]["max_icon_count"] = 1
        colors = context["resolved"]["colors"]
        page, top, system = [_node(w=368, h=448) for _ in range(3)]
        for layer, role in zip((page, top, system), ("accent", "success", "warning")):
            chip = _node(bg_color=colors[role], bg_opa=255)
            chip["image_semantic_id"] = role
            layer["children"].append(chip)
        page["overlays"] = [top, system]
        for marker in (None, False):
            if marker is not None:
                top["covers_screen"] = marker
            result = AUDIT.audit_tree(page, context, compare_style=True)
            self.assertIn("TOO_MANY_ACCENT_ROLES", _advice(result))
            self.assertIn("TOO_MANY_ICONS", _codes(result))
        top["covers_screen"] = True
        self.assertEqual(_advice(AUDIT.audit_tree(page, context, compare_style=True)), set())
        self.assertEqual(_codes(AUDIT.audit_tree(page, context, compare_style=True)),
                         {"TOO_MANY_ICONS"})
        system["covers_screen"] = True
        self.assertEqual(_codes(AUDIT.audit_tree(page, context, compare_style=True)), set())

    def test_clickable_row_height_is_within_touch_target(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        row = _node("lv_button", x=20, y=76, w=328, h=60,
                    bg_color=context["resolved"]["colors"]["surface_1"], bg_opa=255)
        row["flags"] = {"clickable": True}
        root["children"].append(row)
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_track_and_tint_roles_are_part_of_the_palette(self) -> None:
        context = _context()
        for role in ("track", "accent_tint", "success_tint", "warning_tint", "danger_tint"):
            colour = context["resolved"]["colors"][role]
            node = _node("lv_obj", w=100, h=100, bg_color=colour, bg_opa=255)
            result = AUDIT.audit_tree(node, context, compare_style=True)
            self.assertNotIn("BG_COLOR_NOT_IN_PROFILE", _advice(result), colour)

    def test_accent_role_budget_is_checked(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        colors = context["resolved"]["colors"]
        for index, role in enumerate(("accent", "success", "warning")):
            root["children"].append(
                _node("lv_obj", x=index * 20, y=0, w=10, h=10,
                      bg_color=colors[role], bg_opa=255))
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("TOO_MANY_ACCENT_ROLES", _advice(result))

    def test_icon_budget_is_checked(self) -> None:
        context = copy.deepcopy(_context())
        context["resolved"]["max_icon_count"] = 1
        root = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        for index, image_id in enumerate(("ui_one", "ui_two")):
            image = _node("lv_image", x=index * 32, y=0, w=28, h=28, bg_opa=0)
            image["image_semantic_id"] = image_id
            root["children"].append(image)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("TOO_MANY_ICONS", _codes(result))

    def test_opaque_root_cover_is_not_reported_as_background_colour(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#F5F5F5", bg_opa=255)
        cover = _node("lv_obj", w=368, h=448, bg_color="#000000", bg_opa=255)
        root["children"].append(cover)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["advisories"], [])

    def test_mono_context_accepts_monochrome_tree(self) -> None:
        context = _context("mono_industrial", "panel_128x64_mono_keypad")
        root = _node("lv_obj", w=128, h=64,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        label = _node("lv_label", w=80, h=12, text="MENU",
                      text_color=context["resolved"]["colors"]["ink"], bg_opa=0)
        root["children"].append(label)
        result = AUDIT.audit_tree(root, context)
        self.assertEqual(result["findings"], [])

    def test_hidden_subtree_is_ignored(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        hidden = _node("lv_obj", w=100, h=100, bg_color="#123456", bg_opa=255)
        hidden["flags"] = {"hidden": True}
        root["children"].append(hidden)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertNotIn("BG_COLOR_NOT_IN_PROFILE", _advice(result))

    def test_hidden_cover_does_not_hide_parent_background(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448, bg_color="#F5F5F5", bg_opa=255)
        hidden = _node("lv_obj", w=368, h=448,
                       bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        hidden["flags"] = {"hidden": True}
        root["children"].append(hidden)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("BG_COLOR_NOT_IN_PROFILE", _advice(result))

    def test_ext_click_pad_expands_touch_target(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        slider = _node("lv_slider", x=28, y=22, w=312, h=16, ext_click_pad=22)
        slider["flags"] = {"clickable": True}
        root["children"].append(slider)
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))
        slider["coords"]["y"] = 0
        result = AUDIT.audit_tree(root, context)
        self.assertIn("TOUCH_TARGET_SMALL", _codes(result))
        self.assertIn("38 is below", result["findings"][0]["message"])

    def test_fixed_ancestor_clips_padding_and_groups_equal_keys(self) -> None:
        context = _context("warm_dark", "panel_320x480_touch_30hz")
        row = _node(y=390, w=320, h=36)
        for x in (10, 110):
            key = _node("lv_button", x=x, y=392, w=72, h=32, ext_click_pad=6)
            key["flags"] = {"clickable": True}
            row["children"].append(key)
        result = AUDIT.audit_tree(row, context)
        self.assertEqual(result["summary"]["blockers"], 2)
        self.assertEqual(len(result["findings"]), 1)
        self.assertEqual(result["findings"][0]["count"], 2)
        self.assertIn("84x36", result["findings"][0]["message"])
        self.assertIn("84x44", result["findings"][0]["message"])
        row["flags"] = {"overflow_visible": True}
        row["styles"]["ext_draw_size"] = 4
        self.assertFalse(AUDIT.audit_tree(row, context)["findings"])

    def test_scroll_can_reveal_a_key_only_along_its_axis_and_within_travel(self) -> None:
        context = _context("warm_dark")
        root = _node(w=368, h=448)
        page = _node(y=80, w=368, h=368)
        page["flags"] = {"scrollable": True}
        page["scroll"] = {"dir": 12, "bottom": 32}
        key = _node("lv_button", x=10, y=428, w=72, h=52)
        key["flags"] = {"clickable": True}
        page["children"].append(key)
        root["children"].append(page)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(AUDIT.audit_tree(root, context)))
        for direction, travel, floating in ((3, 32, False), (12, 10, False), (12, 32, True)):
            page["scroll"] = {"dir": direction, "bottom": travel}
            key["flags"]["floating"] = floating
            self.assertIn("TOUCH_TARGET_SMALL", _codes(AUDIT.audit_tree(root, context)))

    def test_matrix_needs_individual_key_probes(self) -> None:
        for kind in ("lv_keyboard", "lv_buttonmatrix"):
            board = _node(kind, w=368, h=220)
            board["flags"] = {"clickable": True}
            result = AUDIT.audit_tree(board, _context())
            self.assertIn("CHECK_MATRIX_KEYS", _advice(result))
            self.assertFalse(result["findings"])

    def test_clickable_parent_is_used_for_nested_switch(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        row = _node("lv_button", w=328, h=72)
        row["flags"] = {"clickable": True}
        switch = _node("lv_switch", w=60, h=34)
        switch["flags"] = {"clickable": True}
        row["children"].append(switch)
        root["children"].append(row)
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))
        self.assertIn("CHECK_TOGGLE_ROW", _advice(result))

    def test_tappable_row_does_not_expand_a_drag_surface(self) -> None:
        for kind in ("lv_slider", "lv_roller"):
            row = _node("lv_button", w=280, h=64)
            row["flags"] = {"clickable": True}
            editor = _node(kind, x=20, y=24, w=240, h=16)
            editor["flags"] = {"clickable": True}
            row["children"].append(editor)
            for target in ("panel_320x480_touch_30hz", "panel_368x448_touch_60hz"):
                with self.subTest(kind=kind, target=target):
                    context = _context("warm_dark", target)
                    editor["styles"]["ext_click_pad"] = 0
                    self.assertIn("TOUCH_TARGET_SMALL", _codes(AUDIT.audit_tree(row, context)))
                    editor["styles"]["ext_click_pad"] = 18
                    self.assertNotIn("TOUCH_TARGET_SMALL", _codes(AUDIT.audit_tree(row, context)))

    def test_duplicate_accent_colour_is_counted(self) -> None:
        context = _context("paper_light", "panel_240x320_touch_30hz")
        root = _node("lv_obj", w=240, h=320,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        colors = context["resolved"]["colors"]
        for role in ("accent", "success", "warning"):
            root["children"].append(_node("lv_obj", w=10, h=10,
                                          bg_color=colors[role], bg_opa=255))
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("TOO_MANY_ACCENT_ROLES", _advice(result))

    def test_mono_target_does_not_report_accent_roles(self) -> None:
        context = _context("mono_industrial", "panel_128x64_mono_keypad")
        root = _node("lv_obj", w=128, h=64,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        button = _node("lv_button", w=40, h=20, bg_color="#000000", bg_opa=255)
        button["flags"] = {"clickable": True}
        root["children"].append(button)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertNotIn("TOO_MANY_ACCENT_ROLES", _advice(result))

    def test_visible_false_subtree_is_ignored(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        hidden = _node("lv_obj", w=100, h=100, bg_color="#123456", bg_opa=255)
        hidden["flags"] = {"visible": False}
        root["children"].append(hidden)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertNotIn("BG_COLOR_NOT_IN_PROFILE", _advice(result))

    def test_passive_button_is_not_a_touch_target(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        button = _node("lv_button", w=30, h=30, bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        button["flags"] = {"clickable": False}
        root["children"].append(button)
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_transparent_radius_is_not_checked(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        button = _node("lv_button", w=200, h=40, radius=10, bg_opa=0,
                       border_width=0)
        button["flags"] = {"clickable": True}
        root["children"].append(button)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertNotIn("OFF_SCALE_RADIUS", _advice(result))

    def test_visible_border_colour_not_in_profile_is_reported(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        card = _node("lv_obj", w=200, h=100, bg_opa=0, radius=12,
                     border_color="#123456", border_width=2, border_opa=255)
        root["children"].append(card)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertIn("BORDER_COLOR_NOT_IN_PROFILE", _advice(result))

    def test_transparent_border_does_not_enable_radius(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        card = _node("lv_obj", w=200, h=100, bg_opa=0, radius=13,
                     border_width=1, border_opa=0)
        root["children"].append(card)
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertNotIn("OFF_SCALE_RADIUS", _advice(result))

    def test_clickable_lv_obj_is_a_touch_target(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        tile = _node("lv_obj", w=30, h=30,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        tile["flags"] = {"clickable": True}
        root["children"].append(tile)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_clickable_lv_obj_row_covers_nested_switch(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        row = _node("lv_obj", w=328, h=60)
        row["flags"] = {"clickable": True, "scrollable": False}
        switch = _node("lv_switch", w=60, h=34)
        switch["flags"] = {"clickable": True}
        row["children"].append(switch)
        root["children"].append(row)
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_clickable_full_page_container_does_not_mask_small_child(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        scrim = _node("lv_obj", w=368, h=448,
                      bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        scrim["flags"] = {"clickable": True, "scrollable": False}
        button = _node("lv_button", w=40, h=40,
                       bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        button["flags"] = {"clickable": True}
        scrim["children"].append(button)
        root["children"].append(scrim)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_unknown_image_is_reported_and_not_counted_as_known(self) -> None:
        context = copy.deepcopy(_context())
        context["resolved"]["max_icon_count"] = 1
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255)
        for index in range(3):
            image = _node("lv_image", x=index * 40, y=0, w=32, h=32)
            image["image_semantic_id"] = "unknown"
            root["children"].append(image)
        result = AUDIT.audit_tree(root, context)
        self.assertIn("UNKNOWN_IMAGE", _advice(result))
        self.assertNotIn("UNKNOWN_IMAGE", _codes(result))
        self.assertNotIn("TOO_MANY_ICONS", _codes(result))

    def test_style_advisories_are_opt_in_and_no_spacing_skips_padding(self) -> None:
        context = _context("warm_dark")
        root = _node(bg_color="#102441", bg_opa=255, radius=13, pad_top=13)
        quiet = AUDIT.audit_tree(root, context)
        self.assertEqual(quiet["findings"], [])
        self.assertEqual(quiet["advisories"], [])
        result = AUDIT.audit_tree(root, context, compare_style=True)
        self.assertEqual(_advice(result), {"BG_COLOR_NOT_IN_PROFILE",
                                           "OFF_SCALE_RADIUS", "OFF_SCALE_SPACING"})
        with tempfile.TemporaryDirectory() as directory:
            tree = Path(directory) / "tree.json"
            context_path = Path(directory) / "context.json"
            tree.write_text(json.dumps(root))
            context_path.write_text(json.dumps(context))
            for flags, expected in (
                    ([], set()),
                    (["--compare-style"], {"BG_COLOR_NOT_IN_PROFILE",
                                           "OFF_SCALE_RADIUS", "OFF_SCALE_SPACING"}),
                    (["--compare-style", "--no-spacing"], {"BG_COLOR_NOT_IN_PROFILE",
                                                           "OFF_SCALE_RADIUS"})):
                with self.subTest(flags=flags):
                    run = subprocess.run([sys.executable, str(AUDIT_SCRIPT),
                                          "--tree", str(tree), "--context",
                                          str(context_path), *flags],
                                         capture_output=True, text=True)
                    self.assertEqual(run.returncode, 0, run.stderr)
                    self.assertEqual(_advice(json.loads(run.stdout)), expected)

    def test_solid_overlapping_sibling_makes_contrast_unverified_by_paint_order(self) -> None:
        context = _context()
        root = _node("lv_obj", w=200, h=100, bg_color="#000000", bg_opa=255)
        solid = _node("lv_obj", w=100, h=100, bg_color="#FFFFFF", bg_opa=255)
        black = _node("lv_label", x=10, y=10, w=80, h=30, text="Black",
                      text_color="#000000", bg_opa=0)
        white = _node("lv_label", x=10, y=50, w=80, h=30, text="White",
                      text_color="#FFFFFF", bg_opa=0)
        root["children"] = [solid, black, white]
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("CONTRAST_FAIL", _codes(result))
        self.assertEqual(
            sum(item["count"] for item in result["advisories"]
                if item["code"] == "CONTRAST_UNVERIFIED"), 2)
        root["children"] = [black, white, solid]
        result = AUDIT.audit_tree(root, context)
        self.assertNotIn("CONTRAST_UNVERIFIED", _advice(result))
        self.assertIn("CONTRAST_FAIL", _codes(result))

    def test_custom_drawing_and_shared_input_need_live_evidence(self) -> None:
        root = _node("lv_button", w=150, h=70, bg_color="#000000", bg_opa=255)
        root["flags"] = {"clickable": True}
        label = _node("lv_label", w=20, h=20, text_color="#000000")
        label["flags"] = {"clickable": True}
        root["children"] = [_node("lv_custom"), label]
        result = AUDIT.audit_tree(root, _context())
        self.assertEqual(result["findings"], [])
        self.assertEqual(_advice(result), {"CHECK_HIT_AREA", "CONTRAST_UNVERIFIED"})

    def test_small_standalone_widgets_are_touch_targets(self) -> None:
        for kind in ("lv_image", "lv_label", "lv_arc"):
            node = _node(kind, w=20, h=20)
            node["flags"] = {"clickable": True}
            with self.subTest(kind=kind):
                self.assertIn("TOUCH_TARGET_SMALL",
                              _codes(AUDIT.audit_tree(node, _context())))

    def test_unknown_clickable_small_type_gets_hit_area_advisory(self) -> None:
        node = _node("lv_custom", w=20, h=20)
        node["flags"] = {"clickable": True}
        result = AUDIT.audit_tree(node, _context())
        self.assertIn("CHECK_HIT_AREA", _advice(result))
        self.assertNotIn("TOUCH_TARGET_SMALL", _codes(result))

    def test_pad_row_is_checked_when_spacing_enabled(self) -> None:
        context = _context()
        root = _node("lv_obj", w=368, h=448,
                     bg_color=context["resolved"]["colors"]["canvas"], bg_opa=255,
                     pad_row=13)
        result = AUDIT.audit_tree(root, context, check_spacing=True, compare_style=True)
        self.assertIn("OFF_SCALE_SPACING", _advice(result))
        result = AUDIT.audit_tree(root, context, check_spacing=False, compare_style=True)
        self.assertNotIn("OFF_SCALE_SPACING", _advice(result))


if __name__ == "__main__":
    unittest.main()
