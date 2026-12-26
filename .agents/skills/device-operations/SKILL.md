---
name: device-operations
description: Collect serial evidence, identify a running image, investigate a reset or perform explicitly requested device flashing with mt.py.
---

# Preserve the incident

Use [device commands](../../../doc/agent-workflow.md#device-commands)
for port selection, capture and decoding. Match the known port, target,
product, running partition and boot ELF prefix to the local build.
A late attachment can miss the banner.

For a suspected crash, preserve the existing log and flash dump before
a probe, smoke check, reset or reflash. Keep the matching ELF and decoder
context with the capture outside log rotation. Correlate boot ID, reset
reason, panic and backtrace from the same incident. Record any missing
evidence before using a fresh boot to investigate reproduction.

Follow [device fault triage](../../../doc/verification.md#device-faults)
for diagnosis. Flash or erase only on explicit request for that operation.
After flashing, distinguish write completion from successful boot identity
verification. Report which image and device the evidence actually covers.
