---
name: lvgl-integration
description: Review MicroTech display registration, draw submission, flush completion, suspend/resume and transition ownership across the LVGL adapter, App Manager and BSP.
---

# Change the Display Pipeline

Read the selected target's dependency lock and the adapter API at that version. Trace the registration and draw callback in `layers/app_manager/app_core/src/app_manager_lvgl_adapter.c`, then follow the selected BSP backend. The layer READMEs own supported configurations and tuning values.

1. **Identify the owner.** Keep one LVGL scheduler, tick source, registered display and completion path. Put transition and input policy in App Manager. Route panel IO, touch, power and reset through the BSP. Use `esp32` for electrical or DMA capability decisions.
2. **Trace a flush through completion.** Submit the bitmap through the registered panel path and propagate its return status. Leave flush-ready notification to the adapter. Check success, rejected submission and late completion. Each flush must release its buffer exactly once, after the final consumer is done.
3. **Trace a power or transition boundary.** Close admission and drain in-flight transfers before suspending hardware, replacing callbacks or releasing buffers. On resume, restore dependencies in order and expose the first complete frame before enabling interactions that rely on it. Cover an interrupted or failed transition and a subsequent retry.
4. **Choose evidence for the claim.** Use the owning host tests for callback order, failures and resource release. Measure frame timing, tearing, touch latency or DMA behavior on the selected hardware when that evidence is available. Report the target, scenario and unmeasured behavior. General verification scope follows `doc/verification.md`.

## Measure a transition

Use `python3 tools/agent/mt.py build idf --display-diagnostics` for a development image with periodic FPS and heap logs. Compare the `display` fields in `device status --json` for both images. See `doc/agent-workflow.md` for overlay selection and `device-operations` for flashing and identity checks.

For a scripted run, bracket the workload with the benchmark API in `app_manager_display_diagnostics.h`. After each synchronous navigation, call `app_manager_display_diagnostics_wait_for_presentation()` from a task outside the UI worker. Record completed transitions, fallbacks, final-submit intervals, sampling errors and the largest internal DMA block. Compute active FPS from active frames and active duration. The periodic FPS sample includes idle time and may miss a busy LVGL lock.

Label heap minima by measurement window. Periodic samples can miss short allocations. For a dedicated device run, read `heap_caps_get_minimum_free_size()` between `heap_caps_monitor_local_minimum_free_size_start()` and `heap_caps_monitor_local_minimum_free_size_stop()`. ESP-IDF sums per-region low-water marks, which can occur at different times.
