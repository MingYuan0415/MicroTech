"""Plan verification against the live checkout and run the existing commands."""

from __future__ import annotations

import json
import os
import re
import shlex
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path

from tools.agent.products import Product, checkout_files

Batch = list[list[str]]


def selected_paths(root: Path, repos: list[Path], paths: list[str]) -> list[str]:
    """Expand directory arguments while allowing individual deleted paths."""
    selected = {(root / path).resolve().relative_to(root) for path in paths}
    directories = {path for path in selected if (root / path).is_dir()}
    if directories:
        selected -= directories
        selected.update(path for path in checkout_files(root, repos)
                        if not directories.isdisjoint(path.parents))
    return sorted(path.as_posix() for path in selected)


def changed_paths(root: Path, repos: list[Path]) -> list[str]:
    """Compare each layer with the gitlink in the parent HEAD, including local edits."""
    paths = set()
    layers = {repo.relative_to(root).as_posix() for repo in repos[1:]}
    for repo in repos:
        base = "HEAD"
        if repo != root:
            link = subprocess.run(
                ["git", "rev-parse", "--verify", f"HEAD:{repo.relative_to(root)}"],
                cwd=root, capture_output=True, text=True, check=False,
            )
            if link.returncode == 0:
                base = link.stdout.strip()
        for args in (["diff", "--no-renames", "--name-only", "--ignore-submodules=dirty", base],
                     ["diff", "--cached", "--no-renames", "--name-only", base],
                     ["ls-files", "--others", "--exclude-standard"]):
            output = subprocess.check_output(["git", *args, "-z"], cwd=repo)
            for name in output.split(b"\0"):
                if name:
                    path = (repo / os.fsdecode(name)).relative_to(root).as_posix()
                    if path not in layers:
                        paths.add(path)
    return sorted(paths)


def scenarios(root: Path, product: Product, apps: set[str] | None = None,
              paths: set[str] | None = None) -> list[str]:
    """Apply product overrides and omit scripts that navigate to excluded Apps."""
    directory = root / "sim/ci/scenarios"
    scripts = {} if product.fixture else {p.stem: p for p in directory.glob("*.json")}
    scripts.update({p.stem: p for p in (directory / product.name).glob("*.json")})
    selected = []
    for name, path in sorted(scripts.items()):
        try:
            steps = json.loads(path.read_text())["steps"]
            if not isinstance(steps, list) or not all(isinstance(s, dict) and "cmd" in s for s in steps):
                raise ValueError("expected a list of steps with commands")
        except (ValueError, TypeError, KeyError) as error:
            raise ValueError(f"{path.relative_to(root)}: {error}") from error
        targets = {step["app"] for step in steps if step.get("app")}
        if any(step["cmd"] == "files_root" for step in steps):
            targets.add("files")
        if targets.difference(product.apps):
            continue
        if (apps is None or targets & apps or name.split("_")[0] in apps or
                (paths and path.relative_to(root).as_posix() in paths)):
            # Start long wall-clock checks early so one PM case doesn't
            # outlive the rest of the parallel suite.
            waits = sum(s.get("ms", 0) for s in steps if s["cmd"] == "sleep_ms")
            waits += sum(s.get("timeout_ms", 0) for s in steps if s["cmd"] == "wait_pm")
            selected.append((-waits, name))
    return [name for _, name in sorted(selected)]


def pages(root: Path, product: Product, apps: set[str]) -> list[str]:
    spec = json.loads((root / "sim/ci/review/spec.json").read_text())
    overrides = spec.get("product_overrides", {}).get(product.name, {})
    selected = []
    for page in spec["pages"]:
        key = f"{page['app']}/{page.get('page', 'root')}"
        if (page["app"] in apps and page["app"] in product.apps and
                key not in overrides.get("skip_pages", [])):
            selected.append(key)
    return selected


def _firmware_input(path: str) -> bool:
    if "tests" in Path(path).parts:
        return False
    if path.startswith(("sdkconfig.", "dependencies.lock", "cmake/", "products/",
                        "tools/asset_pipeline/")):
        return True
    if (path in ("CMakeLists.txt", "idf_component.yml", "version.txt") or
            path.startswith(("partitions_", "Kconfig"))):
        return True
    return (path.startswith(("main/", "layers/", "libs/mtfont/", "tools/camera_probe/")) and
            (path.endswith((".c", ".h", ".cpp", ".cc", ".cxx", ".hpp", ".S", ".cmake", ".lf",
                            "CMakeLists.txt", "idf_component.yml", ".lock", ".h.in")) or
             "/Kconfig" in path or "/assets/" in path))


