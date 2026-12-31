---
name: ui-review
description: Verify user-visible changes and input paths in the LVGL simulator. Use for matched captures, state coverage and interaction regressions.
---

# Simulator evidence

Select the smallest scope that can expose the regression. Follow the
[verification tiers](../../../doc/verification.md) and
[simulator workflow](../../../sim/README.md) for builds, sessions and captures.

- For copy, inspect the affected strings at real widths. For behaviour,
  include entry and return. A new or restyled page needs all its states
  and relevant interaction scenarios. For shared changes trace consumers
  and distinct target constraints. Expand to full coverage if impact is unclear.
- Match the build context, input data, time and scroll position across
  comparisons. Check both product target and mirrored SDK configuration.
  Rebuild and relaunch after edits. Reproduce a suspect state alone and
  after a conflicting state to expose leaked data.
- Try to make a wrong state pass. Could the expected text be in another
  row, under an overlay or outside the viewport? Assert against the relevant
  surface at the step that changes it. Scope disabled-control exceptions
  to the expected state and product.
- Compare the native viewport with the full scroll. Use rendered lines and
  ancestor bounds for clipping. A rounded display outline also removes the
  corners of that viewport: inspect the masked native capture and the lit
  content area, including overlays and long titles. Physical clipping is not
  evidence that displaced content is acceptable. For layered input inspect
  the composed tree,
  topmost hit and resulting action. Probe shared edges from both sides.
  A matrix can expose one recipient for many actions.

Link findings to the page, state, capture and input. A return visit can
verify displayed state. Use a restart or host evidence for durable writes.
Report uncovered states and device-only questions. `aesthetic-review` judges
appearance, `ux-heuristics` assesses task cost and `lvgl-ui-layout` diagnoses
geometry.
