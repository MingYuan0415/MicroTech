**English** | [简体中文](README_ZH.md)

# MicroTech LVGL Host Simulator (sim)

This directory is a standalone CMake project that is not wired into the root
ESP-IDF build; it renders the real UI code under `layers/` for development
debugging, agent driving, and CI regression. This README is the simulator's
single usage and contract document.

## Prerequisites (WSL2 / Debian / Ubuntu)

```sh
sudo apt install build-essential cmake ninja-build python3 python3-pip \
    libsdl2-dev libcurl4-openssl-dev libsndfile1
# The opt-in real music backend uses libsndfile1 at runtime through dlopen;
# it does not need the libsndfile development headers.
# Install asset and review dependencies (Pillow/PyMuPDF/pypng/lz4) in the
# IDF virtual environment. System Python may lack pip and these packages.
source ~/esp/esp-idf/export.sh
python -m pip install -r requirements-asset-pipeline.txt
```

Recursive submodule checkout and a normal firmware build are sufficient to
populate `managed_components` and generate `build/config/sdkconfig.h`. The
production firmware and simulator always use the `libs/mtfont` submodule with
its LVGL 9.6 port and the shared `app_theme/assets/font.mtf` font through the
resource manifest. No local path flags, FreeType code or FreeType development
package are needed.

The simulator uses the selected firmware SDK mirror and managed LVGL, cJSON and
libpng.

## Build

```sh
cmake -S sim -B build/sim -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build/sim
```

The LVGL options (DEMOS/EXAMPLES/THORVG=OFF, `LV_BUILD_CONF_PATH`) are already
fixed inside `sim/CMakeLists.txt`, so the command line does not need to repeat
them.

The simulator reads the product from the root firmware build, falling back
to the default product for its configured target and then to Mosaico. `build/mt_product_profile.h` supplies
`MT_PRODUCT_NAME` and the selected board's `MT_BOARD_DISPLAY_PROFILE` supplies
the pixel dimensions. The framebuffer, SDL window, PNG encoder and agent
geometry follow that compile-time panel; the product's board also determines
`SIM_STANDBY_SUPPORTED`. Mosaico simulates a 480 × 480 panel at 30 Hz with
4-pixel horizontal and 2-pixel vertical alignment. The simulator does not
emulate hardware TE timing. Use `-DSIM_PRODUCT=<product-id>` to select another
product. Its board manifest still owns the panel dimensions.
`SIM_MOSAICO_REVISION` defaults to V1.2; `SIM_MOSAICO_REVISION=1.0` enables the
LED test. Both revisions provide a motor and two magnetic sensors. Shared
scenarios can use semantic actions, percentage coordinates and panel bounds.

`sim/ci/run_ci.sh` defaults to `SIM_PRODUCT=mosaico_reference`. The environment
variable or `--product` selects a different fixture. Plain `mt.py ui` follows
the root firmware product. `mt.py ui --product <id>` and
`mt.py sim --product <id>` use the matching fake build under `build/sim-gate/`.
`mt.py sim --product mosaico_reference --scenario <name>` provides `ai_key`,
`power_menu`, `diagnostics_v10`, `nand_initialization` and `nand_recording`.

```sh
cmake -S sim -B build/sim-p4 -G Ninja -DSIM_PRODUCT=p4_reference
cmake --build build/sim-p4
cmake -S sim -B build/sim-minimal -G Ninja -DSIM_PRODUCT=minimal
```

The canonical multi-product build is:

```sh
python3 tools/agent/mt.py build sim
```

See [`doc/verification.md`](../doc/verification.md) for when it is required.
It writes `build/sim-gate/build-context.json` with each configuration's
product, panel, and binary SHA-256. `mt.py sim` and `mt.py ui` build only their
selected product. Its manifest is written beside the artifact under the build lock.
Each run copies that manifest into its evidence directory. `--no-build`
validates the product, binary and config hash without rewriting provenance.
With a legacy manifest, run the same command once without `--no-build` to
record a schema-2 simulator manifest at build time. `target` identifies the
simulated product's board; `config_target` identifies the device target in the
compiled configuration mirror (`unknown` for older manifests). Different values
are valid for composition tests. Neither value verifies an IDF build.

With fresh NVS, radio products that include Setup start in the first-use
wizard. `--setup-complete` seeds completion only for pending onboarding on
these products. Page review, development sessions launched with a destination
and ordinary scenarios use this flag. Passing `--navigate <app_id>` directly
to the binary bypasses the wizard for this launch without marking onboarding
complete. The `setup_phone`, `setup_local`, `setup_storage` and `setup_skip`
scenarios use fresh, pending onboarding to exercise the real transition to
Home with simulated Bluetooth and Wi-Fi events, including a full profile list.

`python3 tools/agent/mt.py sim --product minimal --scenario offline_boot`
checks cold start on Home, deferred onboarding, and offline network, weather and
music status. On a product without radio, `sim.set_wifi` accepts `disconnected`
and rejects `connected`; the development launcher keeps the session offline even
when online mode was requested. This product is a composition fixture, not a
minimum-memory firmware.

## Daily Development (Recommended Entry)

```sh
python3 sim/dev.py
```

The numeric menu keeps only the few things a human does daily: start the window
(optionally jumping straight to a page; online/offline; the real music backend
defaults to online), capture a page screenshot, reset device state, rebuild
(incremental; while a session is running it prompts that a restart is needed to
take effect). `dev.py` selects the real music backend by default; set
`SIM_MUSIC_BACKEND=fake` for the deterministic fake backend. Exit
(0 or Ctrl+C) always stops the simulator session first. The first development
session uses port 5002 and `build/sim-real/dev_nvs`, `build/sim-real/shots`,
`build/sim-real/data` for the real backend (`build/sim/...` for
`SIM_MUSIC_BACKEND=fake`); if that endpoint is busy, another invocation automatically
gets an isolated port and `build/sim/instances/<port>/` state. Set
`SIM_AGENT_PORT=N` to request a fixed port, or pass `--port N` to `simctl.py`
when driving an automatically allocated session. When there is no graphical
display environment, starting automatically falls back to headless residency.
For CI regression and review snapshots, use
`sh sim/ci/run_ci.sh [--scenario NAME]... [--log-dir DIR] [--no-build] [--jobs N] [--keep-going]`.
The Regression section documents `--no-build`, `--jobs`, and `--keep-going`.
`mt.py ui --pages ... --state NAME --no-build` targets a single state for
debugging. Add `--save-trees` to save each state's composed LVGL tree as
`*.tree.json` in the shots directory before the review scrolls the page.
Development sessions allocate distinct ports and per-instance state; CI runs
allocate per-invocation ports and private NVS/SD/data/screenshot directories.
Runs hold a build-directory lock to prevent product switches during capture. Page
reviews also allocate a private port and run directory by default; pass
`--port` explicitly only when intentionally attaching with `--no-launch` or
when a stable endpoint is needed. A networked session uses the host's real
HTTP/HTTPS; an offline headless session uses the CI clock and issues no weather
requests.

