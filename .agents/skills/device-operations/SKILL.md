---
name: device-operations
description: Use mt.py to collect serial evidence, investigate a reset, flash a board and verify the running image during development or debugging.
---

# Device operations

Apply the [device scope](../../../AGENTS.md#default-working-mode) from the
user's request. A request such as “debug on the connected board” covers
flashing and retrying on that board throughout the task. Follow any narrower
instructions the user gives.

Use the user's description and `device status --json` to identify the serial
port and check the local build's target and product. Select the port with
`--port`. Ask which board to use only if the target remains ambiguous.

## Preserve the incident

For a suspected crash, preserve available logs and any flash dump before
a probe, smoke check, reset or reflash. Keep the matching ELF and decoder
context with the capture outside log rotation. Correlate boot ID, reset
reason, panic and backtrace from the same incident. Record any missing
evidence before using a fresh boot to investigate reproduction.

Follow [device fault triage](../../../doc/verification.md#device-faults)
for diagnosis.

## Flash and verify

Use [`device flash --yes --monitor`](../../../doc/agent-workflow.md#device-commands)
with the selected port. Supply `--yes` yourself on each flash covered by the
task. Check the boot banner's reset reason and partition, then compare its
version and ELF prefix with the local build. Report the write result and
which image booted.
