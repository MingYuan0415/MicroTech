---
name: design-contract
description: Resolve product and capture constraints for GUI work. Use to check a target, compare shared styles or author a reusable design profile.
---

# Design contract

Give `visual-design` or `aesthetic-review` a verified canvas and operating
limits. Use the [resolver and selection rules](../../../doc/design/README.md#selection-order)
from the repository root. Select by product for planning and by build
context for a capture. Check the selected sources, versions and findings.
Resolve conflicting panel evidence before using the result.

- Read geometry and input from `target`, hard rendering budgets from
  `target.resources` and the effective reach and contrast checks from
  `resolved`. Compare distinct [product](../../../products/README.md)
  targets for shared work. The tightest screen and the largest physical
  touch requirement can belong to different devices. When `display.outline`
  is present, `resolved.content_bounds` is the area for visible content and
  hit targets; the display edge remains available to full-bleed backgrounds.
- Apply the user's direction within those limits. Carry shared navigation
  and action meanings across apps. The active profile describes the
  renderer's vocabulary. Its scales, colours and motion preferences are
  references for local design. An open concept can have its own language.
- For a named style use `--profile` and check what the renderer actually
  supports. For changes shared across surfaces see [variant authoring](references/profile-schema.md).

Carry the target, relevant tradeoffs and unverified assumptions into the
next decision. Identify any fixture used in place of real device evidence.
[Sources](references/inspiration.md)
