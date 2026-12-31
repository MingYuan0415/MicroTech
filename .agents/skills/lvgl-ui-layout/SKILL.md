---
name: lvgl-ui-layout
description: Implement spatial relationships in LVGL or diagnose sizing, clipping, text fit, hit testing and scroll propagation.
---

# LVGL layout and input

Preserve the relationships chosen in `visual-design`. Start from the actual
constructor, locked LVGL headers, font chain and target geometry. Trace each
size to the object or data responsible for it.

- **Display outline.** A rounded lit area has both a visible outline and a
  rectangular content area inside it. Shared page containers already include
  the content edge; full-screen custom layouts and floating controls obtain
  the same inset from `app_manager_display_get_safe_inset()`. Treat it as a
  minimum on each existing edge, not extra padding. Keep visible text and hit areas
  inside the content area and let full-bleed backgrounds extend to the outline.
- **Flow.** Budget fixed content and gaps inside the resolved viewport.
  Reflow when the distinguishing part of the content stops fitting.
  Check final padding and the last reachable item in both scroll directions.
- **Spatial content.** For a moving object, plot, layered view or custom draw,
  identify the coordinate space, clipping ancestor and size or style changes
  that invalidate its geometry. Follow the hit area through the same changes.
- **Text.** Measure the widest formatted reading. Let prose grow at a bounded
  width. For external names with similar prefixes, check whether the choice
  can be distinguished before acting, including when a summary truncates.
- **Input.** Follow the deepest hit to its owner. Inspect clipping, extended
  padding, floating objects and scroll chains. Use `motion-interaction` for
  the intended gesture and `ui-review` for actual delivery and rendered lines.

See [LVGL traps and probes](references/lvgl9-layout-patterns.md) for targeted
diagnosis. For a source scan from the repository root run
`python3 .agents/skills/lvgl-ui-layout/scripts/audit_lvgl_layout.py "$SOURCE"`
on the affected path. Add `--absolute-positions` or `--fixed-clusters` for
coordinate investigations. `--strict` returns 1 for actionable source
findings and 2 for input errors. Trace indirect helpers before acting on
advisories.
