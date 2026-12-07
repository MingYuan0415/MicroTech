---
name: esp32
description: Review MicroTech BSP changes to pins, strapping, buses, memory, radio ownership, power and wake behavior for the selected board and silicon revision. Use for electrical and physical capability decisions.
---

# Review a Board Change

1. Identify the selected board, product and SoC revision from the build or supplied device evidence. Locate its `board.cmake` through `layers/bsp/boards.cmake`. Use the selected backend and `layers/bsp/README.md` for the board contract. Product selection and configuration changes follow `doc/configuration-governance.md`.
2. Trace the affected signal from the schematic to the pin mux, driver and runtime owner. Use the board's `docs/documents.yaml` to find the matching schematic, errata, SoC capability definitions and peripheral datasheet. Record the document revision and sheet for electrical decisions. Keep cached vendor documents under `layers/bsp/docs-local/<board>/` according to their redistribution terms.
3. Check the constraints that the change actually touches:

| Change | Questions to answer |
| --- | --- |
| Pin, key or interrupt | What drives the line at power-on and reset? Check strap sampling, pulls, polarity, expander vs native GPIO, interrupt context and other users. |
| Shared bus or radio | Who initializes, locks and releases each bus, rail and reset line? Trace address/chip-select conflicts, peripheral direction and hosted vs native controller ownership. |
| Flash, PSRAM or DMA | Check the selected silicon, toolchain and driver capabilities for alignment, accessible memory and cache-off code/data/stack. Queue flash writes from a PSRAM-stacked caller to an appropriate independent worker. |
| Power, display or wake | Trace the rail/clock dependencies and retention across suspend, wake and failure. Verify the actual wake source in the requested sleep mode and the safe state before the first frame. |
| New board revision | Compare the schematic and silicon revision with the existing manifest, dependency pins and generated config. Expose only verified capabilities. Exercise both available and unavailable peripheral paths. |

Report the affected owner, evidence and remaining physical checks. Use `lvgl-integration` for flush ownership and `device-operations` for an authorized real-device investigation. Follow `doc/verification.md` for the scope of verification.
