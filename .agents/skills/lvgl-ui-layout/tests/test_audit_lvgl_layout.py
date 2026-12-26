#!/usr/bin/env python3
"""Tests for the LVGL layout audit helper."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


SCRIPT = Path(__file__).parents[1] / "scripts" / "audit_lvgl_layout.py"
SPEC = importlib.util.spec_from_file_location("audit_lvgl_layout", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
AUDIT = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = AUDIT
SPEC.loader.exec_module(AUDIT)


def _codes(source: str, fixed_clusters: bool = False,
           absolute_positions: bool = False) -> set[str]:
    findings = AUDIT._audit_text(
        Path("fixture.c"), source, fixed_clusters, absolute_positions
    )
    return {finding.code for finding in findings}


class AuditLvglLayoutTest(unittest.TestCase):
    def test_multiline_passive_button_child_is_not_reported(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
    lv_obj_remove_flag(
        content,
        LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
}
"""
        self.assertNotIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_unowned_button_child_is_reported(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
}
"""
        self.assertIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_button_child_uses_last_input_setting_and_retains_its_owner(self) -> None:
        start = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
"""
        for settings, unowned in (
            ("app_ui_make_passive(content, false);", False),
            ("lv_obj_set_clickable(content, false);", False),
            ("app_ui_make_passive(content, true);", True),
            ("app_ui_make_passive(content, scrollable);", True),
            ("lv_obj_set_clickable(content, false); "
             "lv_obj_add_flag(content, LV_OBJ_FLAG_CLICKABLE);", True),
            ("app_ui_make_passive(content, false); "
             "lv_obj_set_clickable(content, true);", True),
            ("lv_obj_set_event_bubble(content, true); "
             "lv_obj_set_event_bubble(content, false);", True),
            ("lv_obj_set_event_bubble(content, true); "
             "lv_obj_set_event_bubble(content, forward);", True),
            ("lv_obj_add_event_cb(content, tap, LV_EVENT_CLICKED, NULL); "
             "app_ui_make_passive(content, true);", False),
            ("lv_obj_set_event_bubble(content, true); "
             "lv_obj_set_clickable(content, true);", False),
        ):
            with self.subTest(settings=settings):
                codes = _codes(start + settings + "\n}")
                self.assertEqual("BUTTON_CHILD_INPUT" in codes, unowned)

    def test_clickable_label_setter_is_detected(self) -> None:
        source = "void f(void) { lv_obj_t *label = lv_label_create(button); "
        self.assertIn("CLICKABLE_LABEL", _codes(
            source + "lv_obj_set_clickable(label, true); }"))
        self.assertNotIn("CLICKABLE_LABEL", _codes(
            source + "lv_obj_set_clickable(label, false); }"))

    def test_event_bubble_resolves_button_child_input(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
    lv_obj_add_flag(content, LV_OBJ_FLAG_EVENT_BUBBLE);
}
"""
        self.assertNotIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_clickable_without_owner_is_still_reported(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
    lv_obj_add_flag(content, LV_OBJ_FLAG_CLICKABLE);
}
"""
        self.assertIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_draw_callback_does_not_resolve_button_child_input(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
    lv_obj_add_event_cb(content, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
}
"""
        self.assertIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_clicked_callback_resolves_button_child_input(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_t *content = lv_obj_create(button);
    lv_obj_add_event_cb(content, clicked_cb, LV_EVENT_CLICKED, NULL);
}
"""
        self.assertNotIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_button_names_do_not_leak_across_functions(self) -> None:
        source = """
void first(void)
{
    lv_obj_t *button = lv_button_create(parent);
}

void second(lv_obj_t *button)
{
    lv_obj_t *content = lv_obj_create(button);
}
"""
        self.assertNotIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_widget_reassignment_updates_object_kind(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *item = lv_label_create(parent);
    lv_obj_set_style_text_font(
        item, app_ui_font(APP_THEME_FONT_BODY), 0);
    lv_label_set_text(item, "value");
    item = lv_obj_create(parent);
    lv_obj_add_flag(item, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *button = lv_button_create(parent);
    button = lv_obj_create(parent);
    lv_obj_t *content = lv_obj_create(button);
}
"""
        codes = _codes(source)
        self.assertNotIn("CLICKABLE_LABEL", codes)
        self.assertNotIn("BUTTON_CHILD_INPUT", codes)

    def test_nested_declaration_shadows_outer_button(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *button = lv_button_create(parent);
    {
        lv_obj_t *button = lv_obj_create(parent);
        lv_obj_t *content = lv_obj_create(button);
    }
}
"""
        self.assertNotIn("BUTTON_CHILD_INPUT", _codes(source))

    def test_late_font_is_reported_without_line_window(self) -> None:
        filler = "\n".join(f"    int value_{index} = {index};"
                           for index in range(20))
        source = f"""
void build(void)
{{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, "value");
{filler}
    lv_obj_set_style_text_font(
        label, app_ui_font(APP_THEME_FONT_BODY), 0);
}}
"""
        self.assertIn("TEXT_BEFORE_SETUP", _codes(source))

    def test_multiline_theme_font_before_text_is_accepted(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(
        label,
        app_ui_font(APP_THEME_FONT_BODY),
        0);
    lv_label_set_text(
        label,
        "value");
}
"""
        codes = _codes(source)
        self.assertNotIn("MISSING_EXPLICIT_FONT", codes)
        self.assertNotIn("TEXT_BEFORE_SETUP", codes)
        self.assertNotIn("FONT_ROLE_REVIEW", codes)

    def test_ordinary_text_rejects_default_font(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, LV_FONT_DEFAULT, 0);
    lv_label_set_text(label, "value");
}
"""
        self.assertIn("TEXT_FONT_ROLE", _codes(source))

    def test_symbol_requires_default_font(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *icon = lv_label_create(parent);
    lv_obj_set_style_text_font(
        icon, app_ui_font(APP_THEME_FONT_BODY), 0);
    lv_label_set_text(icon, LV_SYMBOL_RIGHT);
}
"""
        self.assertIn("SYMBOL_FONT", _codes(source))

    def test_indirect_symbol_requires_font_role_review(self) -> None:
        source = """
void build(const char *symbol)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, LV_FONT_DEFAULT, 0);
    lv_label_set_text(label, symbol);
}
"""
        codes = _codes(source)
        self.assertNotIn("SYMBOL_FONT", codes)
        self.assertNotIn("TEXT_FONT_ROLE", codes)
        self.assertIn("FONT_ROLE_REVIEW", codes)

    def test_symbol_helper_requires_font_role_review(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_style_text_font(label, LV_FONT_DEFAULT, 0);
    lv_label_set_text(label, lookup_symbol());
}
"""
        codes = _codes(source)
        self.assertIn("FONT_ROLE_REVIEW", codes)
        self.assertNotIn("TEXT_FONT_ROLE", codes)

    def test_ordinary_text_on_icon_named_label_uses_theme_font(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *icon = lv_label_create(parent);
    lv_obj_set_style_text_font(
        icon, app_ui_font(APP_THEME_FONT_BODY), 0);
    lv_label_set_text(icon, "Network name");
}
"""
        codes = _codes(source)
        self.assertNotIn("SYMBOL_FONT", codes)
        self.assertNotIn("FONT_ROLE_REVIEW", codes)

    def test_comments_do_not_create_findings(self) -> None:
        source = """
