---
name: visual-design
description: Design or refine the composition, typography and visual identity of a small-screen interface. Use for new pages, a restyle or a request for more polish.
---

# Visual design

Turn the brief into a visual decision that can be tested at display size.
Use `lvgl-ui-layout` for implementation mechanics and `ux-heuristics` when
the task itself is hard to complete.

## Choose a direction

1. Identify what someone needs to recognize at a glance, what they may
   compare, and what they must be able to change accurately. A glanceable
   screen may have no primary action.
2. Read the actual target's geometry, input and resource budget through
   `design-contract`. Treat its style profile as a starting point. Preserve
   explicit user choices, including a requested departure from the theme.
   Take interaction conventions from nearby pages where continuity helps.
3. For a substantial redesign, compare plausible compositions with the same
   real content. Vary what occupies the space, where the eye lands and how
   far a finger travels. Choose the version that improves the task and name
   its main tradeoff. A local polish fix can go straight to the affected region.

## Develop the strongest idea

- For dense information, related controls or precision input, use
  [composition](references/composition.md) to decide what shares the screen.
  When space is tight, add up real line heights, gaps and touch areas.
  If an editor expands, identify what yields space and what stays in reach.
- For polish or a distinctive mood, use [type, colour and icons](references/type-color.md).
  Imagine the page without its title or logo. Which shape, scale, texture or
  arrangement helps someone recognize the subject? Familiar tools can rely
  on careful proportions alone.
- Try the idea with the longest meaningful label, the heaviest data state
  and a missing asset or value. Preserve the reading order and useful space
  under stress. Check which of those states the feature can actually reach.

## Refine in context

When implementing, inspect the rendered result at native size with `ui-review`.
Use `aesthetic-review` to locate the largest remaining visual weakness.
Change the relationship causing it and compare matched captures. Retain
improvements that hold up across affected states and targets.

For a design-only request, describe the composition, the interaction it
supports and the most useful test once rendered. Mark unresolved feasibility
or evidence gaps. [Sources](references/inspiration.md)
