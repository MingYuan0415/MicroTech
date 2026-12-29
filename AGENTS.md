# Repository Guide

## Map

- `main/`: firmware entry, runtime, storage/network assembly. Resources declared by `layers/apps/resource_manifest.cmake` (which aggregates each app's `resource_manifest.cmake`) and `layers/app_manager/app_theme/resource_manifest.cmake` are staged from their `assets/` directories and packaged into the `res` partition.
- `layers/`: `bsp`, `middleware`, `app_manager`, `apps` — four independent Git submodules. `bsp` owns board backends, `middleware` owns services, `app_manager` owns app lifecycle/theme/display power, and `apps` owns the built-in LVGL applications; each layer's `README.md` documents its components.
- `products/`: board/product/design-target composition manifests, see [`products/README.md`](products/README.md). Product selection uses `MT_PRODUCT` (empty selects the board's default product); board selection uses `MT_BOARD` (empty selects the target's only registered board).
- `sim/`: standalone host LVGL simulator, see [`sim/README.md`](sim/README.md). Bind loopback only; interactive sessions default to port 5002 and isolated reviews allocate a free port.
- `doc/`: build/verification, agent workflow, code style, documentation standard, configuration governance, design, colour, and audio-session guides; select by task below.
- `tests/`: cross-layer host tests under `connectivity/` and `integration/`, plus repository guard tests under `tests/docs/`, `tests/configuration/`, `tests/resources/`, and `tests/sim-build/`. `managed_components/` is read-only.
- `tools/agent/`: agent-facing command wrapper, see [`doc/agent-workflow.md`](doc/agent-workflow.md).

## Start Here

Load only the document that matches the task; do not preload unrelated topic documents.

| Task | Read |
| --- | --- |
| Set up, flash, or select a board/product | [`README.md`](README.md), [`products/README.md`](products/README.md) |
| Build, test, verify, or triage a device fault | [`doc/verification.md`](doc/verification.md) |
| Run agent commands (`mt.py`) or inspect logs | [`doc/agent-workflow.md`](doc/agent-workflow.md) |
| Write or review C/C++ | [`doc/code-style.md`](doc/code-style.md) |
| Write or review documentation, a skill, or a module README | [`doc/documentation-standard.md`](doc/documentation-standard.md) |
| Change Kconfig, runtime policy, dependency pins, or board/product contracts | [`doc/configuration-governance.md`](doc/configuration-governance.md) |
| Work on a layer or component | the owning `layers/<layer>/README.md` and only the affected components' READMEs |
| Work on the simulator, Agent Bridge, or page review | [`sim/README.md`](sim/README.md) |
| Choose or change design profiles, targets, or visual language | [`doc/design/README.md`](doc/design/README.md), [`doc/color-language.md`](doc/color-language.md) |
| Change audio session or recording ownership | [`doc/audio-session-lease.md`](doc/audio-session-lease.md) |

## Default Working Mode

- Analysis tasks are read-only. For implementation, proceed within the authorized scope, following any explicit plan and approval requirements. If blocked, continue independent work and report the blocker.
- Report unrelated findings without fixing them. Base conclusions on code, tests, or documentation.
- Select verification by impact and task intent using [`doc/verification.md`](doc/verification.md). `python3 tools/agent/mt.py verify --plan` previews the affected products and checks across repositories. `verify --quick` runs host checks and `verify --accept --jobs 8` includes the acceptance gates.
- A change that affects the firmware build must pass the firmware build gate in [`doc/verification.md`](doc/verification.md) for each affected target/product. A build already passed on the unchanged working tree satisfies the commit gate; do not rebuild it at commit time.
- **Do not add process gates**: never add CMake `FATAL_ERROR`, mandatory Kconfig switches, CI gates, or new "do not" rules to solve a problem. Keep the LVGL profile gate in the root `CMakeLists.txt` and the `sdkconfig.defaults` baseline as they are — neither weakened nor strengthened. The firmware and simulator build gates in [`doc/verification.md`](doc/verification.md) are the only exceptions because they enforce the required build contracts.
- When the user requests a flash or assigns a board for development or debugging, capture logs, probe, reboot, flash and verify that board as needed for the current task. This authorization covers reflashing and retries without per-step approval.
- For ESP-Mosaico debugging on Linux or WSL, [start a serial watch](doc/agent-workflow.md#esp-mosaico-serial-watch) after identifying the port. Keep it running across commands, check `device events` before resets or writes, and stop the watch when the task ends.
- An explicit request is required to erase flash as a standalone operation or clear user data.

## Coding Style

Follow [`doc/code-style.md`](doc/code-style.md) for C/C++ changes; `python3 tools/agent/mt.py fmt <paths>` formats only the named files.

## Documentation Style

Reference documentation states current implementation facts that a reader can check from a fresh checkout. Document behavior, constraints and reproducible checks, not work diaries, session reports or local measurements. Keep generated evidence local and report verification results and limitations in the conversation. A document covers only the module it owns.

Language: agent-facing documents (`AGENTS.md`, `.agents/skills/`, `doc/`) and tool documents under `tests/` are English only. Every module `README.md` ships with a Simplified Chinese `README_ZH.md` twin, and both carry a language switcher on line 1: `**English** | [简体中文](README_ZH.md)` in the English file and `[English](README.md) | **简体中文**` in the Chinese one. A `README.md` edit and its `README_ZH.md` counterpart change in the same commit. Quoted product strings that appear on screen stay in their shipped language.

The full standard — document tiers, routing, templates, the skill package contract, review evidence and machine checks — is [`doc/documentation-standard.md`](doc/documentation-standard.md).

## Commits

Header `<type>(<scope>): <subject>`, body describes the change and its verifiable effect, trailer `Refs:` or `BREAKING CHANGE:`. The diff and tracked sources should explain the message without the conversation, a local path, a test run or a particular device. Pair gitlink updates with the related parent integration changes, such as a consumer or regression test; pointer-only bumps are forbidden. A PR lists changes, test coverage and resource impact. See the commit/acceptance tier in [`doc/verification.md`](doc/verification.md).

## Skills

Load only the skills in `.agents/skills/` that apply to the task. A handoff identifies who owns a concern; it does not automatically require loading another skill. Within safety and permission boundaries, the user's explicit task instructions take precedence over general skill guidance.

| Scenario | Skill |
| --- | --- |
| App registration, App/Page lifecycle, navigation, routes, arguments, subscriptions, workers, optional entry points | `app-development` |
| LVGL layout, text wrapping, clipping, touch/scroll propagation | `lvgl-ui-layout` |
| Simulator evidence for visible states, layout and interaction regressions | `ui-review` |
| Product display and input capabilities, design profiles, style variants | `design-contract` |
| New pages, restyling, composition, typography and visual refinement | `visual-design` |
| Aesthetic critique and comparison of rendered alternatives | `aesthetic-review` |
| Press feedback, transitions, gestures and embedded motion budgets | `motion-interaction` |
| Task flow, action density, precision, navigation and recovery | `ux-heuristics` |
| Board pins, buses, hardware constraints | `esp32` |
| Real-device debugging, serial logs, boot identity, coredump, flashing and retries | `device-operations` |
| Display pipeline ownership, draw submission, flush handshake | `lvgl-integration` |
| Firmware code size, map/archive analysis, build size comparison | `codesize` |

The general build, debugging, and verification workflow is defined in [`doc/verification.md`](doc/verification.md); configuration contracts are in [`doc/configuration-governance.md`](doc/configuration-governance.md). Do not load a skill for either.

Priority: this file and `doc/code-style.md` override topic documents and skill summaries; current code, lock files, and tests define behavior. Never replace a verified implementation fact with a constant from a skill.
