# Build and Verification

This document owns the build constraints, the firmware and simulator build
gates, host-suite selection, and the minimal verification tiers. [`doc/agent-workflow.md`](agent-workflow.md)
documents `mt.py` command behavior and logs; each suite's `CMakeLists.txt` is
authoritative for its build options.

## Build

```sh
git submodule update --init --recursive
idf.py set-target esp32s31 && idf.py build  # ESP-Mosaico, fresh checkout default
idf.py set-target esp32s3 && idf.py build   # ESP32-S3 board, default product
idf.py set-target esp32p4  && idf.py build   # ESP32-P4 board, default product
idf.py -DMT_PRODUCT=<product-id> build       # explicit product after setting target
idf.py size   # only when the change touches cache, DMA reservation, or resources
```

The root build has one active target at a time. `set-target` replaces its local `sdkconfig`.
Target-specific configuration lands in `sdkconfig.defaults.esp32s31`,
`sdkconfig.defaults.esp32s3` or `sdkconfig.defaults.esp32p4`, shared values in `sdkconfig.defaults`
(`idf.py save-defconfig`); never edit `sdkconfig` by hand. The local `sdkconfig`
may hold private deployment values: back it up before switching targets.
`REQUIRES`/`PRIV_REQUIRES` must not depend on `CONFIG_xxx`; after a change to
source-file discovery run `idf.py reconfigure` instead of editing the generated
Ninja/CMake state.

## Firmware Build Gate

A change that affects the firmware build must compile for the active target:

```sh
python3 tools/agent/mt.py build idf
```

The command builds the configured ESP-IDF target and product and writes
`build/build-context.json` and a full log. Build-affecting inputs are C/C++
firmware sources and headers under `main/` and `layers/` (excluding host-test
directories), IDF linker fragments (`.lf`), root and component CMake/Kconfig files, `cmake/` helpers,
`products/`, `sdkconfig.defaults*`, dependency manifests and locks, resource
manifests/assets, and the asset pipeline scripts under `tools/asset_pipeline/`.
Documentation, Markdown, host-test, simulator-only, and comment-only changes do
not trigger this gate. When a change affects another
target or product, configure and build that composition as well. Changes to the
standalone `firmware/c6-cp/` project use its own `idf.py build`.

For multiple compositions, use the per-product firmware builds with repository
defaults. Each build writes its own `build-context.json` under
`.cache/agent/firmware/<product>/build/`.

```sh
python3 tools/agent/mt.py list --products
python3 tools/agent/mt.py build idf --products s3_reference,p4_reference --jobs 2
python3 tools/agent/mt.py build idf --all --jobs 3
```

Use the log and the selected build's `build-context.json` locally to check the artifact.
Report the outcome in the conversation, outside the commit and its message.

## Simulator Build Gate

Every change must leave the host simulator buildable. The gate command is:

```sh
python3 tools/agent/mt.py build sim
```

It builds six configurations under `build/sim-gate/`. Both `mosaico_reference`
and `s3_reference` use fake and real music backends. `p4_reference` and
`minimal` use fake music. Panel geometry is derived from each product's board
manifest. A failure in any configuration fails the gate. Simulator usage and
internals are documented in [`sim/README.md`](../sim/README.md).

## Host Test Suites

Each host suite is a standalone CMake project; C sources use C11 and are compiled
with `-Wall -Wextra -Werror -Wpedantic` (the BSP suite also builds C++17):

```sh
python3 tools/agent/mt.py test <suite> [--profile none|address|thread]
```

Raw command for humans and CI:

```sh
cmake -S <suite path> -B /tmp/mt-<name> -G Ninja && cmake --build /tmp/mt-<name> && ctest --test-dir /tmp/mt-<name> --output-on-failure
```

`python3 tools/agent/mt.py list` shows the suite aliases and each suite's
sanitizer option. Suite discovery, build directories, and the output contract
are documented in [`doc/agent-workflow.md`](agent-workflow.md).

**Impact surface**: select actual consumers of changed sources, shared headers, configuration, resources and generated inputs. The table lists candidates, not mandatory bundles. For example, changing a clock page source affects only `tests/integration`; `layers/apps/tests/host` does not compile it.

