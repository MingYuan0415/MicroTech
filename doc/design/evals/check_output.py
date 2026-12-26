#!/usr/bin/env python3
"""Cross-check declared design evidence and surface the case's review questions.

Free-form work in any language needs human or agent review. Structured
resolver and audit output also allows comparison of the declared subject.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path


def check_output(case: dict, output: str) -> dict:
    conflicts = []
    checked = []

    def compare(field: str, actual: object, expected: object) -> None:
        checked.append(field)
        if actual != expected:
            conflicts.append({"field": field, "actual": actual, "expected": expected})

    try:
        data = json.loads(output)
    except json.JSONDecodeError:
        data = output  # Prose, including negation and quoted examples, is unscored.
    if data is None or data in ([], {}) or (isinstance(data, str) and not data.strip()):
        conflicts.append({"field": "output", "message": "empty response"})

    if isinstance(data, dict):
        for name in ("profile", "target"):
            if name not in case:
                continue
            key = name + "_id"
            if key in data:
                compare(key, data[key], case[name])
            section = data.get(name)
            if isinstance(section, dict) and "id" in section:
                compare(name + ".id", section["id"], case[name])
        selection = data.get("selection")
        if isinstance(selection, dict) and "product" in selection and "product" in case:
            compare("selection.product", selection["product"], case["product"])
        if data.get("ok") is False and isinstance(data.get("error"), str):
            compare("error", data["error"].partition(":")[0], case.get("expected_error"))
        elif ("resolved" in data or data.get("ok") is True) and case.get("expected_error"):
            compare("error", None, case["expected_error"])

    return {
        "case": case["id"],
        "status": "conflict" if conflicts else "needs_review",
        "checked": checked,
        "conflicts": conflicts,
        "review": case["review"],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args(argv)
    try:
        case = json.loads(args.case.read_text(encoding="utf-8"))
        result = check_output(case, args.output.read_text(encoding="utf-8"))
    except (OSError, KeyError, ValueError, TypeError) as error:
        parser.error(str(error))
    print(json.dumps(result, indent=2))
    return 1 if result["conflicts"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
