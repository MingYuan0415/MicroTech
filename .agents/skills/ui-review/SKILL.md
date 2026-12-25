---
name: ui-review
description: Verify a visible change or input path in the LVGL simulator. Use for affected-page screenshots, geometry, state coverage and interaction regressions.
---

# Simulator UI review

Collect evidence for the changed experience. Use [simulator instructions](../../../sim/README.md)
for sessions, seeds, tree fields and capture commands, and
[verification tiers](../../../doc/verification.md) for build and test scope.
`aesthetic-review` judges visual quality. `lvgl-ui-layout` diagnoses layout.

## Select the smallest representative scope

| Change | Evidence to collect |
| --- | --- |
| Copy | Touched pages and affected strings at real widths |
| State or behaviour | Affected pages, transitions into and out of the state and relevant scenarios |
| New page or restyle | Full affected-page protocol and relevant entry, return and gesture paths |
| Shared widget, font, viewport or navigation | Actual consumers and distinct target constraints. Use full coverage where impact cannot be bounded. |

For shared state, compare a case run alone and after a conflicting case.
Seed independent values. Use `fresh` when a state needs a clean simulator
within a page. Keep an intended transition and its assertions in one flow.

## Compare matched evidence

- Capture a baseline for the problem when possible. Match input data, target,
  scroll position and time across variants. Keep the verified build context
  with each capture. After relevant edits, rebuild and launch that binary
  before repeating the affected checks.
- Use `python3 tools/agent/mt.py ui --pages "$PAGES"` with a comma-separated
  selection. Use `--state` for focused debugging and the full selected pages
  for acceptance. Use `python3 tools/agent/mt.py sim --scenario "$SCENARIO"`
  for relevant flows. Check state counts and both `target` and `config_target`.
  A product's board and the SDK configuration mirrored by the simulator can
  differ. Match both when evaluating a target-specific setting.
- Inspect the native first frame as well as any stitched full-page view.
  Judge imagery, visual order and state recognition from pixels. Use
  `sim.tree` coordinates and rendered lines for geometry. Check long external
  data, units and punctuation.
- Try to make the wrong state pass. Could a matching label come from another
  row, below the fold or behind a sheet? Scope the check to the decision
  surface, using `expect_rows` or `expect_modal` where suitable. Put
  intermediate checks in the executed steps and confirm they see the change.
- For an unexpected disabled row, inspect its label, selection state and the
  active product's catalog. Scope `allow_disabled` to the expected controls in
  that state and check the same input on the baseline.
- For overlays, request `include_layers: true`. Locate icons by semantic ID.
  Check the topmost recipient with `sim.hit_test` and the click area with
  `sim.query_geometry`. Probe both sides of a shared edge and check the
  resulting action, especially when several keys share one hit recipient.
  Drag over children and gaps. Check both scroll directions and the return
  destination.
- For an adjustment, compare a tap, short correction, long travel, reversal,
  cancellation and an external update. Check that the value remains visible
  during contact. Revisit the source and verify persistence separately with
  host counters or a restart when required.

## Report the observed difference

Connect each material finding to a page, state, screenshot or tree and the
interaction that revealed it. State what improved, what regressed and what
remains unverified. A green run establishes only the checks executed. Real
touch feel, panel appearance, power and frame timing need device evidence.
