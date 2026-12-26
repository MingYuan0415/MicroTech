# Authoring a reusable variant

Use a profile when a set of surfaces needs shared roles or a comparison
needs a reproducible style. For a decision specific to one scene, evaluate
that scene directly.

Keep role meanings stable across themes. Revise the profile version when
a role or axis changes. Check foregrounds on backgrounds they can actually
meet, including selected and pressed states. Resolve type against each
target's loaded fonts. Keep hardware facts in the target, backed by product
evidence. Mark synthetic trials as fixtures.

Use the [schema](../scripts/design_profile.py) and [validation commands](../../../../doc/design/README.md#checks-and-evidence).
Inspect incompatibilities and downgrades. Compare the intended difference
with `python3 .agents/skills/design-contract/scripts/design_profile.py diff "$BASE" "$VARIANT"`
from the repository root using two profile IDs. Verify the [renderer mapping](../../../../doc/color-language.md)
when changing the active language. Assess appearance on matched renders.
