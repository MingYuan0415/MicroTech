---
name: aesthetic-review
description: Critique a rendered GUI or compare design alternatives for visual quality, hierarchy, finish and fit to the brief. Use for aesthetic feedback or a visual refinement pass.
---

# Aesthetic review

Decide what the eye notices, what gets in the way and which change would
improve the experience. `ui-review` owns simulator evidence. `ux-heuristics`
owns task completion and recovery.

## Look before measuring

1. Read the brief and match the capture to its product and target with
   `design-contract`. Distinguish a mismatched artifact from an intentional
   local visual direction. A source review can flag risks. Mark the rendered
   result `UNVERIFIED` when visual evidence is missing.
2. View the first screen at native size before reading labels closely.
   Describe where the eye lands and what looks actionable. Compare that
   impression with the actual task. Inspect the full scroll separately.
3. Pick the relevant probes from the [visual rubric](references/rubric.md).
   Compare real data extremes, transitions or neighbouring pages where the
   impression changes. For a redesign, compare the same state before and
   after, including what became harder.
4. Explain the cause in a specific region. In an implementation task,
   refine the highest-impact relationship and recapture that state.
   For critique only, propose a change and how to tell whether it worked.

## Use measurements to test the diagnosis

For measurable risks, use a matching context and a composed tree from the
same capture. Run from the repository root.

```sh
python3 .agents/skills/aesthetic-review/scripts/style_audit.py \
    --tree "$TREE" --context "$CONTEXT" --check
```

`--check` flags risks such as small targets and low contrast. A calculated
hit area is an upper bound. Check a representative edge in each affected
layout. A grouped count measures exposure, and equal dimensions can have
different causes. Treat advisories as prompts.

- For `CONTRAST_UNVERIFIED` inspect the background directly under the text
  across states. A palette or spacing change may improve the composition.
- For `CHECK_TOGGLE_ROW` tap the switch, text and surrounding space separately.
  For `CHECK_MATRIX_KEYS` use `ui-review` to verify individual key actions.

## Report

Prioritize loss of readability or control, then issues that slow recognition,
then refinements. Give the evidence, observed effect, proposed change and
limits of the review. Identify what to preserve when that helps avoid a
regression. State a profile mismatch only when the evidence and intended
profile genuinely disagree. [Sources](references/inspiration.md)
