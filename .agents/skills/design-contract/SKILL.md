---
name: design-contract
description: Resolve real display, input and resource constraints for a GUI brief or capture. Use to select, compare or maintain a design profile or target.
---

# Design contract

Establish what can be rendered and operated. Let `visual-design` choose the
composition and `aesthetic-review` judge the visual result. Keep product facts
in their manifests and implementation details in the owning modules.

## Resolve the relevant context

Use [the resolver](scripts/design_profile.py) from the repository root.
Choose the command matching the evidence. Set `PRODUCT` to the intended
product ID, `BUILD_CONTEXT` to the capture manifest and `CONTEXT` to a local
output path.

```sh
python3 .agents/skills/design-contract/scripts/design_profile.py select \
    --mode design --product "$PRODUCT" --output "$CONTEXT"
python3 .agents/skills/design-contract/scripts/design_profile.py select \
    --mode current --build-context "$BUILD_CONTEXT" --output "$CONTEXT"
```

- Use [product manifests](../../../products/README.md) to identify affected
  targets. For shared interfaces compare the distinct constraints. The
  narrowest display and the largest physical touch requirement can affect
  different products.
- For an explicit visual direction, pass `--profile` when a matching profile
  exists. For a concept without a product use `--target` when known. Reserve
  the generic fallback for genuinely unknown geometry or deliberate trials.
- Check the selection sources. Resolve conflicting product, version or panel
  evidence before relying on the result. [Selection and command details](../../../doc/design/README.md)
  cover environment overrides, older artifacts and validation.

## Apply the context

Use the target for geometry, input, colour mode and resource budgets.
Preserve readable contrast, effective reach, distinguishable states and
recovery in every direction. Check font availability, motion limits and
effect downgrades before committing to a treatment.

Use the profile to coordinate recurring visual roles and compare alternatives.
A user brief or scene may call for a local palette or different proportions.
Verify the actual cost, contrast and fallback of that treatment. Keep a
local decision local unless the task changes the shared language.

For reusable variants see [profile authoring](references/profile-schema.md).
Carry the product, resolved IDs and versions, relevant tradeoffs and remaining
uncertainty into implementation or review. [Sources](references/inspiration.md)
