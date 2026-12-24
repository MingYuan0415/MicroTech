# Design contract

This directory owns design references, target budgets and evaluation cases.
The [product manifests](../../products/README.md) bind products to targets.
The [colour mapping](../color-language.md) and the renderer own the shipped
appearance. Resolving a profile has no effect on running firmware.

## What each input means

| Input | Role |
| --- | --- |
| User brief | Intended experience, identity and any explicit style choices |
| [Style profiles](profiles/) | Reusable roles, scales and defaults for surfaces, density, decoration and motion |
| [Target profiles](targets/) | Geometry, input, colour mode, refresh, font inventory and resource ceilings |
| [Resolver](../../.agents/skills/design-contract/scripts/design_profile.py) | Schema, compatibility, minimum contrast and touch checks, effective scales and motion limits |

Profiles coordinate recurring elements. A scene, artwork or data display can
use local colours and proportions. Check legibility, focus, state recognition
and resource use in context. Reusable roles and changes to the shared
language belong in the profile and its renderer mapping.

## Selection order

Use the product that owns the page when planning, and the verified build
manifest when reviewing a capture. For shared work compare the distinct
affected target profiles. For example, from the repository root run

```sh
python3 .agents/skills/design-contract/scripts/design_profile.py select --product p4_reference
python3 .agents/skills/design-contract/scripts/design_profile.py select --product s3_reference --profile paper_light
python3 .agents/skills/design-contract/scripts/design_profile.py select --mode current \
    --build-context build/sim-gate/p4-fake/build-context.json
```

The last example requires that simulator artifact. Both `design` (default)
and `current` accept `--product`, `--build-context`, `--target` and `--profile`.
Use `--output PATH` to save a local JSON context. `selection` records the
mode, sources and product when known.

1. An artifact binds the product, design target and panel geometry. An
   explicit product reads `MT_PRODUCT_DESIGN_TARGET` from its manifest.
   Conflicting bindings or explicit targets fail. For an older artifact
   missing a target, supply `--target` from the matching product revision.
2. Without a binding, target precedence is `--target`, `DESIGN_TARGET`, then
   the [active selection](active.json) for `current` mode. Unknown geometry
   falls back to `generic_constrained`.
3. Style precedence is `--profile`, `DESIGN_PROFILE`, then the active profile
   for a supported target or `current` mode. An unbound design or synthetic
   design target otherwise uses `neutral`. The active style supplies a
   renderer reference for planning. Review the style actually captured.
4. The resolver checks applicable active version pins. It rejects unknown IDs,
   incompatible colour modes and insufficient refresh. Inspect `findings`
   for unsupported typography or downgrades.

## Profiles and targets

| Style | Use |
| --- | --- |
| `warm_dark` | Active renderer mapping |
| `neutral` | Fallback for independent exploration |
| `dark_sparse`, `paper_light`, `mono_industrial`, `soft_playful` | Comparison and compatibility fixtures |

| Target | Use |
| --- | --- |
| `panel_368x448_touch_60hz`, `panel_320x480_touch_30hz` | Supported renderers |
| `generic_constrained` | Unknown-device fallback |
| `panel_240x320_touch_30hz`, `panel_480x480_touch_60hz`, `panel_128x64_mono_keypad` | Synthetic test targets |

A supported renderer identifies what can be rendered. Visual quality needs
its own evidence. [Current UI review guidance](current-ui-findings.md) links
representative surfaces to their implementations and tests.

`target.resources` describes target capability. `resolved` gives the effective
values for the chosen combination. The touch minimum uses the larger of the
style and target requirements converted with the target DPI, rounded up.
Non-touch targets have no touch minimum. Motion uses the lower level and
the smaller duration and object limits. Live effects require both the style
and target to allow them. Distinguish live rendering work from colour already
in an image. Check the memory, update frequency and fallback of any rasterized
scene separately. An image can still exceed the target budget.

## Checks and evidence

```sh
python3 .agents/skills/design-contract/scripts/design_profile.py validate
python3 .agents/skills/design-contract/scripts/design_profile.py check-current
python3 tests/run_python_tests.py design-skills docs skill-tools
```

- `validate` checks the schema and all profile/target pairs. The
  [matrix](evals/matrix.json) records expected successes, downgrades and
  incompatibilities. `diff` reports changed style axes and colours for any
  two profile IDs. `check-current` compares the active version, mapped roles,
  aliases and metrics with the owning C headers.
- [Style audit](../../.agents/skills/aesthetic-review/scripts/style_audit.py)
  checks a composed `sim.tree` and its context. It skips hidden or off-screen
  subtrees and estimates clickable bounds with extended padding. A toggle
  may share its row's tap action. Check that in the simulator. Sliders and
  rollers use their own bounds. Flat-fill contrast uses the resolved heading
  size as a line-height estimate for large text. Other findings cover image
  counts, unknown images and declared identity mismatches. Composed captures
  also expose the screen dimensions for comparison with the target. A raw
  tree lacks profile metadata. Verify the capture independently.
- `--check` exits 2 on findings or malformed input. Grouped `advisories` give
  a sample node and count for palette, radius, padding and accent differences,
  composite toggles or text over artwork. `--no-spacing` suppresses padding
  advice. Inspect actual pixels over changing images and translucent surfaces. The tree
  cannot prove custom drawing, glyph contrast, physical reach, clipping by
  every ancestor, resource bytes or interaction quality.
- [Motion checks](../../.agents/skills/motion-interaction/references/motion-budget.md)
  validate the modeled plan. [Design evaluation](evals/rubric.md) compares
  outcomes against the task and evidence. Neither tool scores appearance
  from prose.
