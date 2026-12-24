# Agent Workflow

`tools/agent/mt.py` is the command-line entry point for agent-facing build,
test, formatting, Git, simulator, page-review, environment-check, and
device-debug output. It is a presentation layer: the wrapped command decides
pass or fail. What to run and when is defined in
[`doc/verification.md`](verification.md); this document covers command behavior
and output.

## Why

A full simulator or IDF build prints thousands of progress lines, and CTest
prints two lines per passing test. Those lines remain in the session history and
are paid again on every later request. The wrapper keeps the complete output on
disk and prints a bounded summary with a log path.

## Commands

```sh
python3 tools/agent/mt.py list
python3 tools/agent/mt.py build apps
python3 tools/agent/mt.py build sim
python3 tools/agent/mt.py test apps
python3 tools/agent/mt.py test integration
python3 tools/agent/mt.py test integration --no-build
python3 tools/agent/mt.py test weather-service --profile address
python3 tools/agent/mt.py py configuration resources docs
python3 tools/agent/mt.py py design-skills docs skill-tools
python3 tools/agent/mt.py fmt main/app_main.c
python3 tools/agent/mt.py fmt --check
python3 tools/agent/mt.py git status
python3 tools/agent/mt.py git diff
python3 tools/agent/mt.py git diff --patch -- <paths>
python3 tools/agent/mt.py sim --scenario agent_contract
python3 tools/agent/mt.py sim --no-build --scenario all_apps
python3 tools/agent/mt.py sim --jobs 4 --no-build
python3 tools/agent/mt.py ui --pages settings/wifi
python3 tools/agent/mt.py ui --pages settings/wifi --state scan_truncated --no-build
python3 tools/agent/mt.py doctor --json
python3 tools/agent/mt.py inspect --last
python3 tools/agent/mt.py build idf
python3 tools/agent/mt.py build idf --coredump
python3 tools/agent/mt.py device status
python3 tools/agent/mt.py device logs --snapshot --seconds 10
python3 tools/agent/mt.py device monitor --expect 'boot id=' --timeout 20
python3 tools/agent/mt.py device crash
python3 tools/agent/mt.py device smoke
```

`build` accepts a suite alias, `idf`, or `sim`. `build sim` configures every
canonical simulator product and derives each configuration's panel geometry
from its product's board manifest. `build idf` compiles the active ESP-IDF
target and product into `build/`; [`doc/verification.md`](verification.md)
defines when the firmware build gate applies. `build idf --coredump` optionally
applies `sdkconfig.coredump.defaults` for crash capture; it is not part of the
committed baseline and keeps its
generated configuration in `build/sdkconfig.coredump` so a later plain build is
unaffected.

Use `python3 tools/agent/mt.py build idf --idf-target esp32p4 --clean --size`
to build the default product from the target defaults and include a size
summary. The explicit targets `esp32p4` and `esp32s3` use
`build/sdkconfig.<target>` (with a further `.coredump` suffix for the overlay)
and preserve the repository-local `sdkconfig`. Use `--clean` when switching
targets or regenerating defaults. It clears the entire shared `build/`
directory, including simulator and host builds. The full size report is in
the build log. For maps containing ESP-Hosted's `eh_host_feat_descs` input
section, `--size` prefixes its name with a dot in a temporary copy so
`esp-idf-size` accounts for the descriptors. The report uses the original
ELF and configuration. Direct `idf.py size` reads the original map and can
still warn about the address of the next input section.

`test` builds
first, then runs CTest. `test --no-build` reuses the existing suite build and
runs CTest only; it requires a prior `build` or `test` for the same suite and
profile. The suite lock covers cleanup, configure, build, reuse checks, and CTest
result collection, so a concurrent `--clean` cannot replace an artifact under test.
`--profile none|address|thread` selects the sanitizer profile supported by that
suite; each profile uses a separate build directory.