The dev entry also records the `DISPLAY`, `WAYLAND_DISPLAY`, `XDG_RUNTIME_DIR`,
and `SDL_VIDEODRIVER` values of the session at start. When you start it again
after reconnecting a remote desktop or switching graphical sessions, if the old
PID is confirmed to belong to this project and the display environment has
changed, it stops the old session automatically and restarts it in the current
environment; when the old process environment cannot be read it only warns and
never kills other processes by mistake. You can explicitly choose the SDL
backend when needed: `SDL_VIDEODRIVER=wayland python3 sim/dev.py` or
`SDL_VIDEODRIVER=x11 python3 sim/dev.py`. What the agent screenshot verifies is
the LVGL framebuffer, which is not the same as the desktop window having
rendered correctly; when the SDL window, renderer, or present step fails, see
`build/sim/dev_session.log`.

After the window starts it uses a fixed panel size and does not respond to edge
dragging; to change the display scale, start the simulator with
`--window-scale N`.

## Run

```sh
# Headless (the default path for WSL / agents / CI; falls back to dummy when
# DISPLAY is empty)
SDL_VIDEODRIVER=dummy ./build/sim/microtech_sim --headless --ci \
    --res-dir build/sim/sim_res_fs --agent-port 5002

# Window preview (needs WSLg or an X server)
./build/sim/microtech_sim --res-dir build/sim/sim_res_fs --agent-port 5002

# Smoke: run N simulator loop iterations, navigate to the given app via the
# mailbox, then exit
./build/sim/microtech_sim --headless --res-dir build/sim/sim_res_fs \
    --nvs-dir build/sim/sim_nvs --frames 60 --navigate weather \
    --out-dir build/sim/shots
```

CLI: `--headless`, `--ci`, `--res-dir <staged resource directory>`,
`--nvs-dir <NVS directory>`, `--agent-port N`, `--window-scale N`,
`--out-dir <screenshot directory>`, `--frames N`, `--navigate <app_id>`,
`--screenshot NAME`, `--brightness N`, `--key <name>,<action>`,
`--swipe x1,y1,x2,y2[,steps]`, `--ci-step N`. In CI, `--frames N` advances
33 ms per iteration; outside CI each iteration pumps events and presents; `0`
means residency. A screenshot is only produced when `--screenshot` is given
explicitly; without `--out-dir` it goes to the current directory, otherwise
into that directory. Simulated storage (the weather snapshot cache and other
runtime data files) is rooted at `SIM_DATA_DIR`, which defaults to the
relative directory `sim_data` in the process working directory, so a direct
run leaves it in the repository root. The launchers keep every artifact under
`build/`: `sim/dev.py` uses `build/sim-real/data` for the real backend
(`build/sim/data` for fake) and keeps it across restarts the
way a device keeps `/data`, while `sim/ci/run_ci.sh` and
`sim/tools/review_pages.py` give each scenario or review session its own
emptied directory, because a retained snapshot would make the next cold start
report the previous scenario's weather and break its empty-state asserts. The
agent protocol (TCP JSON-RPC, default `127.0.0.1:5002`) is documented in
`sim/tools/simctl.py`.

## Weather Integration (Live Network Data)

The HTTP data plane of a `--ci` session belongs exclusively to the script
(unregistered URLs count as offline), so weather can only be fed from
`sim/ci/fixtures/*.json` via `sim.set_weather` for deterministic regression and
**never goes online**. To see **live weather** in the simulator, use a
non-`--ci` mode (the networked session of `python3 sim/dev.py`, or a bare
`--headless` residency), and note:

- Run `sim.set_wifi {connected}` (`simctl set-wifi connected`) first so
  connectivity is ready;
- **Wait for the weather service to finish fetching**: data starts appearing at
  roughly 20 s, and location→current/alerts/hourly/daily all being fetched and
  stable as an `更新于…` ("updated at …") timestamp usually takes
  **1–2 minutes**; before that, a brief `服务降级` ("service degraded") or
  other service-state display is a fetch transition state, **not a defect** —
  do not draw conclusions from it;
- **Direct connection by default, no proxy**: a proxy changes the egress IP and
  shifts the geolocation (for example landing on an overseas city), making the
  result inconsistent with hardware or a direct connection; enable a proxy
  temporarily only when the direct connection genuinely fails;
- When there is no data for a long time, check `sim.ping`'s `network_ready`, the
  weather state, and `build/sim/dev_session.log` in that order.

The weather service measures cache age from the time it received each
dataset on the host clock (`weather_service_port_now_seconds` → `time(NULL)`).
`sim.set_time` changes the app clock used for local dates, sky phases,
hourly previews and individual warning periods. The `weather_alert_window`
scenario crosses those warning boundaries with the same dataset. Use the
`weather-service` host tests to exercise cache expiry while offline.

## Real Sources Compiled into sim

- app_manager: all app_core runtime `.c` files + app_theme
  (`app_manager_persistence.c` is not compiled, so factory reset does not clear
  persisted keys); `HOST_TEST` is not defined, and the mailbox drains on the
  LVGL worker's `lv_timer` (as on hardware).
- apps: the built-in Apps and shared UI sources selected by the product
  manifest (`products/<product>/product.cmake`, expanded by the same resolver
  as firmware and the cross-layer suite) are compiled as executable sources,
  together with `sim/cmake/app_builtin_apps.ld` (`-Wl,-T`) to preserve the
  `.app_manager_apps` link section (the registry discovers exactly the selected
  Apps; `apps_persistence.c` is used only by `main/app_runtime.c` and is not compiled
  by sim).
