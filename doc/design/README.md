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

Profiles coordinate recurring elements. An open brief can use its own
composition, palette, proportions and motion while keeping shared navigation
and action meanings familiar. Check legibility, focus, state recognition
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
| `panel_368x448_touch_60hz`, `panel_320x480_touch_30hz`, `panel_480x480_touch_30hz` | Supported renderers |
| `generic_constrained` | Unknown-device fallback |
| `panel_240x320_touch_30hz`, `panel_480x480_touch_60hz`, `panel_128x64_mono_keypad` | Synthetic test targets |

A supported renderer identifies what can be rendered. Visual quality needs
its own evidence. [Current UI review guidance](current-ui-findings.md) links
representative surfaces to their implementations and tests.

`target.resources` sets the hard rendering budgets. A target with round lit
corners records the nominal mask radius and its content inset under
`display.outline`; `resolved.content_bounds` gives the rectangle for visible
text and interactive bounds. Full-bleed backgrounds may still use the display
edge. Geometry originates in the board's panel drawing and is checked against
the target by the configuration tests. `resolved` includes
the selected style's preferences. Touch uses the larger physical minimum
converted with the target DPI, rounded up. Non-touch targets have no touch
minimum. The motion reference uses the lower level and smaller duration
and object limits. Its live effects require both style and target support.
An app can depart from a style within the target's capabilities. For effects
baked into artwork check the image size, update cost and fallback separately.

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
  checks a composed `sim.tree` and its matching context. With `TREE` and
  `CONTEXT` set to those JSON paths, run from the repository root

```sh
python3 .agents/skills/aesthetic-review/scripts/style_audit.py \
    --tree "$TREE" --context "$CONTEXT" --check
```

The audit checks declared identities, composed viewport size, flat-fill
contrast, estimated reach and distinct known image IDs. It skips hidden and
off-screen subtrees. The heading size is a proxy for large text. Verify
actual pixels for overlapping layers, artwork and custom draws. Unknown
image IDs require a source check. Use live hit tests on composite controls,
custom targets and individual matrix keys. A raw tree lacks profile identity.

[Motion checks](../../.agents/skills/motion-interaction/references/motion-budget.md)
use target limits for duration, peak simultaneous objects and live effects.
Older contexts without target resources fall back to the resolved limits.
Measure custom effects, loops and redraw cost on the intended device.

Both tools return 2 with `--check` for findings or malformed input.
Grouped or individual advisories call for inspection. Add `--compare-style`
to include palette, radius, spacing and accent differences in the tree audit
or motion reference overruns in the plan check. The tree audit accepts
`--no-spacing` to omit padding from that comparison. Use
[design evaluation](evals/rubric.md) to judge the experience.
