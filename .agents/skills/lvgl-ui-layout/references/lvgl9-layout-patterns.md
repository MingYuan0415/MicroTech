# LVGL traps and probes

## Size and coordinates

Call `lv_obj_update_layout()` before reading diagnostic geometry. Start
with content width and height so borders and padding are charged once.

- A percentage against a parent sized by the same child creates a dependency
  cycle. Identify which axis has a definite size.
- A zero base width with Flex grow can give a label the remainder of an
  unwrapped row. Outside Flex it can collapse. In a wrapping row it can
  hide the point where the item should move to the next track.
- Grid fractional tracks divide leftover space after measured tracks.
  Check the sum of content minima first. Keep track descriptors alive
  through the container's lifetime.
- For free coordinates, map the data extremes to the actual drawing area.
  Compare plot, overlay and pointer origins after scrolling or a transform.
  Ignoring layout and floating during scroll are separate choices. A pinned
  overlay can hide the final reachable line.

## Text

Use `lv_text_get_size()` with the formatted string, actual font, letter
spacing, line spacing, width and flags. For a single unwrapped reading
measure with `LV_COORD_MAX`. Compare glyph fallback, sign and unit at the
widest data state. Check the first real string after setup.

A wrapped label needs a width and room to grow. A height cap or
`lv_label_set_max_lines()` can hide required text even when the tree
contains the full string. Check the rendered lines, their completeness
and the clipped height together. Dots need a bounded width. For scrolling
text, check actual overflow and the cost of idle redraws.

## Input

| Symptom | Probe |
| --- | --- |
| Tap works only near the edge | Compare hits over ink and padding. A wrapper can remain clickable after `lv_obj_remove_style_all()`. Inspect the child handler and `LV_OBJ_FLAG_EVENT_BUBBLE`. |
| A swipe reaches a different owner | Trace `LV_OBJ_FLAG_GESTURE_BUBBLE` separately from event bubbling. Inspect directional scroll chains over children and gaps. |
| Release outside still activates | Inspect press lock, press loss and re-entry. Continuous drags may require capture. |
| Toggle changes twice | Trace automatic checkable behaviour and forwarded clicks. Count value changes over knob, label and gap. |
| Adjacent keys disagree at an edge | Compare the matrix's per-key map and rounding with the resulting action on each side. |