- middleware: mt_log, event_bus, nv_storage (file backend `sim_nvs`),
  timer_service, power/imu/weather/time/chore/onboarding/factory_reset/
  connectivity/wifi/recorder, `sd_storage_service`, and the `file_service`
  business real sources. audio, the SD board-level adapter, and device_link keep
  `ports/fakes/`; SD files really live in a host directory, a normal unmount
  neither moves nor deletes the directory, and the capacity comes from
  `statvfs` (CI can pin it). Recording commands are executed asynchronously by a
  real host worker, list queries only read the cache; the shared SD revision
  drives the rescan without restarting the recording service.
- Not compiled: `system_pm`, `ble_runtime`, `wifi_service_idf_port.c`,
  `time_service_port.c` and the real BSP sources (sim_bsp provides the three
  `bsp_hal.h` contracts and the DISPLAY|TOUCH|INPUT capability surface). From
  `main/` only `app_product_config.c` is compiled, and at runtime
  `sim/runtime/sim_runtime.c` stands in for `main/app_runtime.c`.

**Boundaries sim does not cover** (verify on hardware; host tests are no
substitute): BLE radio/pairing/GATT, Wi-Fi scan and association/RSSI, the real
audio I2S path, `system_pm` standby/deep sleep, SD FAT formatting and
mount-failure semantics, the RTC alarm, DMA/QSPI timing, the actual reboot of a
factory reset. CI reports fixed capacity fixtures for SD (8 GiB, 6 GiB free)
and Mosaico NAND (112 MiB usable and free by default).

## Real Music Backend (opt-in)

The default CMake build keeps the deterministic fake music service; `dev.py`
selects the real backend by default. To exercise the real QQ Music service and
decoder on the host, configure a separate build:

```sh
cmake -S sim -B build/sim-real -G Ninja -DSIM_MUSIC_BACKEND=real
cmake --build build/sim-real
SDL_VIDEODRIVER=dummy ./build/sim-real/microtech_sim --headless \
    --res-dir build/sim-real/sim_res_fs --nvs-dir build/sim-real/nvs \
    --agent-port 5002 --frames 0
```

This backend compiles the production `music_service.c`, `music_catalog.c`, and `music_auth.c`,
including the real QQ/WeChat HTTPS flow. It replaces the device stream
implementation with `sim/ports/sim_music_stream.c` and the JPEG cover decoder
with `sim/ports/sim_jpeg_dec.c` (stb_image): the adapter downloads the real CDN
URL with libcurl, decodes the real MP3/FLAC stream with the host
`libsndfile.so.1` (loaded with `dlopen`), and writes PCM to the simulator's fake
audio service. No speaker/I2S/ES8311/PA path is simulated.

A QR login still requires one physical phone scan. The credential is stored in
the session's NVS directory, so subsequent launches with the same `--nvs-dir`
start logged in. Use `python3 sim/tools/simctl.py music status` to inspect the
state; `music login qq`, `music refresh`, `music play_pause`, and the other
`sim.music` actions drive the real service. With the login page visible,
`music qr_save` saves the current QR/frame into the session's screenshot directory
for a phone scan; pass an explicit path to override it.
The real backend is for a non-CI
session: `--ci` deliberately makes every unregistered URL offline. The
`sim/tools/music_flow.py` driver performs the QR wait, verifies the account
profile and sidebar identity, opens the first real playlist, starts a track,
and checks pause/resume, next/previous, queue, and lyrics pages; run it as
`python3 sim/tools/music_flow.py --port 5002`. For the deterministic fake
backend, `sim/ci/scenarios/music_login_flow.json` walks logout → start-page
check → login method → QQ QR → scanned → login success → sidebar without a
phone. The device
`music_stream.c` decoder/transport path is not compiled in this mode; decode
correctness for the device path remains a hardware check.

## Known Device-Semantics Pitfalls

- The desktop LVGL build defines `LV_KCONFIG_IGNORE`, so the
  `CONFIG_LV_USE_CLIB_* → LV_USE_STDLIB_*` mapping in `lv_conf_kconfig.h` is
  compiled out: `lv_conf.h` must directly set
  `LV_USE_STDLIB_MALLOC/STRING/SPRINTF = LV_STDLIB_CLIB`.
- The LVGL worker must be created through sim's
  `xTaskCreatePinnedToCore("lvgl", ...)`: the mailbox captures the worker
  identity with `xTaskGetCurrentTaskHandle()`.

## Resource Pipeline

`sim/cmake/resources.cmake` includes the shared
`cmake/mt_app_resources.cmake` (the same rule the firmware uses) and the two
manifest files `layers/apps/resource_manifest.cmake` and
`app_theme/resource_manifest.cmake`. The shared build resolves each SVG's
native dimensions for the selected panel before rasterization. The pinned
`managed_components/lvgl__lvgl/scripts/LVGLImage.py` converter produces
uncompressed `RGB565A8` images or `RGB565` for declared opaque backgrounds.
The build stages them in `build/sim/sim_res_fs/`
and generates `sim_res_meta.h` with `gen_res_meta.py` (file count + an mmap
checksum using the same algorithm as `spiffs_assets_gen.py`). Cross-check
consistency with the device:

```sh
# Only when the simulator and device build select the same product.
diff -rq build/sim/sim_res_fs build/esp-idf/main/app_res_fs   # byte-identical
python3 sim/cmake/gen_res_meta.py \
    --assets-dir build/sim/sim_res_fs --output /tmp/meta.h \
    --check-res-bin build/mmap_build/app_res_fs/res/res.bin   # checksum parity
```

## Kconfig Auto-Sync and Configuration Drift Prevention

`SIM_FIRMWARE_BUILD` selects the firmware build directory, defaulting to
the root `build/`. The simulator matrix and explicit product commands prefer
the product's successful isolated IDF build when available. Its CMake cache
identifies the project supplying `managed_components`. Configuration checks
and staged resource comparisons use that same build.