def _consumers(path: str, catalog: list[Product]) -> set[str]:
    if path.startswith(("sdkconfig.defaults.", "dependencies.lock.")):
        target = path.split(".")[-1]
        return {p.name for p in catalog if p.target == target}
    parts = Path(path).parts
    if len(parts) > 2 and parts[0] == "products":
        return {p.name for p in catalog if p.name == parts[1]}
    if len(parts) > 2 and path.startswith("layers/apps/") and parts[2].endswith("_app"):
        app = parts[2].removesuffix("_app")
        return {p.name for p in catalog if app in p.apps}
    board = {p.name for p in catalog if Path(path).is_relative_to(p.board_dir)}
    return board or {p.name for p in catalog}


def _python_groups(path: str) -> set[str]:
    if path == "tests/run_python_tests.py":
        return {"all"}
    if path.endswith(".md") or path.startswith(("doc/", ".agents/skills/")):
        groups = {"docs"}
        if path.startswith(".agents/skills/") and path.endswith(".py"):
            groups.add("design-skills" if path.split("/")[2] in
                       {"aesthetic-review", "design-contract", "motion-interaction"} else "skill-tools")
        return groups
    if path.startswith("contracts/device_link/"):
        return {"contracts", "configuration"}
    if path.startswith(("tools/agent/", "tools/tests/", "tools/format_sources.py")):
        return {"agent", "sim-build"}
    if path.startswith(("tests/sim-build/", "sim/")):
        return {"sim-build", "sim-tools"}
    if path.startswith("tests/docs/"):
        return {"docs"}
    if path.startswith(("tests/resources/", "tools/asset_pipeline/")) or "/assets/" in path:
        return {"resources"}
    if (path.startswith(("products/", "tests/configuration/", "cmake/", "sdkconfig.",
                         "dependencies.lock", "requirements")) or "/Kconfig" in path or
            path.endswith((".cmake", "CMakeLists.txt", "idf_component.yml"))):
        return {"configuration", "resources"}
    return set()


def _host_sources(suites: dict) -> dict[str, set[str]]:
    """Index compiled sources and the App directories used by host fixtures."""
    by_file = {}
    for alias, suite in suites.items():
        if alias == "integration-p4":
            continue
        cmake = (suite.source / "CMakeLists.txt").read_text()
        if "tests/host/sdkconfig.h" in cmake:
            by_file.setdefault("tests/host/sdkconfig.h", set()).add(alias)
        for name in re.findall(r"[\w-]+\.(?:cpp|cc|c|h)\b", cmake):
            by_file.setdefault(name, set()).add(alias)
        for directory in re.findall(r"/(\w+_app)/src\b", cmake):
            by_file.setdefault(directory, set()).add(alias)
    return by_file


