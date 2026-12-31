# Reviewing the current UI

[Active selection](active.json) identifies the compiled visual language for
current-review mode. Product build contexts select panel capabilities.
[Design mode](README.md#selection-order) accepts the intended product and
an optional style for comparison.

## What to inspect

| Surface | Implementation | Observable behavior |
| --- | --- | --- |
| Shared header | `app_ui_page_set_action()` and `app_ui_page_create_task()` in `layers/apps/common/src/app_ui.c` | A square icon control occupies a reserved header slot. Check title wrapping between the two slots. On a rounded display, inspect the title and both controls against the lit content area, not only the rectangular capture. A full-bleed background may reach the corner, but header content and its hit bounds may not. |
| Calendar | `layers/apps/calendar_app/src/calendar_app.c` | Day cells display the month. The date summary opens a roller with explicit confirmation. The cells have no individual tap action. |
| Volume and brightness | `layers/app_manager/app_core/src/app_manager_control_detail.c` | One parameter uses the full adjustment surface. Compare press, preview, release, cancellation and external changes with the source readout. |
| Playback | `layers/apps/music_app/src/music_player_page.c` | Previous and next flank the larger play/pause button. Check target separation, pending state, track changes and return from volume. |
| Weather | [Weather rendering](../../layers/apps/README.md) and `layers/apps/tests/host/weather_theme_test.c` | Compare the condition, day, night, cached and missing backgrounds. Check the actual pixels behind readings, alerts and refresh feedback across scroll positions. |
| System overlays | `layers/app_manager/app_core/src/app_manager_control_center.c` | Each activity row opens its source. The underlying page retains its own Back icon, so include the system layer in hit tests. |

## Evidence and limits

The two supported touch targets specify the same physical minimum. Their
pixel floors differ with DPI. Check effective button bounds, including any
extended area, separately from the drawn glyph. Informational labels and
passive calendar cells have no independent touch target.

Use `style_audit.py` with the resolved context and a fresh tree. Computed
padding, optically centered artwork and composite rows can require inspection
of the screenshot and live hit testing. A tree alone cannot demonstrate
precision during a drag, recovery from an input reset or hardware legibility.
The [verification guide](../verification.md) describes the simulator and host
checks for these interactions.