On each configure, `sim/cmake/gen_sdkconfig.py` copies the firmware macros
from `config/sdkconfig.h` into the simulator's `gen_inc/sdkconfig.h`. CMake
tracks the firmware header, cache, selected configuration and `sdkconfig.defaults`.
It reads `SDKCONFIG` from the firmware's `CMakeCache.txt`, falling back to the
project's `sdkconfig` when the entry is absent. An explicit target build
therefore checks its own `build/sdkconfig.<target>`. The generator compares
source-referenced `CONFIG_*` and all `CONFIG_LV_*` values with the firmware
header. A mismatch stops configuration, lists only key names and points to
`idf.py build`. The generated header and simulator binary can contain private
weather settings and stay local.

```sh
python3 sim/ci/check_lv_conf.py   # lv_conf.h ↔ generated mirror ↔ defaults ↔ device autoconf
```

The simulator checks the LVGL profile against its generated mirror, the
defaults and the device configuration. `check_lv_conf.py` checks that
`LV_USE_FREETYPE` and `LV_FREETYPE_USE_LVGL_PORT` are both disabled. The same check
covers canvas, snapshot, image and filesystem options.

## Agent Bridge

Without `--sd-dir`, every start creates a private `mt-sd-XXXXXX` sandbox
under an absolute `TMPDIR` (otherwise `/tmp`),
and only sandboxes owned by that instance may be simulated-formatted. An
explicit `--sd-dir DIR` can still be browsed, recorded to, and deleted from, but
format returns unsupported. The
recording full-path budget is 192 bytes (including NUL), and the file manager
full backend-path budget is 1024 bytes.

`SIM_MOSAICO_NAND=uninitialized` prevents the normal NAND mount. Simulated
initialization through the Settings confirmation is available only in an owned
temporary backing directory (`--sd-dir` omitted); an explicit `--sd-dir` is
never formatted. The uninitialized sandbox contains `REC_original.wav` to
check data preservation. Mosaico rejects direct `sim.sd` format requests.
`SIM_MOSAICO_NAND=low_space` reports 16 MiB free to exercise the recorder's
4:21 limit. These simulated capacities do not enforce a filesystem quota.

`SIM_BATTERY_HISTORY=demo` seeds seven days of dated history in an empty
battery store. Use `SIM_BATTERY_HISTORY=offline` for an earlier undated
recording. The Mosaico simulator uses a 65 mAh design capacity and a
75 mAh initial full charge capacity. It rounds remaining capacity to the
nearest mAh, so 82% gives 62 mAh. `SIM_BATTERY_PROFILE=default` simulates the unmatched 3000 mAh
factory gauge. The scenario runner uses a separate data directory for each
scenario.

```sh
python3 tools/agent/mt.py sim --product mosaico_reference --scenario battery_history
python3 tools/agent/mt.py sim --product mosaico_reference --scenario battery_capacity --scenario battery_default_profile
```

The `album` action of `sim.sd` seeds 24 DCIM files, including a damaged
image, for the Album scenarios and page review.

Supported `sim.sd` mount/umount/format actions go through the real file worker and maintain the
generation bound at request submission. fail_mount/fail_format/fail_space inject
failures; fault reports a medium failure for recovery verification. The fixture
creates bounded Chinese directories and multi-page long-name files inside the
volume for UI review; write/clear hold MAINTENANCE when modifying the recording
directory and publish an SD revision, and are refused while a recording is in
progress.

`--agent-port N` (default 5002, bound to 127.0.0.1 only). The protocol is
line-delimited JSON-RPC:
`{"id":1,"method":"sim.ping","params":{...}}` →
`{"id":1,"ok":true,"result":{...}}`.

