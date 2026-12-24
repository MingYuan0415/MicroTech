# LVGL layout and input patterns

Use the relevant pattern after checking the locked headers and constructors.
Derive dimensions and roles from the intended target and content.

## Prove the geometry

Call `lv_obj_update_layout()` before reading geometry in a diagnostic. Start
with `lv_obj_get_content_width()` and `lv_obj_get_content_height()`. Count
borders and padding only once. For an ordered row, subtract the fixed icon,
action area and all gaps from the content width. If the remaining text
cannot distinguish the item, try another row arrangement.

A flexible label between fixed siblings needs an actual Flex parent.

```c
lv_obj_set_width(row, LV_PCT(100));
lv_obj_set_height(row, LV_SIZE_CONTENT);
lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                      LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
lv_obj_set_width(label, 0);
lv_obj_set_flex_grow(label, 1);
lv_obj_set_height(label, LV_SIZE_CONTENT);
lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
lv_obj_set_style_text_font(label, font, 0);
lv_label_set_text(label, text);
```

- Resolve a percentage against a definite parent size. A content-sized parent
  that depends on the percentage child creates a cycle on that axis.
- Zero base width plus grow can collapse outside Flex and prevent expected
  wrapping inside `LV_FLEX_FLOW_ROW_WRAP`. Give wrapping items a meaningful
  basis. Use measured minimum widths to decide when to change tracks.
- For aligned data use Grid. Combine `LV_GRID_CONTENT` tracks with
  `LV_GRID_FR(n)` to distribute leftover space. If the measured content
  already exceeds the viewport, rearrange it or provide deliberate scrolling.
  Keep grid descriptors alive for as long as their container uses them.
- Choose fixed dimensions for genuine invariants such as the drawing window
  of a bitmap. Derive touch minima from physical size and target DPI. Verify
  that any extended click area remains usable near edges and neighbours.

## Measure text with final styles

Choose the font chain explicitly for real script coverage, including symbols.
Set width or track participation, long mode, font, spacing and alignment
before assigning the first real string. Check whether a constructor already
does this. Measure the formatted worst case with the actual font.

```c
lv_point_t measured;
lv_text_get_size(&measured, formatted, font, letter_space, line_space,
                 LV_COORD_MAX, LV_TEXT_FLAG_NONE);
```

For multiline text pass the resolved width and the rendering flags instead.
Check the real line height and fallback glyphs. Keep a value and inseparable
unit together. Reserve changing values by their widest format and keep
transient feedback out of the control's size calculation.

- With `LV_LABEL_LONG_WRAP`, bounded width and `LV_SIZE_CONTENT` height,
  the parent can grow with the paragraph. Check localized punctuation and
  rebalance prose after the final font and width are known.
- A height cap or `lv_label_set_max_lines()` can silently hide required lines
  in wrap mode. A bounded summary in dots mode needs an actual width or
  flexible share for an ellipsis to appear.
- Inspect the rendered line array, completeness, line spacing and available
  text height together. A string in the tree can still be clipped. Verify
  ancestor clipping and whether the last line can scroll fully into view.
- When movement helps reveal text, measure overflow first and account for
  continuous redraw, idle behaviour and visibility lifetime.

## Place overlays and plots

Size canvas annotations, needles and chart labels from their resolved
content rectangles. Recompute on relevant size or style changes. Align axes
to the same plot area after internal padding. A fixed element outside the
flow can use independent layout and scroll flags.

```c
lv_obj_set_ignore_layout(overlay, true);
lv_obj_set_floating(overlay, true);
lv_obj_align(overlay, LV_ALIGN_BOTTOM_RIGHT, -inset, -inset);
lv_obj_remove_flag(overlay, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
```

That example passes input through a decorative object. For an interactive
overlay check hit ownership, dismissal, restored focus and coverage of the
last scrollable item. Verify the children as well as the overlay root.

## Distinguish hit targets and scroll owners

Trace the deepest hit, then its ancestors. Inspect object flags separately
from styles. `lv_obj_remove_style_all()` can leave a structural wrapper
clickable, intercepting the centre of an otherwise working button. Compare
the hit over the label with a hit over padding.

| Symptom | Probe |
| --- | --- |
| Child receives a tap but parent stays idle | Decide who should handle the event. Make structural children passive or deliberately use `LV_OBJ_FLAG_EVENT_BUBBLE`. |
| Recognized gesture reaches the wrong object | Trace `LV_OBJ_FLAG_GESTURE_BUBBLE` independently of ordinary event bubbling. |
| Scroll starts only over gaps | Trace directional scroll-chain flags through ancestors to the intended clickable scroll owner. Check nested axes separately. |
| Release beyond a button still activates | Inspect `LV_OBJ_FLAG_PRESS_LOCK` and click policy. Check press loss, re-entry and release outside. Preserve capture where a continuous drag needs it. |
| A toggle changes twice or changes after a drag | Check automatic checkable behaviour on release and any forwarded click. Assign a single owner and observe state and value-change count over the knob, label and gap. |
| A pinned page bounces by a few pixels | Include the last child's bottom and the parent's bottom padding. Once content fits, clear accidental scrolling with `LV_DIR_NONE` and the scrollable flag. |

During validation, compare what the input device supplies with the events
the widget actually receives. Include disabled controls, rapid repeat taps
and cancellation while another input updates the value.
