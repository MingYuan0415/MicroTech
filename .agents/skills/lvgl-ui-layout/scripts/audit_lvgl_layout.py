#!/usr/bin/env python3
"""Report suspicious LVGL layout patterns without modifying source files."""

from __future__ import annotations

import argparse
import re
import sys
from collections import Counter, defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable


SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".h", ".hh", ".hpp"}
EXCLUDED_PARTS = {
    ".git",
    ".idea",
    ".vscode",
    "build",
    "managed_components",
    "node_modules",
}

# Whitespace is normalized in _logical_statements. A header can declare the
# setter without positioning a single widget.
ABSOLUTE_POSITION_RE = re.compile(r"(?<!\bvoid )\blv_obj_set_(?:pos|x|y)\s*\(")
DOT_MODE_RE = re.compile(r"\bLV_LABEL_(?:LONG_)?(?:MODE_)?DOTS?\b")
DOT_SET_RE = re.compile(r"\blv_label_set_long_mode\s*\(")
DOT_ARG_RE = re.compile(r",\s*LV_LABEL_(?:LONG_)?(?:MODE_)?DOTS?\b")
MAX_WIDTH_BINDING_RE = re.compile(r"\blv_obj_set_style_max_width\s*\(")
WIDTH_CALL_RE = re.compile(
    r"\blv_obj_set_(?P<setter>width|size|flex_grow|grid_cell)\s*\("
)
LABEL_CREATE_RE = re.compile(
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*=\s*"
    r"lv_label_create\s*\("
)
BUTTON_CREATE_RE = re.compile(
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*=\s*"
    r"lv_(?:button|btn)_create\s*\("
)
OBJ_CREATE_RE = re.compile(
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*=\s*"
    r"lv_obj_create\s*\(\s*"
    r"(?P<parent>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*\)"
)
WIDGET_CREATE_RE = re.compile(
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*=\s*"
    r"lv_[A-Za-z0-9_]+_create(?:_obj)?\s*\("
)
LABEL_TEXT_RE = re.compile(
    r"\blv_label_set_text(?:_fmt|_static)?\s*\(\s*"
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*,"
)
INPUT_FLAGS_RE = re.compile(r"\blv_obj_(?P<op>add|remove|clear)_flag\s*\(")
CLICKABLE_SET_RE = re.compile(r"\b(?:lv_obj_set_clickable|app_ui_make_passive)\s*\(")
BUBBLE_SET_RE = re.compile(r"\blv_obj_set_event_bubble\s*\(")
EVENT_OWNER_RE = re.compile(
    r"\blv_obj_add_event_cb\s*\(\s*"
    r"(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*,"
    r"\s*[^,]+,\s*(?P<event>[^,]+),"
)
INPUT_EVENT_RE = re.compile(
    r"\bLV_EVENT_(?:ALL|PRESSED|PRESSING|PRESS_LOST|SHORT_CLICKED|"
    r"SINGLE_CLICKED|CLICKED|LONG_PRESSED|LONG_PRESSED_REPEAT|RELEASED|"
    r"GESTURE)\b"
)
FIXED_GEOMETRY_RE = re.compile(
    r"\blv_obj_set_(?:pos|x|y|width|height|size)\s*\([^;]*?"
    r"(?:,\s*-?\d+\s*){1,2}\)"
)
SYMBOL_HINT_RE = re.compile(
    r"(?:^|_)(?:symbol|icon|glyph|chevron)(?:_|\b)",
    re.IGNORECASE,
)
LOCAL_OBJ_DECL_RE = re.compile(
    r"\blv_obj_t\s*\*+\s*"
    r"(?P<var>[A-Za-z_]\w*)\s*="
)
TEXT_LITERAL_RE = re.compile(r'^\s*(?:u8|u|U|L)?"')

SETUP_PATTERNS = {
    "font": re.compile(r"\blv_obj_set_style_text_font\s*\("),
    "color": re.compile(r"\blv_obj_set_style_text_color\s*\("),
    "geometry": re.compile(
        r"\blv_obj_set_(?:width|height|size|flex_grow|grid_cell)\s*\("
    ),
    "long mode": re.compile(r"\blv_label_set_long_mode\s*\("),
}


