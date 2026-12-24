#!/usr/bin/env python3
"""Validate an interaction/motion plan against a resolved motion budget."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
from typing import Any

ALLOWED_MECHANISMS = {"none", "style_transition", "lv_anim", "spinner"}
ALLOWED_PROPERTIES = {"color", "opacity", "translate_x", "translate_y", "scale"}
FORBIDDEN_PROPERTIES = {
    "width", "height", "left", "top", "layout", "blur", "shadow",
    "background_position", "filter", "clip_path",
}
HIGH_FREQUENCY_TRIGGERS = {
    "back", "app_switch", "scroll", "key", "keyboard", "keypad",
    "list", "list_scroll", "list_navigation",
}


def _finding(code: str, severity: str, item: dict[str, Any], message: str) -> dict[str, Any]:
    return {
        "code": code,
        "severity": severity,
        "item": item.get("id", "unknown"),
        "message": message,
    }


def validate_plan(plan: dict[str, Any], context: dict[str, Any]) -> dict[str, Any]:
    if not isinstance(plan, dict):
        raise ValueError("expected a motion plan object with an items list")
    resolved = context["resolved"]
    findings: list[dict[str, Any]] = []
    advisories: list[dict[str, Any]] = []
    if plan.get("profile_id") and plan["profile_id"] != context["profile"]["id"]:
        findings.append({
            "code": "PROFILE_MISMATCH", "severity": "blocker", "item": "plan",
            "message": f"plan is {plan['profile_id']}, context is {context['profile']['id']}",
        })
    if plan.get("target_id") and plan["target_id"] != context["target"]["id"]:
        findings.append({
            "code": "TARGET_MISMATCH", "severity": "blocker", "item": "plan",
            "message": f"plan is {plan['target_id']}, context is {context['target']['id']}",
        })
    for plan_key, section, code in (
            ("profile_version", "profile", "PROFILE_VERSION_MISMATCH"),
            ("target_version", "target", "TARGET_VERSION_MISMATCH")):
        value = plan.get(plan_key)
        if value is None:
            continue
        if isinstance(value, bool) or not isinstance(value, int) or value < 1:
            findings.append({
                "code": f"INVALID_{plan_key.upper()}", "severity": "blocker",
                "item": "plan", "message": f"{plan_key} must be a positive integer",
            })
        elif value != context[section]["version"]:
            findings.append({
                "code": code, "severity": "blocker", "item": "plan",
                "message": f"plan {plan_key} {value} != context "
                           f"{context[section]['version']}",
            })

    level = resolved["motion_level"]
    max_ms = int(resolved["max_motion_ms"])
    max_objects = int(resolved["max_animated_objects"])
    items = plan.get("items")
    if not isinstance(items, list):
        findings.append({"code": "INVALID_PLAN", "severity": "blocker", "item": "plan",
                         "message": "items must be a list"})
        items = []

    if level == "none" and any(
            not isinstance(item, dict) or item.get("mechanism", "none") != "none"
            for item in items):
        findings.append({"code": "MOTION_NOT_ALLOWED", "severity": "blocker",
                         "item": "plan", "message": "target allows instant state changes only"})

    groups: dict[str, int] = {}
    shared_objects = 0
    for item in items:
        if not isinstance(item, dict):
            findings.append({"code": "INVALID_ITEM", "severity": "blocker",
                             "item": "unknown", "message": "item must be an object"})
            continue
        mechanism = item.get("mechanism", "none")
        if not isinstance(mechanism, str) or mechanism not in ALLOWED_MECHANISMS:
            findings.append(_finding("MECHANISM_NOT_ALLOWED", "blocker", item,
                                     f"mechanism {mechanism!r} is not allowed"))
        duration = item.get("duration_ms", 0)
        objects = item.get("objects", 0 if mechanism == "none" else 1)
        if (type(duration) not in (int, float) or duration < 0 or
                (isinstance(duration, float) and not math.isfinite(duration))):
            findings.append(_finding("INVALID_DURATION", "blocker", item, "duration_ms must be non-negative"))
        elif duration > max_ms:
            findings.append(_finding("DURATION_EXCEEDS_BUDGET", "blocker", item,
                                     f"{duration}ms > {max_ms}ms"))
        group = item.get("exclusive_phase")
        if group is not None and (not isinstance(group, str) or not group.strip()):
            findings.append(_finding("INVALID_PHASE", "blocker", item,
                                     "exclusive_phase must be a nonempty name"))
            group = None
        if type(objects) is not int or objects < 0 or (objects == 0 and mechanism != "none"):
            findings.append(_finding("INVALID_OBJECT_COUNT", "blocker", item,
                                     "use a positive object count for animation and zero for instant feedback"))
        else:
            if group is None:
                shared_objects += objects
            else:
                groups[group] = groups.get(group, 0) + objects
            if objects > max_objects:
                findings.append(_finding("TOO_MANY_OBJECTS", "blocker", item,
                                         f"{objects} objects > {max_objects}"))
        trigger = str(item.get("trigger", "")).lower()
        loop = item.get("loop", False)
        if not isinstance(loop, bool):
            findings.append(_finding("INVALID_LOOP", "blocker", item, "loop must be a boolean"))
        if mechanism == "none":
            if duration != 0:
                findings.append(_finding("INSTANT_DURATION_NONZERO", "blocker", item,
                                         "mechanism none requires duration_ms 0"))
            if objects != 0:
                findings.append(_finding("INSTANT_OBJECTS_NONZERO", "blocker", item,
                                         "mechanism none requires objects 0"))
        elif mechanism == "spinner":
            # Only the indeterminate loading widget has an operation-bound
            # lifetime. Its draw cost counts even without an entry transition.
            if trigger != "loading" or loop is not True or item.get("property") is not None:
                findings.append(_finding("INVALID_SPINNER", "blocker", item,
                                         "use a loading spinner with loop true and no property override"))
            else:
                advisories.append(_finding("VERIFY_SPINNER_LIFETIME", "review", item,
                                           "verify shutdown on completion, cancellation, failure and departure"))
        else:
            prop = item.get("property")
            if not isinstance(prop, str):
                findings.append(_finding("PROPERTY_UNKNOWN", "major", item, "specify an animated property"))
            elif prop in FORBIDDEN_PROPERTIES:
                findings.append(_finding("PROPERTY_NOT_ALLOWED", "blocker", item,
                                         f"property {prop!r} is not animation-safe"))
            elif prop not in ALLOWED_PROPERTIES:
                findings.append(_finding("PROPERTY_UNKNOWN", "major", item,
                                         f"property {prop!r} is not in the safe set"))
        if loop is True and mechanism != "spinner":
            findings.append(_finding("LOOP_NOT_ALLOWED", "blocker", item,
                                     "only the loading spinner models an operation-bound loop"))
        if trigger in HIGH_FREQUENCY_TRIGGERS and mechanism != "none":
            advisories.append(_finding("HIGH_FREQUENCY_ANIMATION", "review", item,
                                       f"repeat {trigger} during motion and compare latency with instant feedback"))

    peak_objects = shared_objects + max(groups.values(), default=0)
    if peak_objects > max_objects:
        findings.append({"code": "TOTAL_OBJECTS_EXCEEDS_BUDGET", "severity": "blocker",
                         "item": "plan",
                         "message": f"{peak_objects} simultaneous objects > {max_objects}"})
    return {
        "profile_id": context["profile"]["id"],
        "profile_version": context["profile"]["version"],
        "target_id": context["target"]["id"],
        "target_version": context["target"]["version"],
        "motion_level": level,
        "limits": {"max_motion_ms": max_ms,
                   "max_animated_objects": max_objects,
                   "total_objects": shared_objects + sum(groups.values()),
                   "peak_objects": peak_objects},
        "findings": findings,
        "advisories": advisories,
        "summary": {
            "blockers": sum(1 for item in findings if item["severity"] == "blocker"),
            "major": sum(1 for item in findings if item["severity"] == "major"),
            "advisories": len(advisories),
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--plan", required=True)
    parser.add_argument("--context", required=True)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args(argv)
    try:
        plan = json.loads(Path(args.plan).read_text(encoding="utf-8"))
        context = json.loads(Path(args.context).read_text(encoding="utf-8"))
        result = validate_plan(plan, context)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, indent=2))
    if args.check and result["findings"]:
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
