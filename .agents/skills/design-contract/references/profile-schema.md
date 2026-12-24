# Authoring a reusable design variant

Start with the difference the new direction should make perceptible.
A palette change alone may be enough. If the change belongs to a particular
scene, test it there first. Use a shared profile when several surfaces need
the same roles or a comparison needs a reproducible style.

## Choose the source of each fact

| Decision | Where to work |
| --- | --- |
| Visual character, semantic roles, contrast pairs and relative scales | A style profile. Keep the identity stable for revisions and bump the version when a role or axis changes. |
| Physical display or input and rendering budget | A target profile backed by the board and product evidence. Mark synthetic trials as fixtures. |
| Actual colours, typography or asset mapping | The owning renderer and its checks. Use [colour mapping](../../../../doc/color-language.md) for integration. |

Consult [the executable schema](../scripts/design_profile.py) for fields,
allowed axes, thresholds and compatibility checks. Preserve the meaning of
semantic roles across themes. Verify foregrounds on the backgrounds they can
actually meet, including pressed and selected treatments. Resolve relative
sizes against each intended target's font inventory and input.

## Validate a proposed change

From the repository root, use the profile IDs as `BASE` and `VARIANT`.

```sh
python3 .agents/skills/design-contract/scripts/design_profile.py validate
python3 .agents/skills/design-contract/scripts/design_profile.py diff "$BASE" "$VARIANT"
python3 .agents/skills/design-contract/scripts/design_profile.py check-current
```

`validate` checks schema and pair compatibility. Inspect capability warnings
and expected incompatibilities. `diff` describes axis and role changes without
a minimum count. `check-current` checks the active mapping against the
renderer headers. A visual comparison requires rendered evidence from the
corresponding implementation.