@dataclass(frozen=True)
class Finding:
    path: Path
    line: int
    code: str
    message: str
    definite: bool = False


@dataclass(frozen=True)
class Statement:
    code: str
    raw: str
    line: int
    scope: tuple[int, ...]


@dataclass(frozen=True)
class ObjectBinding:
    binding_id: int
    kind: str
    scope: tuple[int, ...]
    var: str
    line: int


@dataclass
class InputTarget:
    binding: ObjectBinding
    parent: str | None = None
    clickable: bool | None = False
    bubbles: bool | None = False
    handles_input: bool = False


@dataclass
class LabelAudit:
    binding: ObjectBinding
    first_text: Statement | None = None
    setup_before: dict[str, list[Statement]] = field(
        default_factory=lambda: defaultdict(list)
    )
    setup_after: dict[str, list[Statement]] = field(
        default_factory=lambda: defaultdict(list)
    )


def _is_excluded(path: Path) -> bool:
    return any(part in EXCLUDED_PARTS for part in path.parts)


def _source_files(inputs: Iterable[Path]) -> list[Path]:
    files: set[Path] = set()
    for item in inputs:
        if item.is_file() and item.suffix.lower() in SOURCE_SUFFIXES:
            files.add(item)
        elif item.is_dir():
            for candidate in item.rglob("*"):
                if (candidate.is_file()
                        and candidate.suffix.lower() in SOURCE_SUFFIXES
                        and not _is_excluded(candidate)):
                    files.add(candidate)
    return sorted(files)


def _sanitize_c(source: str) -> str:
    """Remove comments and literal contents while preserving offsets/newlines."""
    output = list(source)
    state = "code"
    escaped = False
    index = 0

    while index < len(source):
        char = source[index]
        following = source[index + 1] if index + 1 < len(source) else ""

        if state == "code":
            if char == "/" and following == "/":
                output[index] = output[index + 1] = " "
                state = "line_comment"
                index += 2
                continue
            if char == "/" and following == "*":
                output[index] = output[index + 1] = " "
                state = "block_comment"
                index += 2
                continue
            if char == '"':
                output[index] = " "
                state = "string"
                escaped = False
            elif char == "'":
                output[index] = " "
                state = "char"
                escaped = False
        elif state == "line_comment":
            if char == "\n":
                state = "code"
            else:
                output[index] = " "
        elif state == "block_comment":
            if char == "*" and following == "/":
                output[index] = output[index + 1] = " "
                state = "code"
                index += 2
                continue
            if char != "\n":
                output[index] = " "
        else:
            if char != "\n":
                output[index] = " "
            if escaped:
                escaped = False
            elif char == "\\":
                escaped = True
            elif ((state == "string" and char == '"')
                  or (state == "char" and char == "'")):
                state = "code"

        index += 1

    return "".join(output)


def _strip_preprocessor(code: str) -> str:
    """Blank preprocessor directives and continuations while keeping lines."""
    output: list[str] = []
    continuation = False
    for line in code.splitlines(keepends=True):
        directive = continuation or line.lstrip().startswith("#")
        if directive:
            body = line.rstrip("\r\n")
            continuation = body.rstrip().endswith("\\")
            output.append("".join(
                char if char in "\r\n" else " " for char in line
            ))
        else:
            continuation = False
            output.append(line)
    return "".join(output)