`build idf` records `flash_inventory` in `build/build-context.json`. The entries
follow `flasher_args.json` in numeric byte-offset order, with build-relative
paths, byte sizes and SHA-256 hashes. Missing evidence leaves `complete: false`
and a list of issues; it does not invalidate a successful IDF build. On P4,
`expected_esp_hosted_version` comes from the host dependency lock, not from a
built or flashed C6 image.

`sim --no-build` reuses `build/sim` after verifying its configured product
fixture, resources, config header, and `build-context.json`; use it for repeated
scenario runs. Both `sim --no-build` and `ui --no-build` require a schema-2
simulator manifest. For an older build, run the same command once without
`--no-build`; schema 1 did not distinguish build-time provenance from a later run.
Simulator summaries distinguish the product board (`target`) from the compiled
configuration mirror (`config_target`). Older schema-2 manifests without
`config_target` display `unknown` and are not restamped.
Set `SIM_PRODUCT` when reusing a non-default product build. `sim --jobs N`
runs up to eight scenarios concurrently and `sim --keep-going` continues after
read-only assertion failures for diagnosis, stopping before the next
side-effect step; with `--jobs`, a hard failure prevents queued
scenarios from starting while already-running scenarios finish. These are
development-loop options: `sim` and `ui` each build only their selected product.
`ui --state` restricts a page review to named states for targeted debugging.
`ui --save-trees` writes a `*.tree.json` file for each reviewed state in the
shots directory. It records the composed first viewport before any stitching.
Use the adjacent `build-context.json` to resolve the profile for style audits.

## Suites

Host suites are discovered from their `CMakeLists.txt`:

- `main`, `bsp`, `apps`, `app-core`, `integration` (S3), `integration-p4`
  (P4 reference product), `connectivity`;
- one alias per `layers/middleware/components/*/tests/host`, using the component
  directory name with `_` replaced by `-` (for example `weather-service`).

A suite's sanitizer option is read from its `CMakeLists.txt`; `mt.py list` shows
the alias and option. `connectivity` needs `IDF_PATH`.

Both `mt.py py` and the direct Python runner list groups without running tests
when given no arguments. `py all` runs the Python groups, not a simulator build.
`design-skills` covers
the design-contract, aesthetic-review and motion-interaction helper tests,
while `skill-tools` covers layout and size-report helpers. `sim-build` tests
dispatch and reuse with fixtures; `agent` includes the explicit formatter.

Build directories live under `build/agent/host/<alias>/<profile>`. The simulator
gate uses `build/sim-gate/<configuration>`; `build/sim` and `build/sim-real`
remain the development and page-review builds. Incremental artifacts survive
across agent turns. `MT_BUILD_ROOT` overrides the host build root.

## Output Contract

Successful commands print one `[PASS]` line, optional warning counts, and the
log path. Failures print `[FAIL]` or `[TIMEOUT]`, the extracted diagnostics, and
the log path. Summaries are capped at 40 lines / 4 KiB. A compiler line is
capped at 2 KiB; the complete line stays in the log.

When a failing command repeats the same normalized failure for the same command
and suite, the summary also prints `[LOOP] same failure xN for <command>
<suite>; previous: <timestamp> <log>; step back and try a materially different
hypothesis` after the headline. `N` is the consecutive count. The hint is
advisory; it does not retry, cache, or change the wrapped command's result or
exit code.

Exit codes:

- `0`: command passed;
- `1`: the wrapped command failed, or no tests were found;
- `2`: environment or usage error (missing `IDF_PATH`, submodule, tool, or
  dependency);
- `124`: timeout;
- `130`: interrupted.

`--full` prints the complete log.

## Logs and Statistics

Complete output is written to `.cache/agent/logs/` (ignored by Git). Logs are
created with mode `0600`; do not commit or paste them. `stats.jsonl` records
output byte counts, duration, the exit code, and on failure `failure_signature`,
`failure_label`, and `repeat_count`;
passing entries store `null` signature/label and `0` repeats.