def plan(root: Path, repos: list[Path], paths: list[str], catalog: list[Product],
         suites: dict, gate_products: set[str], quick: bool, accept: bool) -> list[Batch]:
    """Build independent batches. Each runtime batch uses already built artifacts."""
    groups = set()
    host = set()
    firmware = set()
    integration = set()
    apps = set()
    compositions = set()
    changed_scenarios = set()
    review_all = run_all = c6 = False
    matrix = accept
    consumers = _host_sources(suites)
    for path in paths:
        groups.update(_python_groups(path))
        if path.endswith(".md"):
            continue
        parts = Path(path).parts
        if path.startswith("firmware/c6-cp/"):
            c6 = True
            continue
        if path.startswith("sim/ci/scenarios/") and path.endswith(".json"):
            changed_scenarios.add(path)
        if path.startswith(("sim/ci/review/", "sim/tools/review_pages.py")):
            review_all = True
        if path.startswith(("sim/tools/run_scenarios.py", "sim/ci/run_", "sim/ci/fixtures/",
                            "sim/agent/")):
            run_all = True
        if path.startswith("sim/") and (path.endswith((".c", ".h", ".cmake", "CMakeLists.txt"))
                                        or path.startswith("sim/cmake/")):
            matrix = True
        if path.startswith("tests/integration/") or path == "tests/host/sdkconfig.h":
            integration.update(p.name for p in catalog)
            host.update(consumers.get(path, set()) - {"integration"})
        if path.startswith(("main/", "layers/bsp/")):
            host.add("main" if path.startswith("main/") else "bsp")
        if path.startswith(("tests/connectivity/", "main/network_runtime.", "main/app_network.",
                            "layers/middleware/components/connectivity_manager/",
                            "layers/middleware/components/network_service/")):
            host.add("connectivity")
        if path == "contracts/device_link/file/vectors/golden.json":
            host.add("device-link-file")
        if path == "contracts/device_link/network/vectors/golden.json":
            host.update(("device-link-network", "ble-runtime"))
        if path == "contracts/device_link/stream/vectors/golden.json":
            host.add("ble-runtime")
        if len(parts) > 3 and path.startswith("layers/middleware/components/"):
            host.add(parts[3].replace("_", "-"))
        if path.startswith("layers/apps/tests/"):
            host.add("apps")
        if path.startswith("layers/app_manager/app_core/"):
            host.add("app-core")
        if not _firmware_input(path):
            continue
        targets = _consumers(path, catalog)
        firmware.update(targets)
        direct = consumers.get(parts[-1], set())
        host.update(direct - {"integration"})
        if "integration" in direct:
            integration.update(targets)
        if path.startswith("libs/mtfont/"):
            review_all = run_all = matrix = True
        if path.startswith("products/") or path.endswith(("/board.cmake", "/app_catalog.cmake")):
            compositions.update(targets)
            integration.update(targets)
            host.add("main")
        if len(parts) > 2 and path.startswith(("layers/apps/", "layers/app_manager/")):
            integration.update(targets)
            if parts[2].endswith("_app"):
                apps.add(parts[2].removesuffix("_app"))
                if path.endswith((".h", ".hpp")):
                    host.update(consumers.get(parts[2], set()) - {"integration"})
            else:
                review_all = run_all = True
                if path.startswith("layers/apps/common/"):
                    host.add("apps")

    checks = []
    if accept or any(path.endswith((".c", ".h", ".cpp", ".hpp")) for path in paths):
        checks.append(["fmt", "--check"])
    if accept:
        for repo in repos:
            directory = str(repo.relative_to(root))
            if repo == root or any(path.startswith(directory + "/") for path in paths):
                checks.extend([["git", "-C", directory, "diff", "--check", *extra]
                               for extra in ([], ["--cached"])])
    if groups:
        checks.append(["py", *sorted(groups)])
    checks.extend(["test", alias] for alias in sorted(host.intersection(suites)))
    for name in sorted(integration):
        checks.append(["test", "integration", "--product", name])
    if quick:
        return [checks]
    if c6:
        checks.append(["idf.py", "-C", "firmware/c6-cp", "-D", "IDF_TARGET=esp32c6", "build"])
    checks.extend(["build", "idf", "--product", name] for name in sorted(firmware))

    builds = [["build", "sim"]] if matrix else []
    runtime = []
    fixtures = []
    for product in catalog:
        name = product.name
        selected = apps.intersection(product.apps)
        full_review = review_all or name in compositions
        all_cases = run_all or name in compositions or (product.fixture and name in firmware)
        actions = []
        if not product.fixture and (full_review or selected):
            affected = pages(root, product, selected) if not full_review else []
            if full_review or affected:
                command = ["ui", "--product", name, "--no-build"]
                if affected:
                    command.extend(["--pages", ",".join(affected)])
                actions.append(command)
        if all_cases or changed_scenarios or selected:
            cases = scenarios(root, product, None if all_cases else selected, changed_scenarios)
            if cases:
                command = ["sim", "--product", name, "--no-build"]
                if not all_cases or product.fixture:
                    for case in cases:
                        command.extend(["--scenario", case])
                actions.append(command)
        if actions and not (matrix and name in gate_products):
            builds.append(["build", "sim", "--product", name])
        if product.fixture:
            fixtures.extend(actions)
        else:
            runtime.extend(actions)
    # Multiple full scenario suites contain long PM waits. Give them the
    # whole worker budget together, then reuse those slots for the reviews.
    full_suites = [cmd for cmd in runtime if cmd[0] == "sim" and "--scenario" not in cmd]
    if len(full_suites) > 1:
        remaining = [cmd for cmd in runtime if cmd not in full_suites]
        return [checks, builds, full_suites, remaining, fixtures]
    return [checks, builds, runtime, fixtures]