void build(void)
{
    /* lv_obj_set_pos(fake, 1, 2);
       lv_label_set_long_mode(fake, LV_LABEL_LONG_DOT); */
}
"""
        self.assertEqual(set(), _codes(source))

    def test_preprocessor_aliases_do_not_create_findings(self) -> None:
        source = """
#define LV_LABEL_LONG_DOT LV_LABEL_LONG_MODE_DOTS
#define POSITION_OBJECT(obj) \\
    lv_obj_set_pos((obj), 1, 2)
void build(void)
{
}
"""
        self.assertEqual(set(), _codes(source))

    def test_position_declaration_is_not_a_layout_decision(self) -> None:
        source = """
extern void
lv_obj_set_pos(lv_obj_t *object, int32_t x, int32_t y);
"""
        call = source + "void f(void) { lv_obj_set_pos(items[0], x, y); }"
        self.assertNotIn("ABSOLUTE_POSITION", _codes(call))
        self.assertNotIn(
            "ABSOLUTE_POSITION", _codes(source, absolute_positions=True)
        )
        self.assertIn("ABSOLUTE_POSITION", _codes(
            call, absolute_positions=True))

    def test_absolute_dot_and_fixed_cluster_are_reported(self) -> None:
        source = """
void build(void)
{
    lv_obj_set_pos(one, 1, 2);
    lv_obj_set_size(two, 3, 4);
    lv_obj_set_width(three, 5);
    lv_obj_set_height(four, 6);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
}
"""
        codes = _codes(source, fixed_clusters=True)
        self.assertNotIn("ABSOLUTE_POSITION", codes)
        self.assertIn("DOT_TRUNCATION", codes)
        self.assertIn("FIXED_GEOMETRY_CLUSTER", codes)
        self.assertIn("ABSOLUTE_POSITION", _codes(
            source, fixed_clusters=True, absolute_positions=True))

    def test_dot_without_width_is_reported(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *name = lv_label_create(row);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}
"""
        self.assertIn("DOT_WITHOUT_WIDTH", _codes(source))
        self.assertIn("DOT_TRUNCATION", _codes(source))

    def test_content_width_does_not_bound_dot_label(self) -> None:
        for setter in (
                "lv_obj_set_width(name, LV_SIZE_CONTENT);",
                "lv_obj_set_size(name, LV_SIZE_CONTENT, LV_SIZE_CONTENT);"):
            with self.subTest(setter=setter):
                source = f"""
void build(void)
{{
    lv_obj_t *name = lv_label_create(row);
    {setter}
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}}
"""
                self.assertIn("DOT_WITHOUT_WIDTH", _codes(source))

    def test_fixed_and_percentage_widths_bound_dot_label(self) -> None:
        for width in ("72", "LV_PCT(80)"):
            with self.subTest(width=width):
                source = f"""
void build(void)
{{
    lv_obj_t *name = lv_label_create(row);
    lv_obj_set_width(name, {width});
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}}
"""
                self.assertNotIn("DOT_WITHOUT_WIDTH", _codes(source))

    def test_zero_width_requires_positive_flex_growth(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *name = lv_label_create(row);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}