```sh
python3 tools/agent/mt.py log --last
python3 tools/agent/mt.py log --last --grep 'error:' --tail 20
python3 tools/agent/mt.py stats
python3 tools/agent/mt.py stats --failures
python3 tools/agent/mt.py stats --failures --json
python3 tools/agent/mt.py stats --failures --since 2026-11-01
```

`stats --failures` groups failures by command, suite, and normalized failure
signature. Entries written before signatures existed are grouped separately and
labeled `(legacy: no signature)`; `--since YYYY-MM-DD` filters by entry date.
The report itself returns `0` even when it lists failures, so use the grouped
rows rather than its exit code.

When a failure is not clear from the summary, read the log with `mt.py log` or
`rg -n -C2 'error:|FAILED' <log>`.

## Raw Evidence

Use local tool output to inspect a patch, stack trace or failure. Report what
was checked, the results and any gaps in the conversation. Leave generated
artifacts local; skip writing a separate process or verification report.

For documentation and commit messages, ask what someone with a fresh checkout
can verify. For example, the buffer dimensions and pixel format establish the
allocation size. A frame rate observed on one device belongs in the conversation.

## Formatting

`fmt <paths>` is the only mutating formatter mode; bare `fmt` returns a usage
error. AStyle interprets `*` and `?` in paths even when quoted, so paths
containing those characters are rejected. `fmt --check` discovers changed project C files, `--check --all` checks
tracked C files, and explicit paths also accept C++. Check Git whitespace
separately. `git status` shows branch and changes; `git status --submodules`
adds recursive submodule details.

`git diff` defaults to `--stat`. Use `--patch` only for the files under review;
formatting review must use the raw patch.

## Simulator and UI Review

`sim` runs `sim/ci/run_ci.sh` with retained logs and reports. `--scenario NAME`
runs one scenario; omit it for all scenarios. The default build is quiet, but
compiler errors still appear.

`ui` builds the simulator, then runs `sim/tools/review_pages.py` with an
isolated port and report. It prints state/snapshot/failure counts and the
snapshot directory, not the page matrix. Read only failing or changed
snapshots; page and state selection follows the `ui-review` skill.

## Environment Checks

The wrapper reports `[ENV]` instead of dumping a CMake traceback for common
problems:

- missing `IDF_PATH` (`connectivity`, `sim`);
- missing `build/config/sdkconfig.h` for the simulator;
- uninitialized `contracts/device_link`;
- missing Pillow for page review;
- AStyle other than 3.6.19.

`doctor` checks those items plus the simulator libraries, monitor/coredump
tools, serial ports, and writable build/log directories. `--json` is the
machine-readable form; a required failure returns 1, warnings alone return 0.

`inspect` reports the first matching build error, nearby context and remaining
match count. Text and `--json` (`category`, `first_error`, `diagnostics`,
`remaining_matches`, `log`) both fit within 40 lines and 4 KiB including encoding.

## Device Commands

`device status` reads the local build identity and coredump partition without
touching the board. `device logs --snapshot` captures a bounded monitor session
and fails when no serial output was captured; `--follow` streams until
interrupted. `device monitor --expect REGEX` uses the monitor's non-interactive
stdin command stream and returns `124` on timeout. `device crash` decodes the
flash coredump; build the firmware with `build idf --coredump` first so
`CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH` is enabled. `device flash` requires
`--yes` and is never run automatically; `--monitor` verifies the boot identity
after writing and reports a verification failure as `verify (image written)`.
`device smoke` resets the board and waits for the boot banner. The banner's
`elf=` field is the configured short prefix of the ELF SHA-256; compare it as a
prefix of the full `ELF file SHA256` from `device status`. See
`device-operations` for the triage order.

## Adding a Suite

Add a standard standalone CMake project with `enable_testing()` and
`add_test()`. The wrapper discovers it on the next invocation. If it supports
sanitizers, expose exactly one `*_SANITIZER` cache variable with the values
`none`, `address`, and `thread`. Run `python3 tests/run_python_tests.py agent`
to validate discovery.

## Boundaries

The wrapper does not replace hardware validation and does not cache test
results.