def _logical_statements(source: str) -> list[Statement]:
    sanitized = _strip_preprocessor(_sanitize_c(source))
    statements: list[Statement] = []
    scope_stack: list[int] = []
    next_scope = 1
    start: int | None = None
    start_line = 1
    statement_scope: tuple[int, ...] = ()
    line = 1

    for index, char in enumerate(sanitized):
        if char == "{":
            scope_stack.append(next_scope)
            next_scope += 1
            start = None
        elif char == "}":
            start = None
            if scope_stack:
                scope_stack.pop()
        elif char == ";":
            if start is not None:
                code = sanitized[start:index + 1]
                raw = source[start:index + 1]
                statements.append(Statement(
                    code=re.sub(r"\s+", " ", code).strip(),
                    raw=raw,
                    line=start_line,
                    scope=statement_scope,
                ))
            start = None
        elif start is None and not char.isspace():
            start = index
            start_line = line
            statement_scope = tuple(scope_stack)

        if char == "\n":
            line += 1

    return statements


def _scope_chain(scope: tuple[int, ...]) -> Iterable[tuple[int, ...]]:
    for length in range(len(scope), -1, -1):
        yield scope[:length]


def _lookup_binding(
        bindings: dict[tuple[int, ...], dict[str, ObjectBinding]],
        scope: tuple[int, ...], var: str) -> ObjectBinding | None:
    if "->" in var or "." in var:
        root = scope[:1]
        return bindings.get(root, {}).get(var)
    for candidate_scope in _scope_chain(scope):
        binding = bindings.get(candidate_scope, {}).get(var)
        if binding is not None:
            return binding
    return None


def _binding_scope(
        bindings: dict[tuple[int, ...], dict[str, ObjectBinding]],
        statement: Statement, var: str) -> tuple[int, ...]:
    declaration = LOCAL_OBJ_DECL_RE.search(statement.code)
    if declaration and declaration.group("var") == var:
        return statement.scope
    if "->" in var or "." in var:
        return statement.scope[:1]
    existing = _lookup_binding(bindings, statement.scope, var)
    return existing.scope if existing is not None else statement.scope


def _call_var(statement: Statement,
              pattern: re.Pattern[str]) -> str | None:
    match = pattern.search(statement.code)
    if match is None:
        return None
    target = re.match(
        r"\s*(?P<var>[A-Za-z_]\w*(?:(?:->|\.)[A-Za-z_]\w*)*)\s*,",
        statement.code[match.end():],
    )
    return target.group("var") if target is not None else None


def _call_arguments(statement: Statement,
                    pattern: re.Pattern[str]) -> list[str]:
    match = pattern.search(statement.code)
    if match is None:
        return []
    depth = 1
    start = match.end()
    arguments: list[str] = []
    for index in range(start, len(statement.code)):
        char = statement.code[index]
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
            if depth == 0:
                arguments.append(statement.code[start:index].strip())
                return arguments
        elif char == "," and depth == 1:
            arguments.append(statement.code[start:index].strip())
            start = index + 1
    return []


def _positive_number(expression: str) -> bool:
    if not re.fullmatch(r"(?:\d+(?:\.\d*)?|\.\d+)[uUlLfF]*", expression):
        return False
    return float(re.sub(r"[uUlLfF]+$", "", expression)) > 0


def _widget_kind(statement: Statement) -> str:
    if LABEL_CREATE_RE.search(statement.code):
        return "label"
    if BUTTON_CREATE_RE.search(statement.code):
        return "button"
    if OBJ_CREATE_RE.search(statement.code):
        return "generic"
    return "widget"