| Change location | Affected suites |
| --- | --- |
| `main/` | `main/tests/host` |
| `layers/bsp/` | `layers/bsp/tests/host` (includes C++); add `main/tests/host` when `main` links it |
| `layers/middleware/` | the affected component's `layers/middleware/components/*/tests/host`; add `main/tests/host` when `main` links it |
| `layers/apps/` (pages, app_ui) | `layers/apps/tests/host`, `tests/integration` |
| `layers/app_manager/` (app_core, app_theme) | `layers/app_manager/app_core/tests/host`, `tests/integration` |
| network runtime/connectivity | `tests/connectivity` |
| Kconfig/contract boundaries, resource manifests/assets | `python3 tools/agent/mt.py py configuration resources`; add `contracts` when the contract submodule changes |
| `doc/`, `AGENTS.md`, `.agents/skills/`, Markdown | `python3 tools/agent/mt.py py docs`; add `skill-tools` or `design-skills` when a skill helper changes |

`tests/integration` uses the none profile by default; sanitizers (the `*_SANITIZER` variable shown by `mt.py list`, set to `address` or `thread`) are enabled only when the change involves memory ownership or concurrency, and normally one profile matched to the risk. Host tests do not cover driver timing, RF, DMA, or power consumption; go to hardware when needed and record the verified scope.

## Verification Tiers

`python3 tools/agent/mt.py verify --plan` previews the affected checks and
products. `verify --quick` runs format, Python and host checks. Plain `verify`
adds affected firmware builds and simulator work. `verify --accept --jobs 8`
includes the simulator gate and Git checks, then reuses the selected
simulators for scenarios and page reviews. App membership and board paths
come from the product and BSP manifests. Check the plan for indirect consumers
such as Home shortcuts and jobs that depend on local configuration or hardware.
The planner cannot infer those from filenames alone.

For another board, register its BSP manifest, Kconfig choice and root build
profile, then add its product and design target. `list --products` resolves
the chip and board from those manifests. Check the plan with `verify --plan
--paths products/<id>`. A new product gets its own firmware workspace,
integration build and fake simulator. The canonical six simulator builds
remain a separate acceptance matrix. The simulator supports 480×480, 368×448 and
320×480 panels. Product-specific scenarios live in `sim/ci/scenarios/<id>/`
and page exceptions in `sim/ci/review/spec.json`.

**Tiers** (matching "minimal verification"):

