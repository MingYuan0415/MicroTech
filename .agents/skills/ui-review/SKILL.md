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

For implementation, add deterministic seeds and expectations to the review
spec where useful. Include reachable empty, busy, populated, disabled,
failure and recovery states relevant to the change. Keep an analysis-only
review read-only. Pure logic or documentation can use its owning checks.

## Compare matched evidence

- Capture a baseline for the problem when possible. Match input data, target,
  scroll position and time across variants. Keep the verified build context
  with each capture. After relevant edits, rebuild and launch that binary
  before repeating the affected checks.
- Use `python3 tools/agent/mt.py ui --pages "$PAGES"` with a comma-separated
  selection. Use `--state` for focused debugging and the full selected pages
  for acceptance. Use `python3 tools/agent/mt.py sim --scenario "$SCENARIO"`
  for relevant flows. Check the compiled product and actual state counts.
- Inspect the native first frame as well as any stitched full-page view.
  Judge imagery, visual order and state recognition from pixels. Use
  `sim.tree` coordinates and rendered lines for geometry. Check long external
  data, units and punctuation. Trace which labels and states each assertion
  actually matches. Investigate unexpected results before adjusting a spec.
- For overlays, request `include_layers: true`. Locate icons by semantic ID.
  Check the topmost recipient with `sim.hit_test` and the click area with
  `sim.query_geometry`. Verify the resulting state and return destination.
  Test taps and drags over child content and gaps. Confirm intended scrolling
  in both directions and stability of pinned content.
- For an adjustment, compare a tap, short correction, long travel, reversal,
  cancellation and an external update. Check that the value remains visible
  during contact. Revisit the source and verify persistence separately with
  host counters or a restart when required.

## Report the observed difference

Connect each material finding to a page, state, screenshot or tree and the
interaction that revealed it. State what improved, what regressed and what
remains unverified. A green run establishes only the checks executed. Real
touch feel, panel appearance, power and frame timing need device evidence.
