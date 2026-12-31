---
name: visual-design
description: Create a distinctive small-screen experience or refine its visual expression. Use for new interfaces, art direction, restyling and visual polish.
---

# Visual design

Find a visual idea that makes this particular experience work. Honour the
brief, including a plain tool, a shared system treatment or a local repair.
For a repair, work directly on the relationship that breaks.

## Find the idea

Start with the material. What changes as someone uses the app? What might
they feel, anticipate, compare or manipulate? Look for a relationship in the
content that could organize the whole view. Consider what deserves the
screen when nobody is touching it.

Get the actual canvas, inputs and rendering limits from `design-contract`.
Keep familiar navigation and the meaning of shared actions. For an open
brief, choose the app's own proportions, palette, imagery and movement.
Consult adjacent pages for the conventions the user will carry across.

## Challenge the first composition

For open work, imagine the same real content organized by a different idea.
Change what occupies space, how information is represented or what responds
to the hand. If both versions could trade labels with an unrelated app,
look again at the subject. [Spatial experiments](references/composition.md)
can help when the first idea feels familiar or crowded.

Choose by the effect on the person. A sparse instrument, a dense reading
and an expressive scene can each be right. Keep the strongest idea legible
through the most revealing state change. Use [optical refinements](references/type-color.md)
where the idea loses clarity or character at display size.

## Try to break it

Walk the most demanding action from discovery to return. What stays visible
under the hand, during an interruption or when an urgent state arrives?
Check that a person can tell what changed and correct a small mistake.

For a tight layout, add up real line heights, gaps and usable hit areas
against the target. A mark proportional to data may be too small to tap.
When the target has a rounded display outline, compose titles, actions and
image subjects inside its content area. Background colour and deliberate
full-bleed imagery may follow the physical outline; a corner is not a place
for essential text, a control or part of a tap target.
Try the longest distinguishing text and a missing value. Show what yields
space, what remains reachable and how to see any hidden detail. Treat sample
values as examples unless the brief or data contract makes them limits.

## Follow through

For a concept, describe the resulting view, its behaviour and the tradeoff
that determined the choice. Identify any uncertain implementation cost.
For implementation, carry the intended relationships into `lvgl-ui-layout`
and inspect native-size evidence via `ui-review`. Bring in `aesthetic-review`
for an independent critique when needed. [Sources](references/inspiration.md)
