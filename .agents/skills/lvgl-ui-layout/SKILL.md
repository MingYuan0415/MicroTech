---
name: lvgl-ui-layout
description: Design and repair adaptive LVGL layouts in MicroTech. Use for Flex/Grid sizing, text fit, clipping, scroll ownership and touch propagation on pages and widgets.
---

# LVGL UI Layout

Build layout contracts from the outside in. Treat every dynamic label, flex
track, scrollable axis, and input target as an explicit constraint rather than
fixing visible symptoms with additional coordinates.

## Establish the Current Contract

1. Check the locked LVGL version, target geometry and relevant theme, fonts,
   page helpers and host fakes.
2. Trace the affected widgets and their dependencies, including ancestors and
   siblings that influence sizing, spacing, Flex/Grid, scrolling or input.
   Inspect the full object tree if the impact is unclear.
3. Read [references/lvgl9-layout-patterns.md](references/lvgl9-layout-patterns.md)
   when budgeting a page against the viewport, selecting a label policy,
   or changing event and scroll propagation.
4. Optionally run
   `.agents/skills/lvgl-ui-layout/scripts/audit_lvgl_layout.py <paths>` to locate
   suspicious absolute positioning, truncation, label setup order, and clickable
   labels.
   Treat findings as review prompts, not proof of defects. The script does not
   see through project helpers: `BUTTON_CHILD_INPUT` is usually cleared by
   `app_ui_make_passive()`, and `FONT_ROLE_REVIEW`/`MISSING_EXPLICIT_FONT` are
   usually satisfied by the `app_ui_*` label constructors' explicit font
   binding, so confirm against the helper before acting on those two codes.
   `DOT_WITHOUT_WIDTH` means a `DOT` label in this file never received a width,
   so the ellipsis can never appear and the text is silently cut by the parent
   instead; give it a width or flex share, or pick another long mode. Trace
   dynamic font, symbol, and object-helper arguments manually when the script
   reports an indirect role or cannot see the call site.

## Design Outside In

1. Define the page's usable content rectangle after header, safe area, border,
   padding, and scrollbar reservation.
2. Give each axis one owner. Use Flex for ordered rows/columns and Grid for
   aligned two-dimensional data. Use alignment for overlays and anchors.
3. Use percentages only against a parent with a resolved size. Do not put a
   percentage-sized child on the same axis as an `LV_SIZE_CONTENT` parent;
   that creates a circular size dependency.
4. Use `LV_SIZE_CONTENT` for content-driven containers and unconstrained short
   labels. Use `lv_obj_set_flex_grow()` or Grid fractional tracks for remaining
   space. Budget fixed children, gaps, padding, and borders before assigning
   flexible space.
5. Keep fixed pixels only where the invariant is real: touch targets, bitmap
   dimensions, chart/canvas geometry, bounded controls, or font-derived line
   boxes. Document the invariant and test its worst case. Do not use guessed
   coordinates to assemble ordinary page content.
6. Decide fit before scroll. Measure the page's vertical extent (last child
   bottom plus `pad_bottom`, which counts toward the scrollable range) against
   the viewport. When everything fits with a clean composition, disable
   scrolling explicitly (`LV_DIR_NONE` and clear `SCROLLABLE`); never leave a
   few-pixel rubber band. When it cannot fit, keep the page content as the one
   scroll owner, distribute rows with a uniform gap, and end the first screen
   on a whole-row boundary where content permits. Verify partially visible rows are reachable.
   Disable accidental horizontal scrolling and avoid nested scrollables unless
   their handoff is specified. When a page must land exactly on the viewport,
   let fractional grid rows (`LV_GRID_FR`) with
   `LV_GRID_ALIGN_SPACE_BETWEEN` absorb the slack instead of guessed gaps.

## Adapt Across the Supported Panels

Resolve the selected product's target with `design-contract`. Derive the
usable geometry from the page content box and check the resolved density
before choosing fixed or relative units.

- Let content-driven sizing carry the design (`LV_SIZE_CONTENT`,
  `lv_obj_set_flex_grow()`, fractional grid tracks), and cap a content-sized
  card or chart with `lv_obj_set_style_max_*()` when its content is unbounded.
