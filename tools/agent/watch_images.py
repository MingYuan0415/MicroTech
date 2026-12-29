"""Keep verified ELF and decoder context independent of the live build."""

from __future__ import annotations

import hashlib
import json
import os
import re
import shutil
import tempfile
from pathlib import Path

_HEX64 = re.compile(r"^[0-9a-fA-F]{64}$")
_HEX = re.compile(r"^[0-9a-fA-F]+$")
ELF_NAME = "microtech.elf"
CONTEXT_NAME = "build-context.json"


def _digest(source: Path, copy_to=None) -> str:
    digest = hashlib.sha256()
    with source.open("rb") as stream:
        while chunk := stream.read(1024 * 1024):
            digest.update(chunk)
            if copy_to is not None:
                copy_to.write(chunk)
    return digest.hexdigest()


def _verify_archive(directory: Path) -> Path:
    # All directory names are full digests and both child names are fixed.
    if directory.is_symlink() or not directory.is_dir():
        raise ValueError(f"invalid archive directory: {directory}")
    elf_path = directory / ELF_NAME
    ctx_path = directory / CONTEXT_NAME
    for p in (elf_path, ctx_path):
        if p.is_symlink() or not p.is_file():
            raise ValueError(f"missing or linked archive file: {p}")
    expected_sha = directory.name.lower()
    if _digest(elf_path) != expected_sha:
        raise ValueError(f"ELF digest mismatch in {directory}")
    try:
        with open(ctx_path, "r", encoding="utf-8") as fh:
            data = json.load(fh)
    except (json.JSONDecodeError, UnicodeDecodeError) as exc:
        raise ValueError(f"invalid build context in {directory}") from exc
    if not isinstance(data, dict):
        raise ValueError(f"build context is not a JSON object in {directory}")
    if data.get("elf_sha256", expected_sha) != expected_sha:
        raise ValueError(f"build context and ELF disagree in {directory}")
    return directory


def archive(device: Path, elf: Path, sha256: str, context: dict) -> Path:
    if not isinstance(sha256, str) or not _HEX64.fullmatch(sha256):
        raise ValueError("sha256 must be 64 hex characters")
    expected = sha256.lower()
    if not isinstance(context, dict) or context.get("elf_sha256", expected) != expected:
        raise ValueError("expected a matching build context")
    device = Path(device)
    images = device / "images"
    if images.is_symlink():
        raise ValueError("refusing a linked image archive")
    device.mkdir(parents=True, exist_ok=True, mode=0o700)
    images.mkdir(mode=0o700, exist_ok=True)
    os.chmod(images, 0o700)
    dest = images / expected

    if dest.exists() or dest.is_symlink():
        return _verify_archive(dest)

    tmp = Path(tempfile.mkdtemp(prefix=f".tmp-{expected[:12]}-", dir=images))
    published = False
    try:
        tmp_elf = tmp / ELF_NAME
        with tmp_elf.open("xb") as dst:
            digest = _digest(elf, dst)
        os.chmod(tmp_elf, 0o600)
        if digest != expected:
            raise ValueError("ELF content does not match expected sha256")
        tmp_ctx = tmp / CONTEXT_NAME
        with open(tmp_ctx, "w", encoding="utf-8") as fh:
            json.dump(context, fh, sort_keys=True)
        os.chmod(tmp_ctx, 0o600)
        try:
            os.rename(tmp, dest)
            published = True
        except OSError:
            if dest.exists() and not dest.is_symlink():
                # Concurrent publisher won; only reuse if fully valid.
                return _verify_archive(dest)
            raise
        return dest
    finally:
        if not published and tmp.exists():
            shutil.rmtree(tmp, ignore_errors=True)


def resolve(device: Path, prefix: str) -> Path | None:
    if not isinstance(prefix, str) or not (8 <= len(prefix) <= 64) or not _HEX.fullmatch(prefix):
        raise ValueError("prefix must be 8..64 hex characters")
    images = Path(device) / "images"
    if not images.is_dir() or images.is_symlink():
        return None
    norm = prefix.lower()
    matches = []
    for entry in images.iterdir():
        if _HEX64.fullmatch(entry.name) and entry.name.lower().startswith(norm):
            if entry.is_dir() and not entry.is_symlink():
                matches.append(entry)
    if not matches:
        return None
    if len(matches) > 1:
        raise ValueError(f"ambiguous prefix: {prefix}")
    return _verify_archive(matches[0])
