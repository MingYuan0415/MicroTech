#!/usr/bin/env python3
"""Shared helpers for MicroTech code size analysis."""

from __future__ import annotations

import json
import re
from enum import Enum
from pathlib import Path


def load_project_description(build_dir: Path) -> dict:
    try:
        description = json.loads((build_dir / "project_description.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}
    return description if isinstance(description, dict) else {}


class Architecture(Enum):
    """Linker map architecture."""

    ARM = "arm"
    XTENSA = "xtensa"
    RISCV = "riscv"
    UNKNOWN = "unknown"


class SectionType(Enum):
    """Runtime accounting buckets used by the MicroTech target."""

    TEXT = ".text"
    IRAM_TEXT = ".iram_text"
    RTC_TEXT = ".rtc_text"
    RODATA = ".rodata"
    DATA = ".data"
    BSS = ".bss"
    PSRAM_BSS = ".psram_bss"
    PSRAM_DATA = ".psram_data"
    RESERVED = ".reserved_ram"
    OTHER = "other"


def format_size(size_bytes: int) -> str:
    """Format a byte count as B, KB, or MB."""
    if abs(size_bytes) < 1024:
        return f"{size_bytes} B"
    if abs(size_bytes) < 1024 * 1024:
        return f"{size_bytes / 1024:.2f} KB"
    return f"{size_bytes / (1024 * 1024):.2f} MB"


def format_delta(delta: int) -> str:
    """Format a signed byte count."""
    if delta == 0:
        return "+/-0"
    sign = "+" if delta > 0 else ""
    return f"{sign}{format_size(delta)}"


def format_percentage(value: int, total: int, decimals: int = 1) -> str:
    """Format a percentage."""
    if total == 0:
        return "0%"
    return f"{value / total * 100:.{decimals}f}%"


def detect_architecture(content: str) -> Architecture:
    """Detect the target architecture from linker map or ELF content."""
    output_format = re.search(r"^OUTPUT\(.*?\s+([^\s)]+)\)\s*$", content, re.MULTILINE)
    if output_format:
        for architecture in (Architecture.XTENSA, Architecture.RISCV, Architecture.ARM):
            if architecture.value in output_format[1].lower():
                return architecture
    for prefix, architecture in (("xt", Architecture.XTENSA), ("riscv", Architecture.RISCV),
                                 ("arm", Architecture.ARM)):
        if re.search(rf"^[ \t]*\.{prefix}\.", content, re.MULTILINE | re.IGNORECASE):
            return architecture
    return Architecture.UNKNOWN