- For geometry Flex/Grid cannot express (a dial needle, canvas annotation, or
  centered overlay), resolve it after `lv_obj_update_layout()` and recompute it
  in an `LV_EVENT_SIZE_CHANGED` handler instead of writing literals.
- Exclude decorative overlays from the flow with `lv_obj_set_ignore_layout()`
  and keep them fixed under scroll with `lv_obj_set_floating()`, then position
  by alignment. Confirm they do not intercept input meant for the content.

See [references/lvgl9-layout-patterns.md](references/lvgl9-layout-patterns.md)
for the concrete patterns.

## Give Every Label a Policy

Configure a label before assigning its first real text:

1. Create it and establish passive or interactive behavior.
2. Set width/height or flex/grid participation and long mode.
3. Set font, color, letter/line spacing, and alignment.
4. Call `lv_label_set_text()` or `lv_label_set_text_fmt()` last.

Bind project fonts explicitly rather than relying on inheritance or widget
defaults. Bind every ordinary text label, including Chinese and dynamic text,
to the appropriate `APP_THEME_FONT_*` role. Bind every `LV_SYMBOL_*` label to
`LV_FONT_DEFAULT`. Do this before assigning text so layout uses the final font
and available glyph set; treat a missing explicit binding as a defect even when
the current theme happens to render correctly.

Select sizing by text class. Pick the class first; the class decides the long
mode, not the other way round.

**T1: fixed-shape labels.** Page titles, section headings, row titles, status
words, chip and button captions, values with units. The app authors this text,
so it must render as one line: bounded width (or content width) plus
`LV_LABEL_LONG_WRAP` with a content-driven height. When it does not fit,
condense the copy first (drop separators, the least essential segment, or
trailing punctuation) and only then change the layout (wider container, split
the fact onto its own row, delete what the selection state already shows).
Never "fix" a T1 overflow by switching to `DOT` or by squeezing a sibling.
Verification: the simulator tree reports `len(lines) == 1`.

**T2: authored prose.** Explanations, warnings, empty states, sheet messages,
`app_ui_add_body_label` bodies. Give it its own region: `LV_PCT(100)` width,
`LV_LABEL_LONG_WRAP`, `LV_SIZE_CONTENT` height, and a page that can scroll or
that fits its worst case. For short tails or orphaned punctuation, adjust the
available measure, edit authored copy or split at a natural paragraph break.
Apply the project's prose wrapper after the label width and font are resolved
and verify CJK punctuation on the rendered lines.

**T3: external input.** Use the actual producer's length and character bounds.
Choose a treatment by the decision the person must make.

| Position | Treatment | Why |
| --- | --- | --- |
| Identifier used to pick an item | Allow the full identifier to wrap and grow the row above its minimum touch height | Distinguishes items with identical prefixes |
| Passive header | Prefer a stable readable label. Apply any feature-specific overflow treatment only when needed | Keeps frequent updates and idle cost bounded |
| Compact summary | Allow a bounded ellipsis when the full value is readable one step away | Preserves space without hiding information needed for a choice |
| Long external prose | Give the text a wrapping region with reachable overflow. Indicate any truncation at the data source | Distinguishes an incomplete payload from a layout failure |

Two hard constraints close this class. Never cap required text with
`lv_label_set_max_lines()`: in `WRAP` mode it only clamps the computed height
and adds no ellipsis, which is silent clipping. A `DOT` label is only
acceptable when its full value is reachable in one step; an ellipsis on a
primary identifier is a defect, not a style choice.

The rest of the policy:

- Keep short numeric values, symbols, and fixed units content-sized. Keep a
  value and inseparable unit in one label, or in a non-wrapping content-sized
  row whose worst-case width is proven.
- Give frequently changing bounded values a stable width based on their
  worst-case formatted text to prevent layout jitter.
- Present transient feedback without shifting the control under a finger.
  Use a reserved region or a passive overlay outside the flow.
- If the feature explicitly requires moving text, measure actual overflow
  first. Limit scrolling to the visible lifetime of that label and account
  for continuous redraw and idle detection in its review.
- Measure actual fonts and strings with `lv_text_get_size()` and
  `lv_font_get_line_height()` when a tight bound is unavoidable. Include
  Chinese glyphs, fallback fonts, negative values, units, and line spacing; do
  not infer geometry from nominal font size.