Methods: `sim.ping`, `sim.step {ms}` (multiples of 33, CI only), `sim.wait_idle
{timeout_ms}` (frame hash unchanged for 2 consecutive steps +
`lv_anim_count_running()==0`; returns a top-level `error` while paused),
`sim.screenshot {name,wait_idle}`, `sim.tree {include_layers?}` (absolute
coordinates + computed `LV_PART_MAIN` style + type value + image semantic ID;
with `include_layers:true` the `overlays` array contains the top and sys layers
in draw order. Each layer's `covers_screen` flag records whether LVGL found an
object that fully covers the viewport. The task switcher lives on the sys layer), `sim.find {query,limit?,
include_layers?,visible_only?}` (flat field query; returns only matching
shallow nodes, `total`, and `truncated`), `sim.inspect {layer?,path,depth?,
max_nodes?}` (one path subtree), `sim.hit_test {x,y}` (topmost touch target),
`sim.query_geometry {x,y}` or `{layer,path}` (coords, content coords, click
area, scroll and overflow state), `sim.touch {action,x,y}`,
`sim.key {button,action}` (press/release/click; this and
`--key <name>,<action>` use `ai` (F1) and `boot` (F2) on Mosaico,
`boot` (F1) and `power` (F2) on S3/P4. Holding for 1000 ms of LVGL
time emits one long press and suppresses the release click),
`sim.screen_off` (requests display off, then AI or BOOT wakes the display on Mosaico),
`sim.navigate {app}` (posts to
the mailbox, does not block), `sim.apps` (the registered App list plus
`active_page`, `page_stack_valid`, `page_stack_transitioning`,
`page_stack_stable`, and the complete retained `music_pages` stack; normal mode
queries the UI worker synchronously, while CI refreshes a UI-worker capture
after each step and idle wait so step gating never blocks the RPC; `page_stack_stable`
is true only when the snapshot is valid and no transition or recovery is running),
`sim.set_time {epoch,trust_time?}`
(always returns `time_quality`; setting `trust_time:true` also marks the app
clock as manually trusted, while the default only changes deterministic test
time), `sim.set_power {voltage?,pct?,charging?,vbus?,full?,available?,current_ma?,eta_minutes?,gauge_mask?}`
(requires `voltage` in 0..65535 mV or `pct` in -1..100 unless
`available:false` simulates read failure. An absent or -1 percentage
indicates no cell in the battery service. `charging`, `vbus` and `full` default
to false, `available` to true. Mosaico accepts signed 16-bit `current_ma`
with positive values into the cell, `eta_minutes` in 0..65534 with 0 for no
estimate, and `gauge_mask` in 0..1023 by `power_gauge_metric_t`. By default
current is 0 mA at full, +63 mA while charging, 0 mA on idle external power
or -86 mA otherwise. ETA defaults to 22 minutes while charging and 36
while discharging. All gauge fields start enabled),
`sim.set_wifi {state,phone?}` (connected/disconnected, updates the Wi-Fi route
and weather generation. Set `phone:true` to model an available phone relay.
Wi-Fi takes priority when connected. With disconnected Wi-Fi, a preceding
`sim.set_time` supplies UTC for phone clock sync. In CI a Wi-Fi connection with
invalid clock quality uses the simulated wall clock as manual time for synthetic
HTTPS fixtures),
`sim.camera {mode?}` (sets the fake camera mode to `normal`, `missing`,
`start_failed`, `interrupted`, or `starting` and returns `mode`, `active`,
`borrowed`, `frames` (cumulative), `session_frames` (borrowed in the current
session, reset on start/stop, unchanged by mode switches), `starts` (failed
attempts counted, idempotent restarts not counted), `stops` (successful stops
only). Scenario `camera` steps also assert `active`/`borrowed`/`min_frames`/
`min_session_frames`/`starts`/`stops`. Run
`python3 tools/agent/mt.py sim --product p4_reference --scenario camera_preview`
for the P4 lifecycle or
`python3 tools/agent/mt.py sim --product mosaico_reference --scenario camera_module`
for the square viewfinder, recovery, mirroring, flash and Album handoff.
The Mosaico fake brightens one generated frame to simulate flash),
`sim.set_imu {pitch,roll}`
(degrees), `sim.set_compass {mode,heading?}` (Mosaico only),
`sim.set_weather {endpoint,status,body,retry_after_seconds?,refresh?}`
(loads the sim_http script table, emits `Retry-After` when the bounded seconds
value is nonzero, then requests a refresh unless `refresh` is false; the CLI
exposes the same fields as `--status`, `--retry-after`, and `--no-refresh`),
`sim.pause {enabled}`,
`sim.music {action}` (`status`, `login`, `cancel_login`, `logout`, `refresh`,
`play_pause`, `next`, `prev`, `stop`, `set_mode`; fake builds also accept
`fixture {name}` to atomically install a deterministic Music state, plus
`scan` and `confirm` to move a fake QR session through scanned and logged-in),
while the
opt-in real backend accepts `play_url` and `stream_status` for decoder bring-up,
`sim.set_wifi_profile {ssid, password?}` (saves one network through the
production `connectivity_manager_request_save_profile`, so UI review can build a
multi-network list without BLE provisioning; a missing password saves an open
network), `sim.start_wifi_sweep {ssid?, power_on?}` (uses the production
manager: `ssid` targets only a named saved network; without it, `power_on: true`
uses the user switch, otherwise it starts a single saved-network cycle),
`sim.complete_wifi_connection {ssid}` (submits association and IPv4 events for
the matching connection and waits for the manager to report `10.0.0.1`),
`sim.set_wifi_scan {records, request?, trigger?, wait_scan?, status?}`
(loads
port scan records; `trigger` injects a real SCAN_DONE, `wait_scan` polls the
port scan window to ensure the event lands mid-scan, `request` first issues one
scan through connectivity_manager), `sim.sd {action:
mount|umount|write|clear|list|svc, name?, seconds?}` (mount/unmount a host
directory volume, synthesize a silent WAV, clear, list the
directory, read the recorder service cache index and generation; `svc` also
returns the target path list, operation_id/pending/last_error, the current
storage, and the generation/revision of the published index, for checking
asynchronous final states and same-path replacement protection),
`sim.nvs {action: get|set|get_u8|set_u8|erase, key, value?}` (real
nv_storage access: the string verbs use the string API and `_u8` the scalar
u8 API),
`sim.connectivity` (connectivity_manager and wifi_service state, scan cache
snapshot, and the fallback cursor as `attempt_index`/`attempt_total`),
`sim.switcher {get?|action?}` (task switcher
visibility/display/clear), `sim.control_center {get?|action: show|hide}`
(control center visibility/open/close; the top pull-down gesture can also be
reproduced with `sim.touch` `down`/`move`/`up` or the `--swipe` CLI option),
`sim.set_bluetooth
{available?,enabled?,bound?,active?,client_connected?,window_remaining_ms?,
authenticated?,control_ready?,recovery_pending?,fast_reconnect?,activity_flags?,repair_needed?,headset?}`,
`sim.offer_pairing {token?,passkey?}`, `sim.exit`. Client:
`python3 sim/tools/simctl.py <command>`; the query client also accepts
`simctl find`, `simctl inspect`, `simctl hit-test`, and `simctl query-geometry`.

On Mosaico, `sim.set_bluetooth` accepts `headset` values `idle`, `scanning`,
`empty`, `found`, `connecting`, `connected`, `unsaved`, `reconnecting`, `failed`,
`forget_failed`, `scan_failed`, `media_failed`, `cleanup` and `disabled`.
The `unsaved` peer stays connected across scans after
a failed history write. Use `repair_needed` with an unbound phone to show the upgrade hint.
The [headset scenario](ci/scenarios/mosaico_reference/headset.json) exercises
settings navigation and controls with simulated peers.

`sim.set_compass` simulates the paired Mosaico magnetometers. `heading` is
clockwise in degrees, defaults to 0 when omitted, and must be in `[0,360)`.
The CLI command is `python3 sim/tools/simctl.py set-compass <mode> [heading_deg]`.
`normal` and `single` use the pitch and roll set by `sim.set_imu`. `single`
disables the second magnetometer. `missing`, `imu_missing`, `strong`, and
`conflict` exercise sensor outages, interference, and sensor disagreement.
`motion` simulates rapid rotation and acceleration during handling.
`default` restores static diagnostic readings. To exercise the real calibration
and save code, select `normal` before opening “指南针” and tap “开始校准”. While
calibration is active, run
`python3 sim/tools/simctl.py set-compass sweep 45`. The sweep rotates through
all six faces over 72 magnetometer polls (about seven seconds), then returns
to `normal` with a heading of 45°. The `faces` mode supplies one pose per
face and holds the last pose to exercise incomplete sampling. The `stuck`
mode follows the sweep with the second sensor's Z axis fixed at zero to
exercise single-sensor calibration. The `overflow` mode simulates raw overflow
on the second sensor. Switch back to `normal` to resume paired sampling.
The `rear_overflow` sweep overloads the second sensor only when the screen
faces down to exercise the recovery window and single-sensor fallback.

