#!/usr/bin/env python3
"""Build-context manifest for simulator and firmware artefacts.

The manifest is intentionally a build-directory artifact, not a second source
of project configuration. It records the binary hash that review/scenario
evidence actually exercised.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
SIM_BUILD_SCHEMA = 2


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _sha256_text(path: Path) -> str:
    if not path.is_file():
        return ""
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _git_state() -> tuple[str, bool]:
    try:
        head = subprocess.check_output(
            ["git", "-C", str(ROOT), "rev-parse", "--short", "HEAD"],
            text=True, stderr=subprocess.DEVNULL, timeout=5,
        ).strip()
        dirty = bool(subprocess.run(
            ["git", "-C", str(ROOT), "status", "--porcelain",
             "--untracked-files=all"],
            text=True, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            timeout=5, check=False,
        ).stdout.strip())
        return head, dirty
    except (OSError, subprocess.SubprocessError):
        return "unknown", False


def _field(text: str, name: str) -> str:
    match = re.search(r'^#define\s+%s\s+"([^"]*)"' % re.escape(name),
                      text, re.MULTILINE)
    return match.group(1) if match else ""


def _target(profile_text: str, config_target: str) -> str:
    platform = _field(profile_text, "MT_PRODUCT_DEVICE_PLATFORM")
    if platform:
        normalized = re.sub(r"[^a-z0-9]", "", platform.lower())
        if normalized.startswith("esp32"):
            return normalized
    return config_target


def _flash_inventory(build_dir: Path, target: str) -> dict[str, object]:
    images = []
    issues = []
    inventory = {"images": images, "issues": issues}
    try:
        manifest = json.loads((build_dir / "flasher_args.json").read_text())
        files = manifest.get("flash_files") if isinstance(manifest, dict) else None
        if not isinstance(files, dict) or not files:
            raise ValueError("missing flash_files")
    except (ValueError, OSError):
        issues.append("flasher_args.json: missing or unreadable flash_files")
        files = {}
    for offset, name in files.items():
        try:
            address = int(offset, 0)
            if address < 0 or not isinstance(name, str) or not name:
                raise ValueError
            path = (build_dir / name).resolve()
            relative = path.relative_to(build_dir).as_posix()
        except (ValueError, OSError, RuntimeError):
            issues.append(f"flasher_args.json: invalid image entry at {offset}")
            continue
        image = {"offset": address, "path": relative}
        images.append(image)
        try:
            size = path.stat().st_size
            image.update(size=size, sha256=_sha256(path))
        except OSError:
            issues.append(f"{relative}: missing or unreadable image")
    images.sort(key=lambda image: image["offset"])
    if target == "esp32p4":
        lock = ROOT / "dependencies.lock.esp32p4"
        version = None
        try:
            import yaml
            try:
                version = yaml.safe_load(lock.read_text())["dependencies"]["espressif/esp_hosted"]["version"]
            except yaml.YAMLError:
                pass
        except (ImportError, OSError, KeyError, TypeError, UnicodeError):
            pass
        if not isinstance(version, str) or not version:
            issues.append(f"{lock.name}: missing or unreadable espressif/esp_hosted version")
            version = None
        inventory["expected_esp_hosted_version"] = version
    inventory["complete"] = not issues
    return inventory


def _idf_version() -> str:
    idf_path = os.environ.get("IDF_PATH")
    if not idf_path:
        return ""
    for candidate in (Path(idf_path) / "version.txt",
                      Path(idf_path) / "VERSION"):
        if candidate.is_file():
            return candidate.read_text(encoding="utf-8",
                                       errors="replace").strip()
    try:
        output = subprocess.check_output(
            ["idf.py", "--version"], text=True,
            stderr=subprocess.STDOUT, timeout=10,
        )
        match = re.search(r"ESP-IDF\s+(\S+)", output)
        return match.group(1) if match else output.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def collect(build_dir: Path, artifact: Path, kind: str) -> dict[str, object]:
    build_dir = build_dir.resolve()
    artifact = artifact.resolve()
    if not artifact.is_file():
        raise FileNotFoundError(artifact)
    profile = build_dir / "mt_product_profile.h"
    if not profile.is_file():
        raise FileNotFoundError(profile)
    profile_text = profile.read_text(encoding="utf-8", errors="replace")
    product = _field(profile_text, "MT_PRODUCT_NAME")
    panel_text = _field(profile_text, "MT_PRODUCT_DEVICE_PANEL")
    panel_match = re.search(r"(\d+)\s*[xX]\s*(\d+)", panel_text)
    if not product or panel_match is None:
        raise ValueError(f"incomplete product profile: {profile}")
    config_path = build_dir / "config/sdkconfig.h"
    if kind == "sim" or (kind == "runtime" and (
            artifact.name == "microtech_sim" or not config_path.is_file())):
        config_path = build_dir / "gen_inc/sdkconfig.h"
    if not config_path.is_file():
        raise FileNotFoundError(config_path)
    config_target = _field(config_path.read_text(encoding="utf-8", errors="replace"),
                           "CONFIG_IDF_TARGET") or "unknown"
    context: dict[str, object] = {
        "schema": SIM_BUILD_SCHEMA if kind == "sim" else 1,
        "kind": kind,
        "generated_at": datetime.now().astimezone().isoformat(
            timespec="seconds"),
        "target": _target(profile_text, config_target),
        "config_target": config_target,
        "product": product,
        "design_target": _field(profile_text, "MT_PRODUCT_DESIGN_TARGET"),
        "panel": {
            "width": int(panel_match.group(1)) if panel_match else 0,
            "height": int(panel_match.group(2)) if panel_match else 0,
        },
        "build_dir": str(build_dir.relative_to(ROOT))
        if build_dir.is_relative_to(ROOT) else str(build_dir),
        "artifact": str(artifact.relative_to(ROOT))
        if artifact.is_relative_to(ROOT) else str(artifact),
        "artifact_sha256": _sha256(artifact),
        "artifact_size": artifact.stat().st_size,
        "config_sha256": _sha256_text(config_path),
    }
    if kind != "runtime":
        context["git_head"], context["git_dirty"] = _git_state()
        context["idf_version"] = _idf_version()
    if kind == "idf":
        context["flash_inventory"] = _flash_inventory(build_dir, config_target)
    return context


def is_sim_build_context(context: object) -> bool:
    return (isinstance(context, dict) and context.get("kind") == "sim" and
            context.get("schema") == SIM_BUILD_SCHEMA)


def copy_sim_context(build: Path, product: str, out: Path) -> None:
    artifact = build / "microtech_sim"
    source = build / "build-context.json"
    config = build / "gen_inc/sdkconfig.h"
    if not os.access(artifact, os.X_OK) or not (build / "sim_res_fs").is_dir():
        raise ValueError("simulator executable or resources missing")
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    if f"SIM_PRODUCT:STRING={product}" not in cache.splitlines():
        raise ValueError(f"simulator is not configured for {product}")
    context = json.loads(source.read_text(encoding="utf-8"))
    if not is_sim_build_context(context):
        raise ValueError("a current build-time simulator manifest is required")
    if (context.get("product") != product or
            not isinstance(context.get("artifact"), str) or
            (ROOT / context["artifact"]).resolve() != artifact.resolve() or
            context.get("artifact_sha256") != _sha256(artifact) or
            not config.is_file() or context.get("config_sha256") != _sha256(config)):
        raise ValueError("build-context does not match product, binary or config")
    if source.resolve() != out.resolve():
        shutil.copyfile(source, out)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", required=True)
    parser.add_argument("--artifact", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--kind", default="runtime")
    parser.add_argument("--reuse-product")
    args = parser.parse_args()
    try:
        if args.reuse_product:
            copy_sim_context(Path(args.build), args.reuse_product, Path(args.out))
            return 0
        context = collect(Path(args.build), Path(args.artifact), args.kind)
    except (OSError, ValueError) as error:
        hint = "; rebuild without --no-build" if args.reuse_product else ""
        print(f"build-context: {error}{hint}", file=sys.stderr)
        return 2
    out = Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(context, ensure_ascii=False, indent=1) + "\n",
                   encoding="utf-8")
    print(json.dumps(context, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
