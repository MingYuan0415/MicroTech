# Warm Dark color language

`warm_dark` v1 gives Settings, Control Center and recent tasks a black canvas,
warm neutral surfaces, ivory text and apricot actions. Shared controls and
the LVGL fallback use these defaults on both the ESP32-S3 AMOLED and the
ESP32-P4 IPS. The AMOLED can turn black
pixels off. IPS backlighting, panel brightness, viewing angle and bloom need
separate hardware checks.

## Ownership

| Source | Responsibility |
| --- | --- |
| [Active selection](design/active.json) and [profile](design/profiles/warm_dark.json) | Design and review roles, scales and contrast pairs |
| [app_theme_colors.h](../layers/app_manager/app_theme/include/app_theme_colors.h) | Runtime `APP_THEME_COLOR_*` defaults for the system and LVGL |
| [app_ui_theme.h](../layers/apps/common/include/app_ui_theme.h) | `APP_UI_COLOR_*` aliases used by pages and standard shared widgets |
| [app_ui.h](../layers/apps/common/include/app_ui.h) | `app_ui_palette_t` and the page and canvas bindings for app-owned colors |
| [theme_contrast_test.c](../layers/apps/tests/host/theme_contrast_test.c) | Host checks for system contrast pairs, black canvas and surface ordering |

The profile describes the compiled system palette. Changing the review
selection alone leaves the running firmware unchanged. SVG files in
`app_theme/assets` and `apps/common/assets` carry final colors because the asset
rasterizer requires them. App-owned SVGs use their own final colors, `viewBox`
and no `currentColor`. Shared glyphs can be recolored at runtime through
`app_ui_icon_set_color()`. Launcher and weather artwork preserve their internal
color relationships.

## Role mapping

The macro names are stable across palette changes. In particular, `AZURE` and
its App alias `RAIN` select the primary action color. `WARNING` in the App
layer selects the destructive role, while `SUN` selects caution and time.

| Use | Theme token | App alias | Value |
| --- | --- | --- | --- |
| Canvas and scrim base | `VOID`, `SCRIM` | `BACKGROUND` | `#000000` |
| Grouped rows and cards | `PLUME` | `SURFACE` | `#211F1D` |
| Modal panel | `SHEET` | `SHEET` | `#2C2926` |
| Pressed surface | `PLUME_HI` | `SURFACE_HI` | `#393430` |
| Gauge, switch and bar tracks | `TRACK` | `TRACK` | `#534B45` |
| Recess | `SUNKEN` | `SURFACE_LO` | `#120F0D` |
| Divider | `HAIRLINE` | `HAIRLINE` | `#49423B` |
| Text and navigation glyphs | `INK` | `TEXT` | `#F6EFE6` |
| Supporting text | `INK_SOFT` | `MUTED` | `#C9BEB4` |
| Tertiary labels | `INK_FAINT` | `FAINT` | `#ABA197` |
| Text and icons on bright fills | `ON_ACCENT` | `ON_ACCENT` | `#24160D` |
| Primary action or active state | `AZURE` | `RAIN` | `#FFBA88` |
| Pressed primary action | `AZURE_HI` | `RAIN_HI` | `#FFCCA3` |
| Completed timers, pending changes and caution | `AMBER` | `SUN` | `#F4CE78` |
| Success | `MINT` | `SUCCESS` | `#A2D5AE` |
| Destructive action or error | `CORAL` | `WARNING` | `#FF9288` |

## App colors

An app can use one static `app_ui_palette_t` across its pages. Call
`app_ui_page_set_palette()` on a standard page or `app_ui_palette_bind()`
on a custom root before adding controls. Grouped rows, buttons, sheets and
toasts inherit colors from the nearest bound ancestor. A filled primary
button uses the local accent with the canvas color for its text or glyph.
Success, caution and destructive messages keep their semantic roles.

Artwork and content such as the Weather sky can use their own colors.
System Wi-Fi pages, brightness and volume editors, and activity cards inside
Control Center use the system defaults across apps.

## Applying system colors

- Group related readings on a tonal surface. A bright fill draws attention
  to the primary action, such as play or pause between two track controls.
- Pair an accent with a glyph, a label or a visible change of shape. Keep
  destructive consequences readable at the narrowest supported width.
- The four `*_TINT` variants are opaque backgrounds for selected items and
  status messages. Selected chips combine a tint and an outline. A modal
  scrim uses the black base with opacity set by the caller.
- Check text over the actual card, panel or pressed surface. The foreground
  on a filled primary control uses `ON_ACCENT`. Readouts and supporting
  labels use the ink roles.

## Verification

`python3 .agents/skills/design-contract/scripts/design_profile.py check-current`
compares the active profile and system header mapping. `python3 tools/agent/mt.py test apps`
runs the host contrast tests. `python3 tools/agent/mt.py py resources` checks
resource records, SVG geometry and final colors. Palette membership applies
to `app_theme/assets` and `apps/common/assets`. Follow the [visible-change workflow](verification.md)
for screenshots, interaction scenarios and builds.
