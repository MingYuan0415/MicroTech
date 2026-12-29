# Agent Workflow

`tools/agent/mt.py` is the command-line entry point for agent-facing build,
test, formatting, Git, simulator, page-review, environment-check, and
device-debug output. It plans verification and reports the outcomes of
the underlying commands. What to run and when is defined in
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
python3 tools/agent/mt.py list --products
python3 tools/agent/mt.py build apps
python3 tools/agent/mt.py build sim --jobs 4
python3 tools/agent/mt.py test apps
python3 tools/agent/mt.py test integration
python3 tools/agent/mt.py test integration --no-build
python3 tools/agent/mt.py test integration --product minimal
python3 tools/agent/mt.py test weather-service --profile address
python3 tools/agent/mt.py py configuration resources docs
python3 tools/agent/mt.py py design-skills docs skill-tools
python3 tools/agent/mt.py verify --plan
python3 tools/agent/mt.py verify --quick --paths main/app_main.c
python3 tools/agent/mt.py verify --accept --jobs 8
python3 tools/agent/mt.py fmt main/app_main.c
python3 tools/agent/mt.py fmt --check
python3 tools/agent/mt.py git status
python3 tools/agent/mt.py git diff
python3 tools/agent/mt.py git diff --patch -- <paths>
python3 tools/agent/mt.py sim --scenario agent_contract
python3 tools/agent/mt.py sim --no-build --scenario all_apps
python3 tools/agent/mt.py sim --jobs 4 --no-build
python3 tools/agent/mt.py build sim --product p4_reference
python3 tools/agent/mt.py sim --product minimal --scenario offline_boot
python3 tools/agent/mt.py ui --pages settings/wifi
python3 tools/agent/mt.py ui --pages settings/wifi --state scan_truncated --no-build
python3 tools/agent/mt.py ui --product p4_reference --jobs 2
python3 tools/agent/mt.py doctor --json
python3 tools/agent/mt.py inspect --last
python3 tools/agent/mt.py build idf
python3 tools/agent/mt.py build idf --coredump
python3 tools/agent/mt.py build idf --display-diagnostics
python3 tools/agent/mt.py build idf --product p4_reference
python3 tools/agent/mt.py build idf --products mosaico_reference,s3_reference,p4_reference --jobs 3
python3 tools/agent/mt.py build idf --all --jobs 3
python3 tools/agent/mt.py device status
python3 tools/agent/mt.py device logs --snapshot --seconds 10
python3 tools/agent/mt.py device monitor --expect 'boot id=' --timeout 20
python3 tools/agent/mt.py device crash
python3 tools/agent/mt.py device smoke
```

`build` accepts a suite alias, `idf`, or `sim`. `build sim` configures every
canonical simulator product and derives each configuration's panel geometry
from its product's board manifest. `build sim --jobs N` can run configurations
in parallel (default 1). `build idf` compiles the active ESP-IDF
target and product into `build/`; [`doc/verification.md`](verification.md)
defines when the firmware build gate applies. A plain build uses the local
`sdkconfig`. Each combination of debug overlays gets a separate generated
configuration under `build/`. On each `--display-diagnostics` build, the wrapper
regenerates that comparison configuration from the defaults and overlays.
For comparisons on the active target, it loads the local `sdkconfig` when
available before applying the overlays. An explicit `--idf-target` or a
coredump-only overlay uses repository defaults.

| Option | Overlay | Purpose |
| --- | --- | --- |
| `--coredump` | `sdkconfig.coredump.defaults` | Flash coredump capture |
| `--display-diagnostics` | `sdkconfig.display-diagnostics.defaults` | Periodic FPS, heap and display benchmark instrumentation |

Use `python3 tools/agent/mt.py build idf --idf-target esp32p4 --clean --size`
to build the default product from the target defaults and include a size
summary. The explicit targets `esp32s31`, `esp32p4` and `esp32s3` use
`build/sdkconfig.<target>`. The wrapper appends `.coredump` and
`.display-diagnostics` in that order for the selected overlays. For example,
`build idf --display-diagnostics` uses `build/sdkconfig.display-diagnostics`.
Use `--clean` when switching targets or regenerating defaults. It clears the
shared `build/` directory, including simulator and host builds. The full size
report is in the build log. For maps containing ESP-Hosted's `eh_host_feat_descs` input
section, `--size` prefixes its name with a dot in a temporary copy so
`esp-idf-size` accounts for the descriptors. The report uses the original
ELF and configuration. Direct `idf.py size` reads the original map and can
still warn about the address of the next input section.

`list --products` lists the target, board, design target and fixture role
resolved from the CMake product manifests. The command
`build idf --product <id>` builds one product in a private workspace under
`.cache/agent/firmware/<id>` with its mirrored `project`, per-product `build`,
generated configuration and `managed_components`. The mirror syncs live
Git-visible inputs, removes stale mirrored entries and preserves
`managed_components`. Repository and board defaults select the configuration,
and `--clean` runs `fullclean` only for that product build. `--products a,b` and
`--all` run up to `--jobs` product builds concurrently (default 3, range 1..8).

`test integration --product <id>` selects that product's integration variant.
`build sim --product <id>`, `sim --product <id>` and `ui --product <id>` use
the product's isolated fake simulator and its profile artifacts under
`build/sim-gate`. The wrapper prefers the product's isolated IDF build for
the configuration mirror and otherwise uses the root firmware build.
`sim --product <id>` selects shared cases by their navigation targets and
applies per-product overrides. Fixtures such as `minimal` use their own
scenario directory. `--scenario` selects individual cases. `--no-build`
reuses a prepared product build for `sim` and `ui`. `ui --jobs N` reviews
up to eight pages concurrently (default 1).

ESP-IDF 6.1 can retain an earlier Kconfig default in the local `sdkconfig`
even after a clean build. Check the relevant symbol in
`build/config/sdkconfig.h`. To adopt changed Kconfig defaults for the
currently configured build, back up its configuration and run
`KCONFIG_DEFAULTS_POLICY=kconfig idf.py -B build reconfigure` before rebuilding.
Review the affected symbols locally because the policy covers all changed
defaults in that configuration.

`test` builds first, then runs CTest. `test --no-build` runs CTest against a
prior `build` or `test` for the same suite and profile.
The suite lock covers cleanup, configure, build, reuse checks, and CTest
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
Set `SIM_PRODUCT` when reusing a non-default product build. To run scenarios
and page reviews concurrently, prepare the selected product once and pass
`--no-build` to both commands. A rebuilding `sim` holds the exclusive lock
through its last scenario.

`sim --jobs N` runs up to eight scenarios concurrently. A hard failure stops
queued scenarios while running scenarios finish. `sim --keep-going` continues
after read-only assertion failures for diagnosis and stops before the next
step with side effects. Both `sim` and `ui` build only their selected product.
`ui --state` restricts a page review to named states for targeted debugging.
`ui --save-trees` writes a `*.tree.json` file for each reviewed state in the
shots directory. It records the composed first viewport before any stitching.
Use the adjacent `build-context.json` to resolve the profile for style audits.

## Verification Planning

`mt.py verify` derives a plan from staged, unstaged and untracked files in
the root repository and initialized submodules. It compares each submodule
with the parent HEAD's gitlink. `--paths` overrides that selection with
repo-relative files or directories, such as `--paths layers/apps/camera_app`.
`--plan` prints the numbered batches and their commands without running them.
Default planning
runs checks, firmware and simulator builds, then runtime batches that reuse
those builds. `--quick` limits the plan to format, host and Python checks.
`--accept` adds acceptance gates and Git checks. `--jobs 1..8` sets concurrent
tasks (default 4) and is shared by UI and scenario workers. Multiple full
scenario suites run in one batch and pass the worker budget to the next
batch of reviews. Scoped reviews can run alongside targeted scenarios.
Execution stops after a failed batch. Review the inferred scope
against the actual consumers in [`doc/verification.md`](verification.md).

## Suites

Host suites are discovered from their `CMakeLists.txt`:

- `main`, `bsp`, `apps`, `app-core`, `integration` (S3), `integration-p4`
  (P4 reference product), `connectivity`;
- one alias per `layers/middleware/components/*/tests/host`, using the component
  directory name with `_` replaced by `-` (for example `weather-service`).

Use `mt.py test integration --product mosaico_reference` to check the S31
composition, or pass another registered product id.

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

Successful commands print a `[PASS]` summary and the log path. Build summaries
count distinct compiler warning lines and CMake warning headers. The log
retains each occurrence and its details. Failures print `[FAIL]` or `[TIMEOUT]`,
the extracted diagnostics and the log path. Summaries are capped at 40 lines
or 4 KiB. Compiler lines are capped at 2 KiB. The full text stays in the log.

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

Complete output is written to `.cache/agent/logs/` (ignored by Git). Logs use
mode `0600`. Rotation keeps the latest 40 serial captures (logs, monitor,
crash, smoke and flash monitor) and 40 other logs independently. Active
writers and files modified within the last minute are protected. Copy logs
needed for longer comparisons to a private directory outside the rotation.
`stats.jsonl` records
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

`device status` reads the local build identity and coredump partition layout
without resetting the board. On S3 and P4, `--probe` resets the selected
board to read its chip identity. On S31 it reads USB descriptors without
opening the port. It recognizes ESP32-S31 ROM (`303a:0020`) and MicroTech
ESP-Mosaico CDC (`303a:4001`) by product string and base MAC. Text output shows 16 hex characters of the ELF SHA-256.
Use `device status --json` for the list of ports and the full `app.elf_sha256`.
Match the boot banner's `elf=` field against its prefix. The `display` object
reports the compiled diagnostics flag, partial draw buffer height and glyph
cache count. These are local build settings. The TE display path uses
full-height buffers.
After a diagnostic run, use a plain `build idf` and check `display.diagnostics`
and the new ELF hash before flashing the regular image.

`device logs --snapshot` captures a bounded monitor session and fails on empty
output. Use `--follow` to stream until interrupted. `device monitor --expect REGEX`
waits for a matching line and returns `124` on timeout.
`device crash` decodes the flash coredump. Build the firmware with
`build idf --coredump` first to enable `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH`.

For each flash covered by the [current task](../AGENTS.md#default-working-mode),
pass `--yes` directly to `device flash`. This flag uses the authorization
already given when the user requested a flash or assigned the board for
development or debugging. Select the board with `--port` and add `--monitor`
to verify the boot identity after writing.

### ESP-Mosaico serial watch

On Linux and WSL, select a port from the read-only status report. Start the
watch before debugging. It opens CDC without resetting the running image.
Keep it across commands and stop it when the task ends.

```sh
python3 tools/agent/mt.py device status --json
python3 tools/agent/mt.py device watch start --port /dev/ttyACM0
python3 tools/agent/mt.py device watch status --json
python3 tools/agent/mt.py device logs --since 2m
python3 tools/agent/mt.py device events --wait 30 --json
python3 tools/agent/mt.py device watch stop
```

`device logs --since 2m` replays recent history even after stop. Add
`--follow` during a watch to continue live. One reader owns CDC and tracks
the board by MAC across port changes. The usual `device logs`, `monitor`,
`smoke`, `flash` and `crash` commands share the watch. ROM access interrupts
CDC reception. One-shot commands remain available without a watch. S3 and
P4 keep their current flows.

The watch alerts on fault lines, abnormal or unexpected boots and disconnects
lasting at least 10 seconds. It never resets the board or reads coredumps
automatically. Boot identity remains empty until a banner arrives. A crash
can stop TinyUSB before it transmits the panic text. Check the next banner,
trap records and any saved dump even if the last log command succeeded.
Private `.cache/agent/devices/<mac>/` holds rotating sessions with 16 MiB
segments under a 256 MiB raw budget per device. Incidents live in
`incidents/<id>/{incident.json,before.log,after.log}` with up to 120 s before
and 60 s after as available, plus the next boot diagnostics. The session
`timeline.jsonl` records timestamps, uptime samples, boot IDs, USB gaps and
operations. `device events` lists pending alerts for this session. A timed
wait returns `124` on expiry. After preserving the evidence, `device events
--ack 1` acknowledges incident 1 and keeps its files. The watch archives a
verified local ELF and build context at startup when available and before a
managed flash. `images/` and `incidents/` survive serial log rotation.

Review and trust the project commands in `.codex/hooks.json` with `/hooks`
in Codex. The asynchronous `PostToolUse` hook delivers a short alert at the
next safe point. Session start and the next user prompt replay unacknowledged
alerts. An idle session stays idle. Stop, interrupt and session end hooks
release the watch. Text commands also report pending alerts on stderr.
The owning session's hooks and running `mt.py` commands renew the lease.
An abandoned watch expires after 30 minutes without renewal.

In WSL, follow [Microsoft's USB setup](https://learn.microsoft.com/windows/wsl/connect-usb).
For each of the CDC and ROM identities, inspect `usbipd list` and share the
selected device once with `usbipd bind --busid <busid>` in an administrator
PowerShell. Attach the initial port with `usbipd attach --wsl --busid <busid>`.
The watch can reattach a previously shared device with the same MAC. If
WSL lost the port between tasks, repeat `device watch start --port` with its
last path. A missing path with one recorded board allows the same recovery.
If Windows cannot read the USB descriptor, restore enumeration using the
[board recovery procedure](../README.md#esp-mosaico).

If re-enumeration removes write access, generate rules inside WSL as the
user who runs the watch.

```sh
python3 tools/agent/mt.py device watch rules --port /dev/ttyACM0
```

The output grants that UID access to both serial interfaces of the selected
board. After review, an administrator can install the rules under
`/etc/udev/rules.d/`, run `udevadm control --reload` and reconnect the device.

### ESP-Mosaico USB

Start from the root `mosaico_reference` build. Use `device status --probe
--port <port>` before writing. `device flash --port <port> --yes --monitor`
requests ROM download via RTS/DTR when the application console is present.
It follows the same MAC over re-enumeration, writes in one compressed
no-stub ROM session, requests a hard reset and waits for application CDC.
The default writes the build's flash arguments. `--app-only` requires
matching partitions and resources. `--initialize-nor` is a destructive
migration that replaces the entire 16 MiB NOR including user settings.
Both options leave the separate NAND alone. For BOOT recovery and
first-time media setup see [first boot](../README.md#esp-mosaico).

The S31 log reader asserts DTR for delivery. `device logs` and
`device monitor` use a CDC software restart request for `--reset`.
`device smoke` requires a new software reset, one factory-partition boot
banner matching the local ELF and version, and a ready runtime. Recheck
forwarding and read/write access if WSL creates a new port. An abnormal
reset reason still fails the boot check after a successful write.

`verify (image written)` means the write succeeded and a subsequent check
failed. Use `device smoke` to reset the board and check the boot banner.
See [device operations](../.agents/skills/device-operations/SKILL.md) for
the triage order.

### ESP-Mosaico flash coredumps

Build with `build idf --coredump` before deploying the image under test.
Keep its `build/microtech.elf` and build context. The active ESP-IDF
environment needs `riscv32-esp-elf-gdb` on `PATH` for decoding. If it was
configured only for S3, add the S31 tools and reload the environment. With
`IDF_PATH` set, S31 decoding falls back to the installed recommended SDK
version of `gdb`.

```sh
python3 "$IDF_PATH/tools/idf_tools.py" install --targets=esp32s31
. "$IDF_PATH/export.sh"
```

After a fault, save the CDC log first. Reading the dump restarts the
board. In WSL, both the ROM and CDC ports need USB forwarding and
read/write access when they reappear.

```sh
python3 tools/agent/mt.py device logs --port /dev/ttyACM0 --snapshot --seconds 10
python3 tools/agent/mt.py device crash --port /dev/ttyACM0 --save-core .cache/agent/mosaico.core
```

The reader follows the selected MAC from CDC into ROM or starts at the
ROM port. It reads the configured coredump partition, requests a hard
reset and waits for CDC. A missing application port after a complete read
produces a warning and offline decoding continues. Reading leaves the dump
in flash. A later panic can overwrite it. For an unwatched read, the decoder
uses the local ELF. `--save-core` keeps the decoded ELF core file. An erased
partition reports `no coredump in flash` and returns a nonzero status.

During a watch, live `device crash` saves the trimmed raw image locally and
prefers the archived ELF. Check `dump_status` in the incident metadata.
A matching PANIC summary, length and ELF prefix allow association with
`incidents/<id>/dump.raw`. A previously seen summary or an uncertain match
leaves the raw read in the session directory. The decoder checks the image.
`python3 tools/agent/mt.py device crash --incident 1` re-decodes an associated
dump offline without opening the board.

If decoding fails after a valid read, the command reports the raw image
path. Set `RAW_DUMP` to that path and `APP_ELF` to the matching
application ELF for a second attempt without resetting the board again.

```sh
python3 -m esp_coredump --chip esp32s31 info_corefile --core "$RAW_DUMP" --core-format raw "$APP_ELF"
```

Keep dumps and decoder logs private. Task stacks can contain application data.

## Adding a Suite

Add a standard standalone CMake project with `enable_testing()` and
`add_test()`. The wrapper discovers it on the next invocation. If it supports
sanitizers, expose exactly one `*_SANITIZER` cache variable with the values
`none`, `address`, and `thread`. Run `python3 tests/run_python_tests.py agent`
to validate discovery.

## Boundaries

The wrapper does not replace hardware validation and does not cache test
results.
