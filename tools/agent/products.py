"""Resolved firmware compositions and their private incremental IDF workspaces."""

from __future__ import annotations

import hashlib
import os
import shutil
import subprocess
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class Product:
    name: str
    board: str
    target: str
    board_dir: Path
    board_symbol: str
    design_target: str
    apps: tuple[str, ...]
    fixture: bool = False


def catalog(root: Path) -> dict[str, Product]:
    query = subprocess.run(
        ["cmake", "-P", str(root / "tools/agent/products.cmake")], cwd=root,
        capture_output=True, text=True, timeout=30, check=False,
    )
    if query.returncode:
        raise ValueError(f"product resolution failed: {query.stderr.strip()}")
    items = {}
    for line in query.stdout.splitlines():
        if line.startswith("-- product|"):
            _, name, board, target, manifest, symbol, design, apps, fixture = line.split("|")
            items[name] = Product(name, board, target, Path(manifest).parent, symbol,
                                  design, tuple(apps.split(";")), fixture == "ON")
    if not items:
        raise ValueError("no product manifests found")
    return items


def workspace(root: Path, name: str) -> Path:
    return root / ".cache/agent/firmware" / name


def _project_input(path: Path) -> bool:
    if len(path.parts) == 1:
        return (path.name in {"CMakeLists.txt", "version.txt", "idf_component.yml"} or
                path.name.startswith(("sdkconfig.defaults", "dependencies.lock.", "Kconfig")) or
                path.match("sdkconfig.*.defaults") or path.suffix == ".csv")
    return (path.parts[0] in {"main", "layers", "cmake", "products", "contracts"} or
            path.parts[:2] in {("tools", "asset_pipeline"), ("tools", "camera_probe"),
                               ("libs", "mtfont")})


def checkout_files(root: Path, repos: list[Path]) -> Iterator[Path]:
    """Yield tracked and untracked files, including initialized layers."""
    for repo in repos:
        names = subprocess.check_output(
            ["git", "-C", str(repo), "ls-files", "-z", "--cached", "--others",
             "--exclude-standard"], timeout=30,
        )
        for name in names.split(b"\0"):
            if not name:
                continue
            source = repo / os.fsdecode(name)
            if source.is_file():
                yield source.relative_to(root)


def sync_project(root: Path, project: Path, repos: list[Path]) -> None:
    """Mirror live Git-visible files, including edits inside initialized layers."""
    files = {path for path in checkout_files(root, repos) if _project_input(path)}

    # The component manager owns managed_components inside each project.
    # Build output and SDKCONFIG live beside the mirror, outside this walk.
    project.mkdir(parents=True, exist_ok=True)
    directories = {parent for path in files for parent in path.parents}
    for directory, children, existing in os.walk(project):
        folder = Path(directory)
        if folder == project and "managed_components" in children:
            children.remove("managed_components")
        for name in children.copy():
            path = folder / name
            if path.relative_to(project) not in directories:
                children.remove(name)
                shutil.rmtree(path)
        for name in existing:
            path = folder / name
            if path.relative_to(project) not in files and not path.match("main/mmap_generate_*.h"):
                path.unlink()
    for relative in sorted(files):
        source = root / relative
        dest = project / relative
        if dest.is_file() and dest.read_bytes() == source.read_bytes():
            continue
        dest.parent.mkdir(parents=True, exist_ok=True)
        # A changed input may have an older mtime after switching branches.
        shutil.copy(source, dest)


def board_defaults(project: Path, product: Product) -> list[str]:
    """Select a non-default board on a shared chip in this workspace only."""
    target_defaults = project / f"sdkconfig.defaults.{product.target}"
    setting = f"{product.board_symbol}=y"
    if target_defaults.is_file() and setting in target_defaults.read_text().splitlines():
        return []
    overlay = project.parent / "board.defaults"
    if not overlay.is_file() or overlay.read_text() != setting + "\n":
        overlay.write_text(setting + "\n")
    return [str(overlay)]


def config_digest(project: Path, product: Product, defaults: list[str]) -> str:
    """Detect changes for which an existing generated SDKCONFIG wins over defaults."""
    digest = hashlib.sha256()
    digest.update(f"{product.target}/{product.board}/{product.board_symbol}".encode())
    inputs = [project / name for name in defaults]
    inputs.extend([project / f"sdkconfig.defaults.{product.target}",
                   project / "sdkconfig.mtfont.defaults",
                   project / f"dependencies.lock.{product.target}"])
    for directory in ("main", "layers"):
        inputs.extend(sorted((project / directory).rglob("Kconfig*")))
    for path in inputs:
        if path.is_file():
            digest.update(str(path.relative_to(project.parent)).encode())
            digest.update(path.read_bytes())
    return digest.hexdigest()