For a bound phone, setting `client_connected` to true defaults both
`authenticated` and `control_ready` to true. Set either explicitly to false
to exercise verification or the wait for app readiness. `recovery_pending`
clears both facts. `fast_reconnect` applies while disconnected outside the
pairing window. Activity bits 1, 2, 4 and 8 represent file, network,
playback and diagnostics.

`sim.ping` returns `network_ready`, `weather_state`, `weather_failure`,
`weather_generation` and `weather_result` when initialized, `active_app`, `ci`,
`frames`, and `paused`, plus `agent_api_version`, `product`,
`target`, `panel {width,height}`, `pid` (host process ID when available), and
`music_backend`. In CI sessions and while
paused, `active_app` is always `null` (a lifecycle query blocks through the
mailbox); use `sim.tree`/`sim.find`/`sim.switcher` to determine the current page
instead. `simctl` fails fast when it cannot connect and suggests starting
`python3 sim/dev.py`; on a port conflict, stop the development session before
running CI. When a real networked request fails, check `network_ready`, the
weather state, and `build/sim/dev_session.log` first.

Failure responses use a top-level `error` and carry no `result`; success
responses use `result`. `sim.wait_idle` returns `error: "adapter paused"` while
paused; `sim.screenshot` waits for stability by default first, and a paused
frame requires an explicit `wait_idle:false`.

## Control Tree

`sim_agent_tree.c` walks `lv_screen_active()` while holding the lock. Node
fields:

| Field | Content |
| --- | --- |
| `type` | the name of the `lv_obj_class` (e.g. `lv_label`) |
| `coords` | absolute screen coordinates `x,y,w,h` |
| `flags` | `visible` / `hidden` / `clickable` / `scrollable` / `floating` / `overflow_visible` |
| `state` | `pressed` / `checked` / `focused` / `disabled` |
| `styles` | `LV_PART_MAIN` color, opacity, border color/width/opacity, radius, padding, row/column gap, line height, `ext_click_pad`, and `ext_draw_size` when overflow is visible |
| `children` | child node array |

Labels additionally provide `long_mode` (`0 WRAP / 1 DOTS / 2 SCROLL / 3
SCROLL_CIRCULAR / 4 CLIP`), `max_lines`, `line_space`, `content_h`,
`lines_complete`, and `lines`. `content_h` is the text-available height after
subtracting LVGL style spacing. `lines` is split by rendering result, with
elements of `{"text", "w"}`: `text` is that line's source text and `w` is that
line's pixel width. The bridge exports up to 128 lines per label. Exceeding
this limit or failing to allocate memory leaves `lines_complete` set to `false`.
The source text is independent of the line export. `lines_complete: true`
means the line array is complete; an empty label corresponds to `lines: []` and
`true`. `text` is still the original non-auto-wrapped text; under DOTS mode the
trailing `...` that LVGL already replaced in place appears in both `text` and
`lines` (this is the basis for detecting truncation). Images provide
`image_semantic_id`. For built-in images this is the base ID. `image_variant`
identifies the selected export. `image_width` and `image_height` describe the
source in pixels. Both `image_scale_x` and `image_scale_y` are 256 at native
size. Sliders, bars and arcs provide `value`/`min`/`max`. Switches and checkboxes
provide `checked`. Dropdowns and rollers provide `selected`. A scenario's
`tree_assert.contains` and `tree_assert.absent` do superset matching against
node fields, requiring at least one matching node or no matching node
respectively.

`sim.find` accepts the same flat keys limited to `type`, `text`, `app_id`,
`coords.x/y/w/h`, `flags.visible/hidden/clickable/scrollable/floating`, and
`state.pressed/checked/focused/disabled`; numeric values may use `{min,max}`.
It returns `matches: [{layer, path, node}]`, `total`, and `truncated`. An empty
query is rejected; use `sim.tree` when the whole tree is genuinely needed.
`sim.inspect` resolves `layer` (`screen`, `top`, `sys`, `bottom`) plus `path` (child
indices) and returns a bounded subtree; `depth:0` returns only the node summary.
Paths are stable only for the current frame.

`sim.hit_test` follows the display input order (`sys`, `top`, `screen`, `bottom`) and
returns the topmost touch target plus its path. `sim.query_geometry` returns
`{found, layer, path, geometry}`; `geometry` contains absolute `coords`,
`content`, `click_area`, `scroll`, `ext_click_pad`, and `overflow_visible`. It
accepts either a point or a `layer`/`path`.
In a scenario, `assert_result` accepts an `expect_fields` map with dotted
paths such as `geometry.click_area.w`. Each value can be an exact match or
a numeric range with `min` or `max`.

Lock discipline: tree/screenshot/hash hold `esp_lv_adapter_lock` read-only/copy;
step/navigate take no lock; touch/key only write atomic state. `pause` completes
the worker/flush fence before returning; `wait_idle` does not advance the tick
while paused. A CI session stays resident until `sim.exit` or a signal.

## Regression (sim/ci/run_ci.sh)

```sh
sim/ci/run_ci.sh                    # port preflight + check_lv_conf + build + staged parity + all scenarios
sim/ci/run_ci.sh --scenario smoke_pages
                                    # one scenario; repeat --scenario for more
sim/ci/run_ci.sh --no-build --scenario smoke_pages
                                    # reuse the verified build/sim
sim/ci/run_ci.sh --no-build --jobs 4
                                    # run up to four scenarios concurrently
SIM_PRODUCT=p4_reference sim/ci/run_ci.sh --scenario p4_smoke
                                    # P4 product-neutral smoke
sim/ci/run_ci.sh build/sim          # build a custom simulator directory
```

`--log-dir DIR` keeps per-scenario simulator logs, JSON reports, and review
snapshots under `DIR` (default `build/agent/sim/<timestamp>-<pid>`). The build
step uses Ninja's quiet mode, so progress lines are omitted while diagnostics
remain. `mt.py sim` wraps the same entry point and prints only scenario failures
plus the log directory.