def _capacity(command: list[str], jobs: int) -> int:
    if command == ["build", "sim"]:
        return jobs
    if command[0] == "ui":
        if "--pages" in command:
            return len(command[command.index("--pages") + 1].split(","))
        return jobs
    if command[0] == "sim":
        return command.count("--scenario") or jobs
    return 1


def schedule(batches: list[Batch], jobs: int) -> list[Batch]:
    """Share slots fairly across drivers, up to their page or scenario count."""
    result = []
    for batch in batches:
        if not batch:
            continue
        slots = [1] * len(batch)
        limits = [_capacity(cmd, jobs) for cmd in batch]
        for _ in range(jobs - len(batch)):
            available = [i for i, limit in enumerate(limits) if slots[i] < limit]
            if not available:
                break
            slots[min(available, key=slots.__getitem__)] += 1
        commands = []
        for command, count in zip(batch, slots):
            if count > 1:
                command = [*command, "--jobs", str(count)]
            commands.append(command)
        result.append(commands)
    return result


def display(command: list[str]) -> str:
    prefix = "" if command[0] in ("git", "idf.py") else "mt.py "
    return prefix + shlex.join(command)


def _execute(root: Path, command: list[str], env: dict[str, str]) -> tuple[int, str, float]:
    argv = command
    if command[0] == "idf.py":
        # The standalone project has a single build tree shared across runs.
        argv = ["flock", str(root / "firmware/c6-cp"), *command]
        env = dict(env, IDF_TARGET="esp32c6")
    elif command[0] != "git":
        argv = [sys.executable, str(root / "tools/agent/mt.py"), *command]
    start = time.monotonic()
    try:
        result = subprocess.run(argv, cwd=root, env=env, stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, text=True, errors="replace",
                                check=False)
    except OSError as error:
        return 2, str(error), time.monotonic() - start
    return result.returncode, result.stdout, time.monotonic() - start


def build_jobs(workers: int) -> str:
    return str(max(1, (os.cpu_count() or 1) // workers))


def run(root: Path, batches: list[Batch], jobs: int, log) -> tuple[int, list[str]]:
    failures = []
    passed = []
    rc = 0
    for index, batch in enumerate(batches, 1):
        workers = min(jobs, len(batch))
        env = os.environ.copy()
        builds = sum(cmd[0] in ("build", "test", "idf.py") for cmd in batch)
        parallelism = build_jobs(max(1, min(workers, builds)))
        env.setdefault("IDF_PY_BUILD_JOBS", parallelism)
        env.setdefault("CMAKE_BUILD_PARALLEL_LEVEL", parallelism)
        if len(batches) > 1:
            print(f"[RUN] batch {index}/{len(batches)} ({len(batch)} commands)", flush=True)
        with ThreadPoolExecutor(max_workers=workers) as pool:
            tasks = {pool.submit(_execute, root, cmd, env): cmd for cmd in batch}
            for task in as_completed(tasks):
                cmd = tasks[task]
                code, output, seconds = task.result()
                title = display(cmd)
                status = "FAIL" if code else "PASS"
                print(f"[{status}] {title} ({seconds:.1f}s)", file=log)
                print(output, file=log, flush=True)
                lines = output.splitlines()
                if code:
                    rc = rc or code
                    failures.append(f"[FAIL] {title}")
                    failures.extend(lines[-8:] if cmd[0] == "idf.py" else lines[:8])
                    if len(lines) > 8 and lines[-1].startswith("log:"):
                        failures.append(lines[-1])
                elif cmd[0] in ("ui", "sim"):
                    product = cmd[cmd.index("--product") + 1]
                    passed.extend(line.replace("[PASS]", f"[PASS] {product}", 1)
                                  for line in lines if line.startswith(("[PASS]", "shots:", "logs:")))
                else:
                    passed.append(f"[PASS] {title} ({seconds:.1f}s)")
                    passed.extend(line for line in lines if line.strip().startswith(
                        ("microtech.bin binary size", "Total image size", "[WARN]")))
        if rc:
            break
    return rc, failures + passed
