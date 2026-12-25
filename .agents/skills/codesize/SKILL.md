---
name: codesize
description: Analyze MicroTech firmware size from ESP-IDF maps, archives and preserved build directories. Use to attribute Flash or RAM growth, compare builds, check partition headroom or evaluate a size optimization.
---

# Analyze Firmware Size

Choose the input that answers the engineering question. Preserve the artifact path, target, product and configuration for each side of a comparison. Match the ELF, map, images and `project_description.json` to the same build. Run the wrapper from the repository root. Each subcommand has `--help` for output formats and filters.

| Question | Command following `python3 .agents/skills/codesize/codesize.py` |
| --- | --- |
| Which libraries or objects reached the final link? | `analyze-current --build-dir <build> --group-by object --show-symbols` |
| What would be available to the linker? | `analyze-archives --build-dir <build>` |
| Where did a regression originate? | `compare-builds --before <baseline> --after <candidate> --object-diff --symbol-diff` |
| How much room does an image have in its slot? | `package-size --path <build-dir>` or `package-size --before <baseline> --after <candidate>` |

- For the shipped footprint, distinguish Flash load, internal RAM, external RAM and reserved regions. Use the linked map for attribution. Inspect input sections, discarded sections and unattributed bytes before assigning a saving to an object. Archive totals include members the linker can discard.
- When state moves to PSRAM, check added and removed symbols by object file. The linker can give several static variables the same input-section name, such as `bss.0`. Match their addresses to the ELF symbol table and use output-section totals for the net change including alignment.
- Identify each target from its own build metadata. For a standalone map without matching metadata, report `unknown` even if the instruction set is recognizable. For archives, use the matching toolchain from the exported ESP-IDF environment.
- Compare like products, compiler options and dependency revisions for a regression claim. Label differences explicitly when comparing across targets. A cross-target delta can describe package sizes but cannot isolate the effect of a source edit.
- For headroom, retain the compiled `partition_table/partition-table.bin`, application binary and resource image. Export `IDF_PATH` for the partition-table decoder. A missing or unreadable table yields unknown headroom. Report an absent artifact's size and any delta that depends on it as unknown. A zero-byte image leaves its entire slot free. Negative headroom means the image exceeds the slot.
- Report the largest contributors in bytes, which region changes, the evidence for retention and any checks still needed to establish a saving. Build and hardware verification scope follows `doc/verification.md`.
