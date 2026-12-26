---
name: codesize
description: Attribute firmware Flash or RAM changes, compare preserved builds and check image headroom from ESP-IDF artifacts.
---

# Attribute firmware size

Match ELF, map, images and build metadata on each side. Compare like
products, compiler settings and dependencies to isolate an edit. Report
an unknown target when a standalone map lacks matching metadata.

From the repository root append the appropriate query to
`python3 .agents/skills/codesize/codesize.py`.

| Evidence | Query |
| --- | --- |
| Final link | `analyze-current --build-dir <build> --group-by object --show-symbols` |
| Available archive members | `analyze-archives --build-dir <build>` |
| Source of a delta | `compare-builds --before <baseline> --after <candidate> --object-diff --symbol-diff` |
| Image headroom | `package-size --path <build>` or `package-size --before <baseline> --after <candidate>` |

Follow discarded and unattributed sections before claiming savings. For
repeated input names such as `bss.0`, match addresses to ELF symbols and
use output sections for net change including alignment. Check both regions
when moving data to PSRAM.

Use the matching toolchain and export `IDF_PATH` for partition decoding.
Missing images or an unreadable partition table leave dependent comparisons
unknown. Report bytes by region, retained contributors, artifact paths and
unresolved attribution. [Verification](../../../doc/verification.md) owns
build scope.