def _font_findings(path: Path, audit: LabelAudit) -> list[Finding]:
    text = audit.first_text
    if text is None:
        return []

    findings: list[Finding] = []
    var = audit.binding.var
    late_parts = [
        name for name in SETUP_PATTERNS
        if audit.setup_after[name] and not audit.setup_before[name]
    ]
    fonts = audit.setup_before["font"] + audit.setup_after["font"]
    if not fonts:
        findings.append(Finding(
            path,
            text.line,
            "MISSING_EXPLICIT_FONT",
            f"{var} receives initial text without an explicit font binding",
        ))
    else:
        text_match = LABEL_TEXT_RE.search(text.code)
        raw_match = LABEL_TEXT_RE.search(text.raw)
        value_code = text.code[text_match.end():] if text_match else ""
        raw_value = text.raw[raw_match.end():] if raw_match else ""
        direct_symbol = "LV_SYMBOL_" in value_code
        indirect_symbol = SYMBOL_HINT_RE.search(value_code) is not None
        direct_text = TEXT_LITERAL_RE.search(raw_value) is not None
        font_code = " ".join(item.code for item in fonts)

        if direct_symbol and "LV_FONT_DEFAULT" not in font_code:
            findings.append(Finding(
                path,
                text.line,
                "SYMBOL_FONT",
                f"{var} renders LV_SYMBOL_* with a non-default font; "
                "verify the bound font covers the symbol glyphs",
            ))
        elif indirect_symbol:
            findings.append(Finding(
                path,
                text.line,
                "FONT_ROLE_REVIEW",
                f"{var} symbol-like text expression is indirect; "
                "verify the bound font covers the intended glyphs",
            ))
        elif direct_text and "LV_FONT_DEFAULT" in font_code:
            findings.append(Finding(
                path,
                text.line,
                "TEXT_FONT_ROLE",
                f"verify LV_FONT_DEFAULT covers the scripts displayed by {var}",
            ))
        elif (not direct_text and "LV_FONT_DEFAULT" in font_code):
            findings.append(Finding(
                path,
                text.line,
                "FONT_ROLE_REVIEW",
                f"{var} text expression is indirect; verify whether it requires "
                "APP_THEME_FONT_* or LV_FONT_DEFAULT",
            ))
        elif "APP_THEME_FONT_" not in font_code:
            findings.append(Finding(
                path,
                text.line,
                "FONT_ROLE_REVIEW",
                f"{var} font binding is custom or indirect; verify it is "
                "intentional for this text",
            ))

    if late_parts:
        findings.append(Finding(
            path,
            text.line,
            "TEXT_BEFORE_SETUP",
            f"{var} receives initial text before "
            f"{', '.join(late_parts)} setup",
        ))
    return findings