Fast-loop options: `--no-build` reuses the verified `build/sim`; `--jobs N`
runs up to eight scenarios concurrently; `--keep-going` continues after
read-only assertion failures for diagnosis, stopping before a side-effect step.
The default remains serial and fail-fast. With `--jobs`,
a hard failure prevents queued scenarios from starting, while already-running
scenarios finish. `mt.py sim --no-build` validates the cached `build/sim`
against `SIM_PRODUCT` (default `mosaico_reference`); set `SIM_PRODUCT` to reuse a
non-default product build.

**Scenario screenshots are review artifacts**: screenshots are copied under
`$LOG_DIR/snapshots_<scenario>/`; only tree and behavior assertions can fail a
scenario. `review_pages.py` independently owns the page state matrix, geometry
lint, and full-page snapshot capture; it never compares PNGs against a stored
baseline. A state can use `expect_absent` to assert that an erroneous success
prompt or a stale directory row is absent; recording states combine the final
state and target path list of `sim.sd svc` to validate that a same-path replaced
file is still in the index. A state with an intentionally infinite widget
animation (for example a buffering spinner) can set `"animated": true`; the
harness samples two fixed frames instead of waiting for
`lv_anim_count_running()` to reach zero.

**tree_assert convention**: the scenario text assertions represent the current
firmware UI snapshot. During GUI adjustment a `run_ci.sh` FAIL is a regression
signal — update the scenario assertions in the same commit for intentional
changes; an unexpected change means the gate is working.

**Full-page snapshots.** When a page scrolls to the screen edge,
`review_pages.py` uses `sim.touch` drags and the `scroll.top` and
`scroll.bottom` values in `sim.tree` to assemble a full-page image.
The snapshot width matches the panel. Its height is the viewport height
plus the reachable scroll distance. The first screen shows the top of the
page, including any heading that scrolls with the content. The panel is
368 × 448 on S3, 320 × 480 on P4, and 480 × 480 on Mosaico. An inset list inside an ordinary
page, or a page whose remaining travel is below the drag threshold
(`MIN_REACHABLE_TRAVEL`) at the top, produces a single frame.

Overlay surfaces are reviewed in their composed system-layer tree. An inset,
scrollable overlay such as the control center is stitched between its static
upper and lower screen chrome and produces an image taller than the viewport; a
full-screen modal without a scrollable content page remains a single frame.
The panel's rounded edge is kept only at the true top and bottom of that image:
intermediate stripes discard the edge band and repaint those rows from the next
stripe, so no seam cuts through a control row. Review lint also walks
system-layer overlays, so disabled controls and text in an overlay are checked
in the state where that overlay is actually visible.
`_walk_on_screen` skips hidden subtrees and includes rows below the fold.
Snapshots, `single_line` and `expect_visible` cover that content.
`expect_image` and `expect_absent_image` check for the presence and absence
of semantic image IDs across the same rows.

For the initial viewport, `expect_rows` takes groups of exact label texts.
Each group must occur together in one visible `lv_button`. For example,
`"expect_rows": [["蓝牙", "未绑定"]]` checks the state on the Bluetooth row.
`expect_modal` takes exact label texts visible on the topmost full-screen
modal surface. When a modal is open, both checks ignore the page behind it.
Use a `tree_assert` command in the `seed` steps to check an intermediate state.

Label display rules read the rendering structure from `sim.tree` directly
(`long_mode`, `lines`) rather than the raw string: `single_line` requires
`len(lines) == 1`; WRAP text whose required line height exceeds `content_h + 2`
reports `clipped text`, and missing or incomplete line evidence reports a lint
error. A WRAP label edge that cannot be exposed within the available
horizontal or vertical scroll travel reports `clipped by parent`. Each
edge can be reached separately. The check accounts for floating children
and overflow drawing margins. Text ending in `...` reports `truncated text` (a state
can allow it with an `allow_truncation` prefix); a multi-line paragraph matched
by
`balanced_prose` must not have fewer than 3 clusters on its last line, and must
not start a line with a closing punctuation mark or end a line with an opening
one.

The states of the same page share one sim session, and `set_*` state persists
across states (for example the Wi-Fi scan list is not cleared by switching to
 the next state), so every state must be self-sufficient: the `home/root` control
 center state explicitly does `set_bluetooth {enabled:false}` so that the
 Bluetooth tile does not depend on a `bound` value left over from a previous
 state. Host-side note seeding (`seed_notes`, `notes_block`, `notes_root_block`)
 writes under the simulator data root; pass `--data-dir PATH` or set
 `SIM_DATA_DIR` to match the session, including when `review_pages.py
 --no-launch` attaches to an external simulator.

`mt.py ui --jobs 4 --save-trees` reviews up to four pages concurrently.
The generated `mt_product_profile.h` selects the available Apps before
the harness applies product-specific page skips and state expectations.
`review_pages.py` also accepts `--jobs` from 1 (default) to 8. Parallel workers
use automatic loopback ports, private storage and the original state order
within each page. They publish screenshots and trees in one shots directory
and merge results in spec order. Use one worker for a fixed port,
`--no-launch`, `--data-dir` or `--keep-sim`.

When `review_pages.py` launches sim itself, each
page uses an independent process (independent NVS and SD directories) and
rebuilds the folder fixture after starting. Otherwise a page that ends with a
`faulted`/`unmounted` medium would be inherited by the next page, and the
snapshot would no longer describe its own page. The cost is one cold start per
 page. When driving an external sim with `--no-launch`, a single session is kept
 and this isolation is not applied; pass `--data-dir PATH` (or set
 `SIM_DATA_DIR`) when the external session needs host-side notes seeding. That
 mode must also identify the reviewed
 binary: pass `--build-context PATH` (it may describe a build other than the
 selected `--build` directory), keep the matching `build-context.json` in the
 selected `--build` directory, or let the harness observe runtime identity from
 `--build` without recording Git build provenance. The live process is checked
