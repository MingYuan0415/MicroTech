---
name: lvgl-integration
description: Trace LVGL display ownership, draw submission, flush completion and suspend or transition boundaries across App Manager and the BSP.
---

# Trace one frame

Start at [adapter registration](../../../layers/app_manager/app_core/src/app_manager_lvgl_adapter.c)
and follow the selected backend. Check the adapter API against the target
lock. Use ESP Docs for unresolved vendor behavior and `esp32` for electrical
or DMA constraints.

- Trace scheduler, tick and display ownership. Follow one bitmap from
  submission to the last consumer. Check rejection and late completion.
  The adapter must release the buffer exactly once through flush-ready.
- At suspend or callback replacement, close admission and drain in-flight
  transfers. Trace an interrupted transition through retry to the first
  complete frame and restored input.

## Measure the right interval

Use the [benchmark API](../../../layers/app_manager/app_core/include/app_manager_display_diagnostics.h)
and [diagnostic build options](../../../doc/agent-workflow.md#commands).
Separate navigation latency from final submit. Wait for animated presentation
outside the UI worker. Immediate loads need a panel trace.

Compare active frames over active time. Check cancellations, fallbacks,
submission and sampling errors before interpreting FPS. State the heap
sampling window and largest usable DMA block. Periodic samples can miss
short allocations. Host tests establish ordering and recovery. Use
`device-operations` for measured timing, tearing and latency.