- Read the fit verdict from the simulator, not from the box height: `sim.tree`
  reports `long_mode`, `max_lines`, `line_space` and a `lines` array with each
  rendered line's text and pixel width. A `WRAP` label clipped by a fixed height
  still reports its full `text`, so `expect_visible` alone can never prove it
  fits — the `clipped text`, `clipped by parent` and `truncated text` lints are
  the detectors.

## Define Input Ownership

Measure a control by the usable hit area after clipping and system gesture
reserves. A glyph can sit inside a larger button. Check that a drag beginning
and ending inside a wide row cannot accidentally open it when LVGL reports a
click. Keep page scrolling and continuous edits on distinct input surfaces
where the axes would otherwise compete.

- Let the nearest interactive ancestor own an ordinary tap whenever possible.
  LVGL 9.6 generic objects start clickable, while labels remove `CLICKABLE` in
  their constructor. Inspect each widget class rather than assuming defaults.
- Remove `LV_OBJ_FLAG_CLICKABLE` from passive generic containers and overlays.
  Do not add it to decorative labels or symbols. Remember that
  `lv_obj_remove_style_all()` changes styles only; a styleless generic wrapper
  inside a button remains clickable and can intercept the button's center.
- Add `LV_OBJ_FLAG_EVENT_BUBBLE`, `LV_OBJ_FLAG_GESTURE_BUBBLE`, or scroll-chain
  flags only after naming the intended receiver and axis. They solve different
  propagation problems and are not interchangeable.
- Verify taps and vertical drags that begin over every child label, icon,
  image, and nested control. Confirm that an interactive child neither
  triggers its parent accidentally nor blocks the intended page scroll.
- `app_ui_group_add_switch()` makes the row the single touch target, including
  the knob. LVGL 9.6 toggles a checkable widget on `RELEASED`, so a clickable
  switch can change value even if the input device suppresses `CLICKED`.
  The row handles its own `CLICKED`, checks for a disabled switch, changes
  the checked state and emits `LV_EVENT_VALUE_CHANGED` once. Verify direct
  knob taps, label taps and drags from the label onto the knob.
- For a deferred rebuild, use `app-development` for request lifetime,
  cancellation and stale callbacks across unmount or navigation.
- A control that activates on tap must bind only `LV_EVENT_CLICKED`; never fire
  on `PRESSED`, `PRESS_LOST`, or `RELEASED`. In LVGL 9.6 clickable objects
  inherit `LV_OBJ_FLAG_PRESS_LOCK`, so `CLICKED` still fires when the finger
  slides off before release. Call `app_ui_click_only()` (drops `PRESS_LOCK`) on
  every click-activated button, row, chip, and switch so leaving the control
  sends `PRESS_LOST` and cancels activation; verify with a simulator `drag` that
  starts on the control and ends outside it, asserting no navigation. In
  layers outside `app_ui`, set the equivalent press-lock policy directly.
  For wide controls, also try a slow drag inside the bounds and a drag
  back to the press point. App Manager tracks displacement across the
  whole contact. A small wobble should still allow an ordinary tap.

## Validate Before Declaring the Layout Fixed

1. Force layout calculation with `lv_obj_update_layout()` in diagnostics or
   tests before reading coordinates. Check child bounds against the parent's
   content rectangle and verify that required text is not clipped.
2. Extend the LVGL host fake to record explicit width, height, long mode, font,
   flags, parentage, and events when the changed contract depends on them, and
   let host tests drive gestures that begin over child content — labels, rows,
   gaps — not only direct taps on the parent.
3. Run the narrow host tests and project-required formatting/diff checks.
   Broader sanitizer, firmware-build, and hardware scope follows the
   `doc/verification.md` workflow.
4. Simulator-side validation — worst-case data states (shortest, longest,
   missing, loading, error; signed numeric formats; multi-line Chinese), the
   scroll policy checked both ways by dragging (a scrolling page must move
   `scroll.y`; a pinned page must stay at 0 with `flags.scrollable` false),
   geometry judged from `coords` and `styles.line_height` rather than a PNG,
   and the release gate — are specified once, by the `ui-review` skill at its
   assigned tier.

Report the tested resolutions, data extremes, interaction paths, and any
unexecuted hardware checks. Do not claim that a single nominal screenshot
proves adaptive behavior.
