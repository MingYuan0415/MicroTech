---
name: lvgl-ui-layout
description: Implement or debug adaptive LVGL layouts, rendered text, hit areas and scroll ownership. Use for sizing, clipping, overflow or incorrect input propagation.
---

# Adaptive LVGL layout

Translate visual relationships into constraints that survive real fonts, data
and touch. Use `visual-design` for hierarchy, `motion-interaction` for gesture
semantics and `app-development` for widget lifetime across navigation.

## Resolve the space

1. Check the locked LVGL version and the affected product targets. Trace the
   widget, its sizing ancestors, competing siblings and actual constructors.
   Get available typography, helpers and geometry from their owners.
2. Measure the viewport after header, footer, safe areas, borders and padding.
   Budget fixed tracks and gaps before distributing flexible space. Reflow
   when the narrowest useful width of a group no longer fits.
3. Distinguish intentional scrolling from accidental overflow. Include final
   padding in the extent. Check the last item, partial rows, horizontal drift
   and any fixed overlay at both ends of travel.

See [LVGL patterns](references/lvgl9-layout-patterns.md) for concrete sizing,
font measurement, overlays, drag cancellation and event propagation.

## Choose text behaviour by consequence

| Content | Decision | Stress test |
| --- | --- | --- |
| Fixed control, short title or value | Keep the intended shape stable. For a single-line slot measure the widest case. Reflow or edit authored copy where necessary. | Signs, dates, extra digits, glyph fallback and units |
| Authored prose | Bound the width and let height follow the rendered lines. Make overflow reachable. | Mixed scripts, punctuation, a short final line and longer warnings |
| External identifier | Keep the distinguishing part visible where the choice is made. Let the row grow when the full identifier matters. | Similar prefixes, long unbroken names and missing data |
| Compact summary | A deliberate ellipsis can work if a single action reveals the full value before a decision. | Confirm actual truncation and the route to the complete text |

## Verify usable input

Trace extended click padding through each clipping ancestor. Check which
axis can scroll, how far it travels and whether the target floats above it.
Allow for gesture reserves and overlapping siblings. On a matrix, inspect
the individual key map and rounding at shared edges. Drag from child text,
icons and gaps. Test
slow travel inside a wide control, a return to the starting point, leaving
the bounds and an ordinary tap with slight wobble. Confirm one activation
per intended tap and none for a cancelled contact.

## Check the result

Use `ui-review` for rendered lines, coordinates, live touches and scroll
travel. Where a host test models the contract, exercise the affected child
events and state changes. Name the tested targets, extremes and limitations.

For a focused source scan, run the following with `SOURCE` set to the file
or directory under review.

```sh
python3 .agents/skills/lvgl-ui-layout/scripts/audit_lvgl_layout.py "$SOURCE"
```

Treat results as leads. For a child input warning, follow the final clickable
and bubbling flags through helpers and later changes. Check which object owns
the event. For text warnings, resolve indirect font arguments and the sizing
parent.
