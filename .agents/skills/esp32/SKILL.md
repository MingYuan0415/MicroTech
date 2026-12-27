---
name: esp32
description: Review board-specific electrical and physical constraints for MicroTech BSP changes to pins, buses, memory, power or wake behavior.
---

# Trace a board change

Resolve the board, product and silicon revision from build or device
evidence. Follow [board registration](../../../layers/bsp/boards.cmake)
to the backend and its `docs/documents.yaml`. For vendor questions use
ESP Docs at the locked version or ESP Engineering for schematic review
when available. Match the actual schematic revision and sheet.

Trace the affected path to its runtime owner. Pick the boundary where a
board-specific failure could occur.

- At reset, compare external drive and strap sampling before firmware
  configures the line. Include expander startup and inactive peripherals.
- For shared buses and radios follow rail, reset, host and chip-select
  ownership through a failed start and retry.
- For flash or DMA check the complete call path, including stack placement
  while cache access changes. For sleep, follow the wake signal through
  the actual powered domains and the first restored frame.

Report the affected owner, evidence and remaining physical checks. Use
[configuration governance](../../../doc/configuration-governance.md) for
manifest changes, `lvgl-integration` for flush ownership and
[`device-operations`](../device-operations/SKILL.md) for hardware checks.