def _audit_text(path: Path, source: str,
                fixed_clusters: bool,
                absolute_positions: bool = False) -> list[Finding]:
    statements = _logical_statements(source)
    findings: list[Finding] = []
    bindings: dict[tuple[int, ...], dict[str, ObjectBinding]] = defaultdict(dict)
    label_audits: dict[int, LabelAudit] = {}
    input_targets: dict[int, InputTarget] = {}
    fixed_lines: dict[tuple[int, ...], list[int]] = defaultdict(list)
    bounded: dict[int, bool] = defaultdict(bool)
    dot_statements: dict[int, Statement] = {}
    next_binding_id = 1

    for statement in statements:
        if absolute_positions and ABSOLUTE_POSITION_RE.search(statement.code):
            findings.append(Finding(
                path,
                statement.line,
                "ABSOLUTE_POSITION",
                "review bounds, resizing, and hit-target sync for this "
                "directly positioned object",
            ))
        if DOT_MODE_RE.search(statement.code):
            findings.append(Finding(
                path,
                statement.line,
                "DOT_TRUNCATION",
                "Check whether the visible prefix identifies the choice "
                "and where the complete value can be read",
            ))
            dot_var = _call_var(statement, DOT_SET_RE)
            dot_binding = (
                _lookup_binding(bindings, statement.scope, dot_var)
                if dot_var is not None and DOT_ARG_RE.search(statement.code)
                else None
            )
            if dot_binding is not None and dot_binding.kind == "label":
                dot_statements.setdefault(dot_binding.binding_id, statement)
        width_call = WIDTH_CALL_RE.search(statement.code)
        if width_call is not None:
            args = _call_arguments(statement, WIDTH_CALL_RE)
            if args:
                width_binding = _lookup_binding(bindings, statement.scope,
                                                args[0])
                if (width_binding is not None
                        and width_binding.kind == "label"):
                    setter = width_call.group("setter")
                    if setter == "grid_cell":
                        bounded[width_binding.binding_id] = True
                    elif setter == "flex_grow":
                        if len(args) > 1 and _positive_number(args[1]):
                            bounded[width_binding.binding_id] = True
                    elif len(args) > 1:
                        width = args[1].strip()
                        if width != "LV_SIZE_CONTENT" and not re.fullmatch(
                                r"0+[uUlL]*", width):
                            bounded[width_binding.binding_id] = True

        max_width_var = _call_var(statement, MAX_WIDTH_BINDING_RE)
        if max_width_var is not None:
            args = _call_arguments(statement, MAX_WIDTH_BINDING_RE)
            max_width_binding = _lookup_binding(bindings, statement.scope,
                                                max_width_var)
            if (max_width_binding is not None
                    and max_width_binding.kind == "label"
                    and len(args) > 1
                    and args[1] not in {"LV_SIZE_CONTENT", "LV_COORD_MAX"}):
                bounded[max_width_binding.binding_id] = True
        if fixed_clusters and FIXED_GEOMETRY_RE.search(statement.code):
            fixed_lines[statement.scope[:1]].append(statement.line)

        widget_create = WIDGET_CREATE_RE.search(statement.code)
        if widget_create:
            var = widget_create.group("var")
            obj_create = OBJ_CREATE_RE.search(statement.code)
            parent_binding = None
            if obj_create:
                parent_binding = _lookup_binding(
                    bindings, statement.scope, obj_create.group("parent")
                )

            target_scope = _binding_scope(bindings, statement, var)
            binding = ObjectBinding(
                binding_id=next_binding_id,
                kind=_widget_kind(statement),
                scope=target_scope,
                var=var,
                line=statement.line,
            )
            next_binding_id += 1
            bindings[target_scope][var] = binding
            if binding.kind == "label":
                label_audits[binding.binding_id] = LabelAudit(binding)
                input_targets[binding.binding_id] = InputTarget(binding)
            if (binding.kind == "generic" and parent_binding is not None
                    and parent_binding.kind == "button"):
                input_targets[binding.binding_id] = InputTarget(
                    binding, parent_binding.var, clickable=True
                )

        for name, pattern in SETUP_PATTERNS.items():
            var = _call_var(statement, pattern)
            if var is None:
                continue
            binding = _lookup_binding(bindings, statement.scope, var)
            if binding is None or binding.kind != "label":
                continue
            audit = label_audits[binding.binding_id]
            destination = (
                audit.setup_before if audit.first_text is None
                else audit.setup_after
            )
            destination[name].append(statement)

        text_call = LABEL_TEXT_RE.search(statement.code)
        if text_call:
            binding = _lookup_binding(
                bindings, statement.scope, text_call.group("var")
            )
            if binding is not None and binding.kind == "label":
                audit = label_audits[binding.binding_id]
                if audit.first_text is None:
                    audit.first_text = statement

        # A passive assignment can be undone later. An event handler owns
        # input independently of changes to clickability or bubbling.
        for pattern in (INPUT_FLAGS_RE, CLICKABLE_SET_RE, BUBBLE_SET_RE):
            args = _call_arguments(statement, pattern)
            if len(args) != 2:
                continue
            binding = _lookup_binding(bindings, statement.scope, args[0])
            if binding is None:
                continue
            child = input_targets.get(binding.binding_id)
            if pattern is INPUT_FLAGS_RE:
                enabled = pattern.search(statement.code).group("op") == "add"
                click = bool(re.search(r"\bLV_OBJ_FLAG_CLICKABLE\b", args[1]))
                bubble = bool(re.search(r"\bLV_OBJ_FLAG_EVENT_BUBBLE\b", args[1]))
            else:
                click = pattern is CLICKABLE_SET_RE
                bubble = pattern is BUBBLE_SET_RE
                if args[1] in {"true", "1"}:
                    enabled = True
                elif args[1] in {"false", "0"}:
                    enabled = False
                else:
                    enabled = None
            if child:
                if click:
                    child.clickable = enabled
                if bubble:
                    child.bubbles = enabled

        event_owner = EVENT_OWNER_RE.search(statement.code)
        if (event_owner
                and INPUT_EVENT_RE.search(event_owner.group("event"))):
            binding = _lookup_binding(
                bindings, statement.scope, event_owner.group("var")
            )
            if binding is not None and binding.binding_id in input_targets:
                input_targets[binding.binding_id].handles_input = True

    for child in input_targets.values():
        if child.clickable is False or child.bubbles or child.handles_input:
            continue
        binding = child.binding
        if binding.kind == "label":
            findings.append(Finding(
                path, binding.line, "CLICKABLE_LABEL",
                f"verify input ownership for label {binding.var}",
            ))
        else:
            findings.append(Finding(
                path, binding.line, "BUTTON_CHILD_INPUT",
                f"check input ownership for {binding.var} inside button {child.parent}",
                definite=child.clickable is True and child.bubbles is False,
            ))
    for binding_id, statement in dot_statements.items():
        if not bounded.get(binding_id):
            findings.append(Finding(
                path,
                statement.line,
                "DOT_WITHOUT_WIDTH",
                "DOT long mode has no visible width constraint. Check the "
                "label width, track or flexible share.",
                definite=True,
            ))
    for audit in label_audits.values():
        findings.extend(_font_findings(path, audit))

    if fixed_clusters:
        for function_lines in fixed_lines.values():
            remaining = function_lines
            while remaining:
                start = remaining[0]
                cluster = [line for line in remaining if line <= start + 24]
                if len(cluster) >= 4:
                    findings.append(Finding(
                        path,
                        start,
                        "FIXED_GEOMETRY_CLUSTER",
                        f"{len(cluster)} fixed geometry calls within 25 lines; "
                        "verify each invariant",
                    ))
                remaining = [line for line in remaining if line > start + 24]

    return findings


