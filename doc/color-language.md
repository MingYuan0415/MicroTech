# Emissive Color Language (AMOLED)

The 368x448 SH8601A on the ESP32-S3 board is an emissive panel: a `#000000`
pixel is fully off. The whole UI therefore organizes color around "light is
hierarchy" — contrast, power, and visual quality all come from sparse emission
on a dark canvas rather than from lifted gray blocks.

The ESP32-P4 320x480 IPS target uses the same semantic tokens and dark canvas
for visual continuity, but it is a backlit non-emissive panel: black pixels do
not switch off the backlight, and contrast/bloom behavior differs from the
AMOLED target. Treat the token mapping as shared and judge power and bloom per
target profile.

## Single Source

In C source, raw color values may appear only in
`layers/app_manager/app_theme/include/app_theme_colors.h`
(`APP_THEME_COLOR_*`). Mapping inside the layers:

- `app_core` (task switcher, back gesture) includes that header directly;
  `app_core` REQUIRES `app_theme` and has no extra dependency.
- The app layer's `layers/apps/common/include/app_ui_theme.h` is a thin alias
  layer, `APP_UI_COLOR_*` → `APP_THEME_COLOR_*`; each App's own `*_COLOR_*`
  internal aliases point at it in turn. Page code must not contain color
  literals.
- Host regression: `layers/apps/tests/host/theme_contrast_test.c` asserts the
  minimum contrast ratio of every fg/bg pair against WCAG relative luminance and
  pins the language invariants such as a true-black canvas and a monotonic
  lightness ramp. Run it before adjusting the palette to predict a mismatch.

The built-in `*.svg` assets are a non-code exception: the rasterizer requires
final colors and rejects `currentColor`, so each file bakes the same hex values
as the token set. When a token changes, refresh every built-in SVG in the same
change. Shared `ui_*.svg` glyphs remain runtime-recolored through
`app_ui_icon_set_color`; App icons and weather icons keep their multi-color
relationships.

## Palette

`dark_sparse` v2 uses the **Aurora Violet** palette: a cool violet primary
accent on a deep violet-grey tonal surface ramp, with gold time, teal success
and rose danger signals. The `AZURE` macro name is historical and kept for
source compatibility; its current value is violet.

| Role | Token (`APP_THEME_COLOR_*`) | Value | Notes |
| --- | --- | --- | --- |
| Canvas | `VOID` | `#000000` | Full-screen background; pixels off, mean luminance is power |
| Card | `PLUME` | `#1E1B2E` | Sparse dark layer, only where grouping is needed |
| Sheet | `SHEET` | `#221F34` | Modal sheet; above PLUME |
| Pressed base | `PLUME_HI` | `#2C2740` | Press **brightens**, never darkens; selected chips use `RAIN_TINT` + outline |
| Control track / icon well | `TRACK` | `#36304D` | Slider/switch tracks; home quick app icon wells |
| Reserved recess | `SUNKEN` | `#0F0D17` | No current C consumer; reserved for deeper recess |
| Hairline | `HAIRLINE` | `#2E2844` | 1 px dividers and non-semantic graphics; back-gesture indicator uses `PLUME_HI` |
| Primary text | `INK` | `#EDEAF6` | 17.7:1 on VOID; deliberately below pure white to control bloom |
| Secondary text | `INK_SOFT` | `#B0AAC2` | 9.4:1 on VOID |
| Tertiary text | `INK_FAINT` | `#8E86A3` | 6.1:1 on VOID; 4.9:1 on PLUME; 4.6:1 on SHEET; 4.1:1 on PLUME_HI |
| Text on accent | `ON_ACCENT` | `#0D081A` | Text and icons on any bright accent fill; 7.2:1 on AZURE |
| Primary accent (violet; historical token name `AZURE`) | `AZURE` | `#A78BFA` | Actions, active state, charging; 7.7:1 |
| Time/standby (gold) | `AMBER` | `#FFC857` | Sun, waiting, time semantics; 13.7:1 |
| Success | `MINT` | `#5EEAD4` | Success, target met; 14.2:1 |
| Danger | `CORAL` | `#FF7A9C` | Destructive actions, faults; 8.5:1 |

`app_ui_theme.h` keeps historical names (`RAIN`=AZURE, `SUN`=AMBER,
`WARNING`=CORAL, and so on). `APP_UI_COLOR_WARNING` is therefore the historical
danger alias, not the semantic warning role; use `APP_UI_COLOR_SUN` for the
amber warning role and document the mapping when a profile declares it. Warning
banners use an accent tint, not a background token (see below).

## Usage Rules

1. **Use the profile ramp**: VOID → PLUME → SHEET/PLUME_HI → TRACK, with
   HAIRLINE for separators; do not invent a grey outside the profile.
2. **Selected = tint + outline**: use a pre-mixed accent tint (`*_TINT`) at
   `LV_OPA_COVER` with a 1 px accent border at `LV_OPA_COVER`; never use a solid
   gray block for selection. The weather alert banner is a separate tinted alert
   surface with a leading glyph, not an accent-bordered chip.
3. **Press brightens**: the press state takes the brighter step (`PLUME` →
   `PLUME_HI`); on an emissive panel the feedback is "lit up".
4. **On accent, use only `ON_ACCENT`**: switch knobs in the checked state,
   inverted button text, and similar use near-black to guarantee ≥7:1.
5. **Spend brightness on information**: no large, permanently bright blocks across
   the viewport; text uses INK instead of pure white; static chrome (dial hands,
   switcher bar) emits only through thin strokes to reduce differential aging
   (burn-in) risk.
6. **Never carry semantics by hue alone**: an accent state also has an icon or
   text; the four hues are fixed to action/time/success/danger with no second
   meaning.

## Verification

A palette-level change must pass `theme_contrast_test` (host) +
`sim/ci/run_ci.sh` and generate/read the current GUI snapshots with
`sim/tools/review_pages.py`; snapshots are review artifacts, not a stored
palette baseline.