"""
        self.assertIn("DOT_WITHOUT_WIDTH", _codes(source))

    def test_finite_max_width_bounds_dot_label(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *name = lv_label_create(row);
    lv_obj_set_style_max_width(name, LV_PCT(80), 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}
"""
        self.assertNotIn("DOT_WITHOUT_WIDTH", _codes(source))

    def test_dot_with_flex_grow_is_accepted(self) -> None:
        source = """
void build(void)
{
    lv_obj_t *name = lv_label_create(row);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
}
"""
        self.assertNotIn("DOT_WITHOUT_WIDTH", _codes(source))

    def test_fixed_geometry_clusters_do_not_cross_functions(self) -> None:
        source = """
void first(void)
{
    lv_obj_set_width(one, 1);
    lv_obj_set_height(one, 2);
}
void second(void)
{
    lv_obj_set_width(two, 3);
    lv_obj_set_height(two, 4);
}
"""
        self.assertNotIn(
            "FIXED_GEOMETRY_CLUSTER", _codes(source, fixed_clusters=True)
        )

    def test_empty_source_directory_fails(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            result = subprocess.run(
                [sys.executable, str(SCRIPT), "--strict", directory],
                check=False,
                capture_output=True,
                text=True,
            )
        self.assertEqual(2, result.returncode)
        self.assertIn("no C/C++ source files", result.stderr)

    def test_strict_distinguishes_findings_from_advice(self) -> None:
        cases = (
            ("lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);", 1, "DOT_WITHOUT_WIDTH"),
            ("lv_obj_set_pos(label, 1, 2);", 0, "ABSOLUTE_POSITION"),
            ("lv_obj_set_width(label, 80); lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);",
             0, "DOT_TRUNCATION"),
            ("lv_obj_t *child = lv_obj_create(button);", 1, "BUTTON_CHILD_INPUT"),
            ("lv_obj_t *child = lv_obj_create(button); lv_obj_set_clickable(child, active);",
             0, "BUTTON_CHILD_INPUT"),
            ("lv_obj_set_style_text_font(label, custom_font, 0); lv_label_set_text(label, value);",
             0, "FONT_ROLE_REVIEW"),
        )
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "source.c"
            for statement, status, code in cases:
                with self.subTest(statement=statement):
                    source.write_text(
                        "void build(void) { lv_obj_t *button = lv_button_create(parent); "
                        "lv_obj_t *label = lv_label_create(button); " + statement + " }",
                        encoding="utf-8",
                    )
                    result = subprocess.run(
                        [sys.executable, str(SCRIPT), "--strict", "--absolute-positions", str(source)],
                        capture_output=True, text=True)
                    self.assertEqual(result.returncode, status, result.stdout)
                    self.assertIn(code, result.stdout)

    def test_clickable_label_with_handler_or_bubbling_has_an_owner(self) -> None:
        start = "void f(void) { lv_obj_t *label = lv_label_create(button); lv_obj_set_clickable(label, true); "
        for change in ("lv_obj_set_event_bubble(label, true);",
                       "lv_obj_add_event_cb(label, tap, LV_EVENT_CLICKED, NULL);",
                       "lv_obj_set_clickable(label, false);"):
            self.assertNotIn("CLICKABLE_LABEL", _codes(start + change + " }"))

    def test_decode_failure_returns_two(self) -> None:
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "source.c"
            source.write_bytes(b"\xff\xfe\x00")
            result = subprocess.run(
                [sys.executable, str(SCRIPT), str(source)],
                check=False,
                capture_output=True,
                text=True,
            )
        self.assertEqual(2, result.returncode)
        self.assertIn("cannot decode", result.stderr)


if __name__ == "__main__":
    unittest.main()
