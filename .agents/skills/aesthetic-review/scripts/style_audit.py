#!/usr/bin/env python3
"""Check measurable LVGL risks and group visual differences for inspection.

The --check exit status covers findings only. Use --compare-style to
include palette and scale differences in the advisory output.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path
from typing import Any

TOUCH_TYPES = {"lv_obj", "lv_button", "lv_switch", "lv_slider",
               "lv_checkbox", "lv_dropdown", "lv_roller", "lv_image", "lv_label", "lv_arc"}
TEXT_TYPES = {"lv_label"}


def _hex(value: Any) -> str | None:
    if isinstance(value, str) and value.startswith("#") and len(value) == 7:
        return value.upper()
    return None


def _srgb(value: int) -> float:
    normalized = value / 255.0
    return normalized / 12.92 if normalized <= 0.04045 else ((normalized + 0.055) / 1.055) ** 2.4


def luminance(color: str) -> float:
    value = color.lstrip("#")
    red, green, blue = (int(value[index:index + 2], 16) for index in (0, 2, 4))
    return 0.2126 * _srgb(red) + 0.7152 * _srgb(green) + 0.0722 * _srgb(blue)


def contrast(first: str, second: str) -> float:
    a, b = luminance(first), luminance(second)
    lighter, darker = max(a, b), min(a, b)
    return (lighter + 0.05) / (darker + 0.05)


def _blend(foreground: str, background: str, opacity: int) -> str:
    """Estimate an LVGL fill over a flat known background before panel quantization."""
    def channel(index: int) -> int:
        front = int(foreground[index:index + 2], 16)
        back = int(background[index:index + 2], 16)
        return round((front * opacity + back * (255 - opacity)) / 255)

    return "#" + "".join(f"{channel(index):02X}" for index in (1, 3, 5))


def _style(node: dict[str, Any]) -> dict[str, Any]:
    value = node.get("styles")
    return value if isinstance(value, dict) else {}


def _coords(node: dict[str, Any]) -> dict[str, Any]:
    value = node.get("coords")
    return value if isinstance(value, dict) else {}


def _expanded_rect(node: dict[str, Any]) -> dict[str, float]:
    coords = _coords(node)
    styles = _style(node)
    pad = styles.get("ext_click_pad", 0)
    if not isinstance(pad, (int, float)) or pad < 0:
        pad = 0
    try:
        return {
            "x": float(coords["x"]) - pad,
            "y": float(coords["y"]) - pad,
            "w": float(coords["w"]) + 2 * pad,
            "h": float(coords["h"]) + 2 * pad,
        }
    except (KeyError, TypeError, ValueError):
        return {}


def _reachable_size(node: dict[str, Any], ancestors: tuple[dict[str, Any], ...],
                    viewport: dict[str, Any]) -> tuple[int, int]:
    """Upper bound on the usable rectangle after scrolling and clipping."""
    rect = _expanded_rect(node)
    if not rect:
        return 0, 0
    result = []
    for axis, size, limit, before, after, direction in (
            ("x", "w", viewport["width"], "left", "right", 3),
            ("y", "h", viewport["height"], "top", "bottom", 12)):
        # Track possible positions separately from the largest intact span.
        # Scroll travel can reveal a folded item but cannot enlarge it.
        low = rect[axis]
        span = rect[size]
        high = low + span
        child = node
        for parent in reversed(ancestors):
            flags = parent.get("flags") or {}
            scroll = parent.get("scroll") or {}
            if (flags.get("scrollable") and scroll.get("dir", 0) & direction
                    and not (child.get("flags") or {}).get("floating")):
                low -= max(0, scroll.get(after, 0))
                high += max(0, scroll.get(before, 0))
            child = parent
            box = _coords(parent)
            if axis not in box or size not in box:
                continue
            extra = 0
            if flags.get("overflow_visible"):
                if "ext_draw_size" not in _style(parent):
                    continue
                extra = _style(parent)["ext_draw_size"]
            low = max(low, box[axis] - extra)
            high = min(high, box[axis] + box[size] + extra)
            span = min(span, high - low)
        start = viewport.get(axis, 0)
        span = min(span, min(high, start + limit) - max(low, start))
        result.append(max(0, int(span)))
    return result[0], result[1]


def _contains(outer: dict[str, float], inner: dict[str, float]) -> bool:
    if not outer or not inner:
        return False
    cx = inner["x"] + inner["w"] / 2
    cy = inner["y"] + inner["h"] / 2
    return (outer["x"] <= cx <= outer["x"] + outer["w"] and
            outer["y"] <= cy <= outer["y"] + outer["h"])


def _node_label(node: dict[str, Any]) -> str:
    kind = node.get("type", "unknown")
    coords = _coords(node)
    return f"{kind}@{coords.get('x', '?')},{coords.get('y', '?')}"


def _covers(outer: dict[str, Any], inner: dict[str, Any]) -> bool:
    ox, oy = outer.get("x"), outer.get("y")
    ow, oh = outer.get("w"), outer.get("h")
    ix, iy = inner.get("x"), inner.get("y")
    iw, ih = inner.get("w"), inner.get("h")
    if not all(isinstance(value, (int, float)) for value in
               (ox, oy, ow, oh, ix, iy, iw, ih)):
        return False
    return ox <= ix and oy <= iy and ox + ow >= ix + iw and oy + oh >= iy + ih


def _overlaps(a: dict[str, Any], b: dict[str, Any]) -> bool:
    try:
        return (a["x"] < b["x"] + b["w"] and b["x"] < a["x"] + a["w"] and
                a["y"] < b["y"] + b["h"] and b["y"] < a["y"] + a["h"])
    except (KeyError, TypeError):
        return True  # Incomplete geometry cannot establish a clear background.


def _is_hidden(node: dict[str, Any]) -> bool:
    flags = node.get("flags") or {}
    return bool(flags.get("hidden")) or flags.get("visible") is False


def _is_row_container(node: dict[str, Any], min_touch: int) -> bool:
    """Find a possible shared tap surface for a small child."""
    if node.get("type") not in {"lv_obj", "lv_button"} or min_touch <= 0:
        return False
    flags = node.get("flags") or {}
    if flags.get("scrollable") is True:
        return False
    height = _coords(node).get("h", 0)
    if not isinstance(height, (int, float)) or height <= 0:
        return False
    return height <= 2 * min_touch


def _has_opaque_cover(node: dict[str, Any], coords: dict[str, Any]) -> bool:
    for child in node.get("children") or []:
        if not isinstance(child, dict):
            continue
        if _is_hidden(child):
            continue
        styles = _style(child)
        if styles.get("bg_opa") == 255 and _covers(_coords(child), coords):
            return True
        if _has_opaque_cover(child, coords):
            return True
    return False


def _finding(code: str, severity: str, node: dict[str, Any], message: str) -> dict[str, Any]:
    return {
        "code": code,
        "severity": severity,
        "node": _node_label(node),
        "message": message,
    }


def _capture_layers(tree: dict[str, Any]) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    if not isinstance(tree, dict):
        raise ValueError("expected a sim.tree capture object")
    if "error" in tree or ("ok" in tree and tree["ok"] is not True):
        raise ValueError(f"sim.tree failed: {tree.get('error', 'invalid RPC status')}")
    if "ok" in tree or "result" in tree:
        payload = tree.get("result")
        if not isinstance(payload, dict) or "tree" not in payload:
            raise ValueError("sim.tree response is missing result.tree")
    else:
        payload = tree
    root = payload.get("tree", payload)
    if not isinstance(root, dict) or not isinstance(root.get("type"), str) or not root["type"]:
        raise ValueError("tree root must have a node type")
    overlays = root.get("overlays", payload.get("overlays", []))
    if not isinstance(overlays, list):
        raise ValueError("tree.overlays must be a list")
    # A composed capture identifies the full screen even when a higher
    # layer obscures it. A standalone node could be only a subtree.
    viewport = _coords(root) if "overlays" in root or "overlays" in payload else {}
    roots = [root]
    for overlay in overlays:
        if not isinstance(overlay, dict) or not isinstance(overlay.get("type"), str) or not overlay["type"]:
            raise ValueError("overlay root must have a node type")
        if _is_hidden(overlay):
            continue
        if overlay.get("covers_screen") is True:
            roots.clear()
        roots.append(overlay)
    return viewport, roots


def audit_tree(tree: dict[str, Any], context: dict[str, Any],
               check_spacing: bool = True, compare_style: bool = False) -> dict[str, Any]:
    viewport, roots = _capture_layers(tree)
    resolved = context["resolved"]
    rules = context["profile"]["rules"]
    style_axes = context["profile"]["style_axes"]
    colors = {value.upper() for value in resolved["colors"].values()}
    role_map: dict[str, set[str]] = {}
    for role, value in resolved["colors"].items():
        role_map.setdefault(value.upper(), set()).add(role)
    canvas = resolved["colors"]["canvas"].upper()
    radius_scale = {int(value) for value in resolved["radius_px"]}
    space_scale = {int(value) for value in resolved["space_px"]}
    min_touch = int(resolved["min_touch_px"])
    # sim.tree gives the line box, not the actual glyph size. Use the
    # resolved heading as a proxy for large text across type scales.
    heading = resolved["type_px"]["heading"]
    max_icons = int(resolved["max_icon_count"])
    max_accents = int(rules.get("max_accent_roles", 99))
    image_ids: set[str] = set()
    base_roles = {"canvas", "surface_1", "surface_2", "surface_pressed",
                  "surface_low", "border", "track", "ink", "ink_muted",
                  "ink_faint", "on_accent"}
    accent_roles = {"accent", "success", "warning", "danger",
                    "accent_tint", "success_tint", "warning_tint", "danger_tint"}
    accent_colors = {
        color for color, roles in role_map.items()
        if roles & accent_roles and not roles & base_roles
    }
    mono_target = context["target"]["display"]["color_mode"] == "mono"
    accents_used: set[str] = set()
    min_contrast_body = float(resolved.get(
        "min_contrast_body", rules.get("min_contrast_body", 4.5)))
    min_contrast_large = float(resolved.get(
        "min_contrast_large", rules.get("min_contrast_large", 3.0)))
    min_contrast_faint = float(resolved.get(
        "min_contrast_faint", rules.get("min_contrast_faint", 4.0)))
    findings: list[dict[str, Any]] = []
    advisories: dict[tuple[str, str], dict[str, Any]] = {}

    def advise(code: str, node: dict[str, Any], message: str) -> None:
        # Keep a sample location and count repeated uses of the same treatment.
        key = (code, message)
        if key not in advisories:
            advisories[key] = {"code": code, "node": _node_label(node),
                               "message": message, "count": 0}
        advisories[key]["count"] += 1

    tree_profile = tree.get("profile_id")
    tree_target = tree.get("target_id")
    display = context["target"]["display"]
    safe = resolved.get("content_bounds")
    if tree_profile and tree_profile != context["profile"]["id"]:
        findings.append({
            "code": "PROFILE_MISMATCH",
            "severity": "blocker",
            "node": "tree",
            "message": f"tree is {tree_profile}, context is {context['profile']['id']}",
        })
    if tree_target and tree_target != context["target"]["id"]:
        findings.append({
            "code": "TARGET_MISMATCH",
            "severity": "blocker",
            "node": "tree",
            "message": f"tree is {tree_target}, context is {context['target']['id']}",
        })
    elif ("w" in viewport and "h" in viewport and
          (viewport["w"], viewport["h"]) != (display["width"], display["height"])):
        findings.append({
            "code": "TARGET_MISMATCH",
            "severity": "blocker",
            "node": "tree",
            "message": f"capture is {viewport['w']}x{viewport['h']}, "
                       f"context is {display['width']}x{display['height']}",
        })

    # Track earlier paint in traversal order. An opaque parent resets the
    # starting index for its descendants. Register its own fill only after
    # visiting them so the fill counts as a sibling layer on later branches.
    painted: list[dict[str, Any]] = []
    touch_groups: dict[tuple[str, str], dict[str, Any]] = {}

    def visit(node: dict[str, Any], inherited_bg: str, first_paint: int = 0,
              ancestors: tuple[dict[str, Any], ...] = ()) -> None:
        if not isinstance(node, dict):
            return
        flags = node.get("flags") or {}
        if _is_hidden(node):
            return
        styles = _style(node)
        bg_color = _hex(styles.get("bg_color"))
        bg_opa = styles.get("bg_opa", 0)
        bg_visible = isinstance(bg_opa, (int, float)) and bg_opa > 0
        border_color = _hex(styles.get("border_color"))
        border_width = styles.get("border_width", 0)
        border_opa = styles.get("border_opa", 255)
        border_visible = (
            isinstance(border_width, (int, float)) and border_width > 0 and
            isinstance(border_opa, (int, float)) and border_opa >= 200)
        background = inherited_bg
        if bg_color and bg_visible:
            if bg_opa >= 255:
                background = bg_color
                first_paint = len(painted)
            else:
                background = _blend(bg_color, inherited_bg, bg_opa)
        text_color = _hex(styles.get("text_color"))
        text = node.get("text")
        node_type = node.get("type", "")
        # The tree only describes flat fills for ordinary containers.
        # Other widget classes can paint their own content behind text.
        custom_paint = node_type not in {"lv_obj", "lv_button", "lv_label"}
        if custom_paint or (bg_visible and not bg_color):
            painted.append(_coords(node))
        image_id = node.get("image_semantic_id")
        if isinstance(image_id, str) and image_id:
            if image_id == "unknown":
                advise("UNKNOWN_IMAGE", node, "Verify the source and cost of unrecognized image data.")
            else:
                image_ids.add(image_id)

        if (compare_style and bg_opa == 255 and not mono_target
                and bg_color in accent_colors):
            accents_used.add(bg_color)
        if (compare_style and bg_visible and bg_color and bg_color not in colors
                and not _has_opaque_cover(node, _coords(node))):
            advise("BG_COLOR_NOT_IN_PROFILE", node,
                   f"background {bg_color} is outside the reference palette")
        if compare_style and border_visible and border_color and border_color not in colors:
            advise("BORDER_COLOR_NOT_IN_PROFILE", node,
                   f"border {border_color} is outside the reference palette")
        if text_color and text != "" and (text is not None or node_type in TEXT_TYPES):
            if compare_style and text_color not in colors:
                advise("TEXT_COLOR_NOT_IN_PROFILE", node,
                       f"text {text_color} is outside the reference palette")
            if any(_overlaps(_coords(node), area) for area in painted[first_paint:]):
                advise("CONTRAST_UNVERIFIED", node,
                       "Check rendered contrast over intersecting layers across states.")
            else:
                line_height = styles.get("line_height", 0)
                roles = role_map.get(text_color, set())
                if "ink_faint" in roles:
                    threshold = min_contrast_faint
                elif isinstance(line_height, (int, float)) and line_height >= heading:
                    threshold = min_contrast_large
                else:
                    threshold = min_contrast_body
                ratio = contrast(text_color, background)
                if ratio + 0.01 < threshold:
                    findings.append(_finding(
                        "CONTRAST_FAIL", "blocker", node,
                        f"{ratio:.2f}:1 between {text_color} and {background}, "
                        f"needs {threshold:.2f}:1"))

        radius = styles.get("radius")
        radius_visible = bg_visible or border_visible
        if (compare_style and radius_visible and isinstance(radius, (int, float)) and radius > 0 and
                int(radius) not in radius_scale and int(radius) != 32767):
            advise("OFF_SCALE_RADIUS", node,
                   f"radius {int(radius)} is outside {sorted(radius_scale)}")

        if compare_style and check_spacing:
            for key in ("pad_left", "pad_right", "pad_top", "pad_bottom",
                        "pad_row", "pad_column"):
                value = styles.get(key)
                if isinstance(value, (int, float)) and value > 0 and int(value) not in space_scale:
                    advise("OFF_SCALE_SPACING", node,
                           f"{key}={int(value)} is outside {sorted(space_scale)}")
                    break

        clickable = flags.get("clickable") is True
        # A scroll viewport can extend to the edge. Check its content at
        # reachable positions and count only padding that can receive a hit.
        bounds = _coords(node)
        surface = (node_type == "lv_obj" and not text and
                   (flags.get("scrollable") or
                    (bounds.get("x") == bounds.get("y") == 0 and
                     bounds.get("w") == display["width"] and bounds.get("h") == display["height"])))
        if (safe and (safe["x"] or safe["y"]) and not surface and
                (clickable or (text and node_type in TEXT_TYPES)) and
                _reachable_size(node, ancestors, safe) != _reachable_size(node, ancestors, display)):
            advise("OUTSIDE_SAFE_AREA", node,
                   "Scrolling cannot bring the full visible text or hit area inside the content bounds.")
        matrix = node_type in {"lv_keyboard", "lv_buttonmatrix"}
        if clickable and min_touch > 0 and matrix:
            advise("CHECK_MATRIX_KEYS", node,
                   "Probe individual keys and shared edges. The tree only gives the whole matrix.")
        touch_target = (clickable and min_touch > 0 and not matrix
                        and not (node_type == "lv_obj" and flags.get("scrollable")))
        if touch_target:
            width, height = _reachable_size(node, ancestors, display)
        if touch_target and min(width, height) < min_touch:
            target_rect = _expanded_rect(node)
            # A toggle can share the whole row's action. A parent tap does
            # not extend the drag surface of a slider or roller.
            row = None
            if node_type in {"lv_switch", "lv_checkbox", "lv_image", "lv_label"}:
                for index, ancestor in enumerate(ancestors):
                    if ((ancestor.get("flags") or {}).get("clickable")
                            and _is_row_container(ancestor, min_touch)
                            and _contains(_expanded_rect(ancestor), target_rect)
                            and min(_reachable_size(ancestor, ancestors[:index], display)) >= min_touch):
                        row = ancestor
                        break
            if (not target_rect or node_type not in TOUCH_TYPES or
                    (row is not None and node_type in {"lv_image", "lv_label"})):
                advise("CHECK_HIT_AREA", node,
                       "Probe the effective hit area and verify which object owns the action.")
            elif row is not None:
                advise("CHECK_TOGGLE_ROW", node,
                       "Verify that tapping the surrounding row toggles this control exactly once.")
            else:
                message = f"{width}x{height} is below {min_touch}px minimum"
                if target_rect and (width, height) != (target_rect["w"], target_rect["h"]):
                    message += (f" after clipping the padded "
                                f"{int(target_rect['w'])}x{int(target_rect['h'])} target")
                key = (node_type, message)
                if key not in touch_groups:
                    group = _finding("TOUCH_TARGET_SMALL", "blocker", node, message)
                    group["count"] = 0
                    touch_groups[key] = group
                    findings.append(group)
                touch_groups[key]["count"] += 1

        child_ancestors = ancestors + (node,)
        for child in node.get("children") or []:
            if isinstance(child, dict):
                visit(child, background, first_paint, child_ancestors)
        if bg_visible and bg_color and not custom_paint:
            painted.append(_coords(node))

    for root_node in roots:
        visit(root_node, canvas)
    if len(image_ids) > max_icons:
        findings.append({
            "code": "TOO_MANY_ICONS",
            "severity": "major",
            "node": "tree",
            "message": f"{len(image_ids)} distinct image ids > {max_icons} budget",
        })
    if not mono_target and len(accents_used) > max_accents:
        advise("TOO_MANY_ACCENT_ROLES", roots[0],
               f"{len(accents_used)} accent colours exceed the reference count of {max_accents}")

    return {
        "profile_id": context["profile"]["id"],
        "target_id": context["target"]["id"],
        "style_axes": style_axes,
        "findings": findings,
        "advisories": list(advisories.values()),
        "summary": {
            "blockers": sum(item.get("count", 1) for item in findings if item["severity"] == "blocker"),
            "major": sum(1 for item in findings if item["severity"] == "major"),
            "minor": sum(1 for item in findings if item["severity"] == "minor"),
            "advisories": len(advisories),
        },
        "limitations": [
            "Inspect composition, text over images, finger occlusion and gesture paths in the rendered UI.",
            "Flat fill contrast uses line height at or above the resolved heading size as a large-text estimate.",
            "The tree omits custom drawing, some opacity and final panel colours.",
            "Hidden and off-screen subtrees are skipped. Padding, clips and scroll travel give an upper bound.",
            "Verify edge hits and overlapping targets with hit tests. Repeated target sizes share a count and sample.",
            "Icon budget counts known image semantic ids only; unknown images are reported separately.",
            "Icon/border contrast (min_contrast_ui) and asset byte provenance are outside tree checks.",
            "Use include_layers:true to capture overlays. Older trees without covers_screen include all layers in the audit.",
            "Raw sim.tree has no profile/target metadata; pass a wrapper to check mismatch.",
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tree", required=True)
    parser.add_argument("--context", required=True)
    parser.add_argument("--compare-style", action="store_true",
                        help="include palette, accent, radius and padding differences")
    parser.add_argument("--no-spacing", action="store_true",
                        help="skip computed padding values")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        tree = json.loads(Path(args.tree).read_text(encoding="utf-8"))
        context = json.loads(Path(args.context).read_text(encoding="utf-8"))
        result = audit_tree(tree, context, check_spacing=not args.no_spacing,
                            compare_style=args.compare_style)
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))
    if args.check and result["findings"]:
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