def _audit_file(path: Path, fixed_clusters: bool,
                absolute_positions: bool = False) -> list[Finding]:
    source = path.read_text(encoding="utf-8")
    return _audit_text(path, source, fixed_clusters, absolute_positions)


def _parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Audit C/C++ sources for risky LVGL layout patterns."
    )
    parser.add_argument(
        "paths",
        nargs="*",
        type=Path,
        default=[Path.cwd()],
        help="files or directories to scan (default: current directory)",
    )
    parser.add_argument(
        "--fixed-clusters",
        action="store_true",
        help="also report dense clusters of literal fixed geometry",
    )
    parser.add_argument(
        "--absolute-positions",
        action="store_true",
        help="also check directly positioned objects for bounds, resizing, "
        "and hit-target sync",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="return exit status 1 when definite findings are present",
    )
    return parser.parse_args()


def main() -> int:
    args = _parse_args()
    missing = [path for path in args.paths if not path.exists()]
    if missing:
        for path in missing:
            print(f"error: path does not exist: {path}", file=sys.stderr)
        return 2

    files = _source_files(args.paths)
    if not files:
        print("error: no C/C++ source files found", file=sys.stderr)
        return 2

    findings: list[Finding] = []
    decode_failed = False
    for path in files:
        try:
            findings.extend(_audit_file(
                path, args.fixed_clusters, args.absolute_positions
            ))
        except UnicodeDecodeError as error:
            print(f"error: cannot decode {path}: {error}", file=sys.stderr)
            decode_failed = True

    findings.sort(key=lambda item: (str(item.path), item.line, item.code))
    for finding in findings:
        category = "finding" if finding.definite else "advisory"
        print(f"{finding.path}:{finding.line}: {finding.code}: {category}: {finding.message}")

    counts = Counter(finding.code for finding in findings)
    definite_count = sum(finding.definite for finding in findings)
    summary = ", ".join(f"{code}={count}" for code, count in sorted(counts.items()))
    print(
        f"Scanned {len(files)} source files: {definite_count} definite, "
        f"{len(findings) - definite_count} advisory"
        + (f" ({summary})" if summary else ".")
    )
    if decode_failed:
        return 2
    return 1 if args.strict and definite_count else 0


if __name__ == "__main__":
    raise SystemExit(main())
