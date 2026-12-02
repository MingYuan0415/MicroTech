---
name: device-operations
description: Operate one locally connected MicroTech board with mt.py device. Use for serial capture, boot identity, panic/coredump triage, explicit flashing and hardware smoke checks.
---

# Investigate a Device Fault

1. Preserve supplied logs, boot identity, panic text and matching build artifacts. Run `python3 tools/agent/mt.py device status` for local build information. Select the known serial port explicitly when there are multiple devices.
2. For a live fault, attach with `device logs --snapshot --port <port>` and retain the output. Compare the boot banner's `elf=` prefix to the full ELF SHA-256, then check target, product and running partition. A late attachment can miss the boot banner.
3. For a suspected crash or unexplained reset, preserve the flash dump before an intentional reset, probe, smoke check or reflash. With a coredump-enabled image, matching ELF and compatible decoder, use `device crash --port <port> --save-core <path>`. Record any missing artifact or decode failure. A fresh boot banner alone cannot establish the cause of an earlier reset.
4. Correlate reset reason, boot ID and backtrace with the same incident. Use `doc/verification.md` to narrow heap, watchdog and boot-placement investigations. After preserving evidence, use reset-assisted monitoring only if a fresh boot is needed to answer the question.

## Flash and Smoke Checks

Flash only on an explicit user request. Verify target, image, port and device identity, then use `device flash --port <port> --yes`. Check the resulting MAC when available and match the new boot banner to the intended image. Erasing flash, NVS or removable storage requires separate authorization. Both `status --probe` and `device smoke` can reset the device.

Use `doc/agent-workflow.md` for command options and tool setup. Record the operation, evidence path and whether the fault was reproduced.
