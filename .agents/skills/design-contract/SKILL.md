---
name: design-contract
description: Resolve, validate, compare and switch MicroTech design profiles and target profiles. Use when choosing a visual language, adding a style variant, changing target capabilities, or when another design skill needs a profile/target context before planning or reviewing UI.
---

# MicroTech Design Contract

The design contract separates three things that must not be conflated:

1. **Universal floor** — contrast, touch targets, readable text, state clarity,
   error recovery. These apply to every style and target.
2. **Style profile** — a named visual language: surface model, depth model,
   density, corner scale, type scale, decoration and motion level.
3. **Target profile** — display, input and resource capabilities: geometry,
   DPI, colour mode, refresh rate, CPU/RAM class, motion and asset budgets.

A page is always resolved against `(style profile, target profile)`.
The active selection describes the shipped style. A profile can change
density, spacing and emphasis independently of which tasks share a screen.
Evaluate information density and the number of competing input targets
separately, especially on the smallest supported touch panel.

## Sources of Truth

- `doc/design/README.md` explains the contract and current implementation limits.
- `doc/design/profiles/*.json` are style profiles.
- `doc/design/targets/*.json` are target capability profiles. A product
  manifest (`products/<product>/product.cmake`) binds its
  `MT_PRODUCT_DESIGN_TARGET` to one of them; the board manifest owns the
  physical display facts, not the design budget.
- `doc/design/active.json` selects the current project pair for review only.
- `scripts/design_profile.py` is the only supported resolver and validator.
- `references/inspiration.md` records provenance and scope.

Read the owning profile and target before changing a page. Do not copy hex
values or pixel values from the current theme into a page or another skill.

## Workflow

1. **Resolve a context.** Reuse a verified context only when the selection mode,
   all inputs (including profile and target versions) and the reviewed artifact
   are unchanged. Otherwise select again. `select` already calls `resolve`;
   use `resolve` alone to inspect a specific pair outside a selection workflow.

   For a proposed design, run `select --mode design`. This mode
   uses the explicit argument first, then the environment variable, then
   `neutral` + `generic_constrained`. For a rendered UI review, use
   `select --mode current --build-context <build-context.json>` with the
   manifest matched to the capture by `ui-review`. The artifact identifies
   the product and design target. Confirm the selected style against what was
   rendered. For a legacy manifest, supply `--target` from the matching
   product revision. For a source-only review, use `select --mode current` and
   pass `--target` from the product manifest for a product-specific review.
   Preserve the selection sources with the evidence.
2. **Read the resolved context.** It contains semantic colours, space/radius/type
   scales, minimum touch size, motion budget, effect permissions and any
   downgrade findings. Treat the resolved values as the design input.
3. **Author a new style when needed.** Follow `references/switching.md`, copy
   `neutral.json`, set `fallback` to `false` (only `neutral` may set it true),
   change the style axes and roles, keep the schema version, run `validate`,
   then run `diff` against an existing profile. A new style
   that only changes colours is not a new style; at least three style axes
   must differ.
4. **Validate changes to the contract, profiles or targets.** An ordinary page
   review uses its selected pair, not the entire matrix. `validate` checks schema, role completeness,
   contrast pairs, monotonic scales, motion budget and all profile × target
   pairs (`pairs` in its JSON output). Expected incompatibilities such as a
   colour profile on a mono target are reported with their error code.
5. **Record the context in the handoff.** Every design or review output must
   name `profile_id`, `profile_version`, `target_id` and any downgrade findings.

## Commands

```bash
python3 .agents/skills/design-contract/scripts/design_profile.py validate
python3 .agents/skills/design-contract/scripts/design_profile.py resolve \
    --profile paper_light --target panel_240x320_touch_30hz --output .cache/design-context.json
python3 .agents/skills/design-contract/scripts/design_profile.py select --mode design
python3 .agents/skills/design-contract/scripts/design_profile.py select --mode current --build-context <build-context.json>
python3 .agents/skills/design-contract/scripts/design_profile.py diff paper_light soft_playful
python3 .agents/skills/design-contract/scripts/design_profile.py check-current
```

`check-current` reads the selected profile and version from
`doc/design/active.json` and compares the mapped roles and metrics with their
owning C headers. `--profile` selects an explicit file for comparison.

## Switching Rules

- Explicit IDs select the intended design. In a capture review the target must agree with the artifact and panel geometry.
- Environment variables are the second choice for CI or temporary sessions.
- `select --mode design` never reads `active.json`; with no explicit or
  environment pair it falls back to `neutral` + `generic_constrained`.
- `active.json` is the current UI review subject, not a design baseline.
  Only `select --mode current` may select it.
- In `current` mode, `active.json` version pins must match the loaded
  profile/target; a mismatch is `VERSION_MISMATCH`, not a silent upgrade.
- Unknown or missing profile/target must fail with `UNKNOWN_PROFILE` or
  `UNKNOWN_TARGET`; do not guess and do not reuse the previous context.
- A style profile may declare `requires.color_modes` and
  `requires.min_refresh_hz`. If the target cannot satisfy them, stop and report
  `COLOR_MODE_UNSUPPORTED` or `REFRESH_TOO_LOW`.
- Motion is resolved as `min(style.motion_level, target.max_motion_level)`.
  Record `MOTION_DOWNGRADED` when the target caps the style.
- Shadow, blur and gradient permissions are the intersection of style rules
  and target capabilities. Record `EFFECT_DOWNGRADED` when the target removes
  an effect.

## Prohibited

- Do not create a profile with raw values copied from a page.
- Do not add a new style axis outside `references/profile-schema.md` without
  updating the schema, validator, tests and all profiles.
- Do not claim that a synthetic target is supported hardware. `supported` must
  remain false for fixtures.
- Do not use the current panel geometry or current palette as an implicit
  fallback.
- Do not add CMake/Kconfig gates for design profiles; this is a skill and test
  contract, not a build gate.

## Handoff

Report the resolved pair, the scale values in semantic terms, any capability
downgrade, and the remaining implementation limits (for example, a type scale
that cannot be mapped to the current font roles).