- L0 editing: format the task's C/C++ files with `mt.py fmt <paths>`. A standalone host build is optional for intermediate feedback.
- L1 task: run `mt.py test <suite>` once per affected suite; it already builds. Add the firmware build gate when the change affects the firmware build (see above). Use `--no-build` only after a known-current build. For documentation or tool-only changes, run the directly affected Python groups instead.
- L2 visible changes: run the related `mt.py sim --scenario <name>` scenarios and `mt.py ui --pages <affected>`. Expand to actual consumers for shared theme, viewport or navigation changes; use the `ui-review` scope table. `ui --state` is for targeted debugging; a full page review is required before acceptance. Neither command builds the six-configuration matrix.
- L3 explicit commit/acceptance: run `mt.py fmt --check` for the C baseline, `git diff --check` (also `--cached` for staged changes, in the owning repositories), affected host suites, the simulator build gate, and the firmware build gate when applicable.
- For device acceptance or diagnosis, run the hardware checks that exercise the requested behavior. Apply the same approach when the user [assigns a board for development or debugging](../AGENTS.md#default-working-mode).

`--no-build` verifies or reuses a selected artifact, not its freshness against edited sources. A Python test-group pass is not simulator build evidence. Reserve full-repository CTest, sanitizer matrices and IDF `size` for changes that warrant them.

A successful gate run is valid for the working tree it checked; a commit does not change build inputs, so do not repeat a gate at commit time when its inputs are unchanged. Re-run it only after a later build-affecting input change. For a flaky fix, one serial and one parallel run are enough.

When a gate fails, start with the summary. If it is insufficient, inspect the relevant log (for example, `python3 tools/agent/mt.py log --last --grep 'error:|FAILED'`) rather than rerunning just to see output. For `[LOOP]`, read the referenced prior log before retrying. Use `python3 tools/agent/mt.py stats --failures --since YYYY-MM-DD` when investigating recurring failures.

## Device Faults

Start with the available logs. Use the [device commands](agent-workflow.md#device-commands)
to check the local build, capture serial output and decode an available dump.
For ESP-Mosaico on Linux or WSL, start the [serial watch](agent-workflow.md#esp-mosaico-serial-watch)
after identifying the port. Inspect `device events --json` and `device logs --since 2m`
before a live `device crash` read, which restarts the board.

```sh
python3 tools/agent/mt.py device status
python3 tools/agent/mt.py device logs --snapshot --seconds 10
python3 tools/agent/mt.py device crash
```

Check in order: reset reason, boot id, panic backtrace, heap headroom, task WDT,
boot placement, app state transitions. The boot banner is implemented in
`main/app_main.c`; build coredump firmware explicitly with
`mt.py build idf --coredump` (the optional `sdkconfig.coredump.defaults`
overlay, not the baseline; the generated config stays in
`build/sdkconfig.coredump`) and `device crash` requires the flash coredump
partition to contain a dump. A plain build uses the repository `sdkconfig`; if
that local file still contains `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=y` from an
older manual build, remove the setting before diagnosing the default build.

On ESP-Mosaico, a double exception can reset the CPU before it writes a
dump. Capture the `lockup` lines following the boot banner. The previous
trap shows the earlier fault and the latest trap can point into the panic
handler. Resolve both PCs against the ELF that was executing at the time.
When PSRAM holds executable code, check the link map for the power-on path
through `pmu_init` and `esp_ocode_calib_init` in internal RAM. The
placement is declared in [main/linker.lf](../main/linker.lf).

With the flash overlay, `stored coredump` identifies a saved image by ELF
prefix, task and PC. It can survive another boot or a firmware update.
Match the saved ELF prefix before attributing the dump to a reset. Follow
the [Mosaico capture procedure](agent-workflow.md#esp-mosaico-flash-coredumps)
before running a smoke check.

### Internal SRAM and DMA headroom

Compare [memory placement](code-style.md#9-firmware-memory-placement) on the
same board, product and configuration. Check the linker map for static
storage and measure heap use while tasks, queues and drivers are active.
For a task created with `xTaskCreatePinnedToCoreWithCaps`, the task control
block stays in internal RAM even when its stack uses PSRAM. Check the stack
address with `esp_ptr_external_ram(xTaskGetStackStart(task))` while the task
is alive.

With [`--display-diagnostics`](agent-workflow.md#commands), the
[display sampler](../layers/app_manager/app_core/src/app_manager_display_diagnostics.c)
logs these values in bytes. Compare `heap_caps_get_free_size` and
`heap_caps_get_largest_free_block` with the same capability mask.

| Field | What to check |
| --- | --- |
| `internal_free` and `internal_largest` | Compare total free internal byte-addressable memory with the largest single allocation it can satisfy. |
| `dma_free` and `dma_largest` | Track the minimum of `dma_largest` during the workload. An internal DMA allocation needs one contiguous block large enough for the request and its alignment. |
| `psram_free` and `psram_largest` | Check that external memory can still accommodate the largest concurrent buffers. |

For BLE playback, start each run with the same login state and confirm the
phone route before opening Music.
Sample decoder startup, track changes and pause/resume while the display
refreshes. Include a concurrent file transfer on products that support it.
Repeat start and stop cycles, then compare free memory after workers exit
and caches settle. Check task stack high-water marks separately.

Periodic samples can miss short dips. Correlate the first allocation failure
with display submission, network and decoder errors. With
`CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS` enabled, [Music Stream](../layers/middleware/components/music_service/src/music_stream.c)
reports the minimum free internal 8-bit memory (`min_heap`) and the minimum
of the largest contiguous internal DMA block (`dma_block`) across stream reads.
Check playback progress and the physical display separately when assessing
stalls or visible corruption.