against the manifest artifact hash through the `sim.ping` pid when the platform
exposes `/proc/<pid>/exe`; otherwise the check falls back to the live
product/target/panel identity. If the manifest declares a `config_target`, the
live value must match; when an older simulator omits it, a matching live binary
hash is required instead. The external simulator must be started with
`--ci`; the review harness verifies this before driving any page.
Each owned session uses a short temporary directory for SD, NVS and data.
The SD mount and weather cache paths must fit 64 and 128 bytes respectively.
Parallel workers keep simulator logs for failed pages in the shots directory.
Connecting to an existing session requires an explicit `--no-launch` and `--port`.

Every scenario gets an independent sim process and NVS directory, matching the
resident-app policy of a cold start. Scenarios live in `sim/ci/scenarios/`;
`run_ci.sh` walks that directory, so it is the only manifest. They cover the
built-in Apps, Home shortcuts and navigation, timers, weather, PM/scroll/
recorder lifecycle, Flybirds, Music, charging, control center, storage, and the
agent and acceptance contracts. Tree assertions are the primary gate.

Scenario steps accept `by_product`; its shallow fields override the step only
for the matching simulator product, and product-specific scenarios override
shared ones.

The scenario runner accepts `weather_fixture` with a `files` map from endpoint
names to fixture paths, including `current`. It installs all responses,
connects Wi-Fi, requests a refresh and waits for a newer generation with the
expected result. `wait_weather` checks the current generation, including a
cached response after rate limiting. Both steps accept `expect` values
`ready` (default), `degraded` or `rate_limited` and default to a 10 s timeout.
`wait_pm` polls `sim.pm` for `pm_state` while stepping the UI, with a 3 s
default timeout. Each wait accepts `timeout_ms` within the scenario budget.

`tap_image` selects an image by its hexadecimal `semantic` ID. `tap_text`
and `long_press_text` match exact text. These actions skip hidden and disabled
branches, find a clickable ancestor and scroll its viewport if the target
is clipped. The runner checks the layer, path, widget type and bounds from
`sim.hit_test` before each gesture. A tap must hit the requested control and
a scroll must start inside the owning viewport's subtree.
`include_layers: true` searches system overlays from front to back before
the page. Titles and top controls are searchable by default.
`index` is zero-based among visible matches. Image actions default to the
first match and text actions to the last. `tree_assert` can use
`fullscreen: true` with `contains` to verify exact panel bounds.
`center_x: true` checks horizontal centering using `coords.w`.
`bottom_margin` checks the bottom gap in pixels, using either `coords.y`
or `coords.h` from `contains` to derive the other dimension.

`touch_guard.json` checks slow drags, reversals and tap tolerance.
`control_center.json` checks entry taps, cancellation and fine and fast
adjustment. `all_apps.json` includes the S3 standby confirmation. Music
scenarios exercise the three transport icons and page through long lists.
`python3 sim/tools/notes_restart_test.py --build build/sim` checks persistence
across a simulator restart using the selected build.

The `flybirds_restart_regression` action in `flybirds.json` only scores 1
through the live tree and the touch closed loop, then verifies that reopening
the HUD
shows 0, a second zero-score settlement, and a high score of 1; no seed or
production cheat entry is set. HUD/settlement values are limited to their own
visible container, and numbers under a hidden ancestor do not participate in
assertions. Scoring advances at most 360 frames of 33 ms, and each settlement
waits at most 120 frames; an RPC error, an early death, or a timeout fails
outright. In-field touch points avoid the system left-edge back gesture zone,
and a short tap does not additionally fast-forward one second; the settlement
screenshot waits for the card fade-in to finish.

Determinism relies on frozen data: the scenario's first step is
`set_time/set_power/set_imu/set_wifi`, and the UI stability criterion is the
frame hash unchanged for two consecutive steps + `lv_anim_count_running()==0`.

TSan (WSL2 requires `setarch -R`, same as
app_core/tests/host/README.md):

```sh
cmake -S sim -B build/sim-tsan -G Ninja -DSIM_SANITIZER=thread
cmake --build build/sim-tsan
setarch $(uname -m) -R build/sim-tsan/microtech_sim --headless --ci \
    --res-dir build/sim/sim_res_fs --nvs-dir /tmp/sim-tsan-nvs &
python3 sim/tools/run_scenarios.py sim/ci/scenarios/all_apps.json
```

## PM Policy and Known Environment Characteristics

- **Default timeouts.** After startup commit, `sim_runtime_boot` selects
  the always-on profile. PM uses wall time even when `--ci` freezes LVGL
  ticks. `sim.pm` can set the screen-off and standby delays.
- **Touch activity.** The LVGL worker delivers the registered touch interrupt
  when it consumes a new press or pressed movement. Repeated reads of a held
  point and unpressed pointer motion leave the inactivity timer alone.
- **Sleep and wake.** `pm_lifecycle.json` checks a short screen-off timeout,
  a black frame and wake by power click.
- **WSL mirrored networking**: connecting to the agent port before boot finishes
  yields a silent SYN timeout instead of RST-refused (a characteristic of
  mirrored's shared localhost routing, not a sim defect); `dev.py` already waits
  60s for readiness, and for manual debugging check the listener first with
  `ss -tln | grep 5002`.
- Exit paths: closing the window, `sim.exit`, and SIGTERM all set the exit flag;
  `dev.py` additionally has a PID kill backstop.

## Threading and Pixel Model

- The LVGL worker owns `lv_timer_handler` exclusively, the main thread pumps
  SDL, and the agent thread only follows the lock discipline table;
- The only pixel path: flush_cb → `custom_draw_bitmap` →
  `esp_lcd_panel_draw_bitmap` (sim_bsp blits into the panel-sized RGB565 FB:
  368×448 on S3, 320×480 on P4, 480×480 on Mosaico) →
  synchronous `lv_display_flush_ready`;
- The host must not use `lv_draw_sw_rgb565_swap` (the on-device swap only serves
  QSPI panel endianness).

## Directory

`apps/` entry; `bsp/` simulated board; `runtime/` assembly; `ports/` shims and
service ports; `agent/` TCP bridge; `ci/` checks and scenarios; `cmake/`
resource pipeline and link scripts; `tools/` simctl, scenario runner, and review
harness; `stubs/` platform stubs and the CONFIG mirror.
