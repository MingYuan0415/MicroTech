# Current UI Findings

This file records observations about the current implementation. The current
UI is a **review subject**, not a design baseline: its dimensions, colours and
component sizes must not be copied into profiles or targets.

The current target declares a 6.0 mm touch requirement. This known current-UI
touch violation remains UI debt:

- Calendar day cells use `CALENDAR_CELL_HEIGHT = 34` px
  (`layers/apps/calendar_app/src/calendar_app.c`), which is 3.93 mm at 220 DPI;
  the current month exposes 30 clickable day cells in a typical view.

`app_ui_page_set_action()` now draws a 42 × 42 px visual action with a 5 px
extended hit area (52 px target), and shared chip rows are 52 px high, so these
two surfaces meet the floor without changing their visual proportions. The
display and sound page sliders draw a 44 px control with a 20 px extended click
pad on each side, giving them an 84 px vertical hit area and meeting the floor.

`style_audit --tree ... --check` reports the calendar cells as
`TOUCH_TARGET_SMALL` when the resolved profile/target requires the 6.0 mm
floor. They are not suppressed by the audit and must be fixed in a separate
production-UI change. The default
`--check` also reports computed optical padding such as 10/14 px as
`OFF_SCALE_SPACING`, and minor radius findings from the current UI; they are
review input, not calibration data.

The current UI is not evidence that a profile threshold, palette value or
component size is correct. Use `design-contract select --mode current` only to
identify the subject under review; use `select --mode design` for new work.
