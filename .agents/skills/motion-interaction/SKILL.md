---
name: motion-interaction
description: Design and test press feedback, gestures, continuous controls and transitions on resource-constrained displays. Use when timing or touch behaviour changes.
---

# Motion and interaction

Choose how the interface acknowledges input and communicates change.
Use `lvgl-ui-layout` for event propagation and `lvgl-integration` for display
timing or flush behaviour.

## Choose by effect on the task

- Identify the moment that needs feedback. A press can respond immediately
  while the operation waits for release or confirmation. Keep the result
  distinguishable after the motion stops.
- Compare instant feedback with a short transition when spatial continuity
  or a state change is hard to follow. Try rapid repetition and reversal.
  Keep the version that communicates more without delaying the next action.
- For direct manipulation, define acquisition, direction lock, preview,
  commitment and cancellation. See [gesture tests](references/gesture-semantics.md).
  For interrupted operations, see [feedback patterns](references/feedback-patterns.md).

## Estimate and test cost

Use `design-contract` for the intended target and profile. Consider invalidated
area, simultaneous objects and redraw frequency. A small property change
on a large translucent surface can cost more than moving a small opaque glyph.
Compare a cheaper treatment where time or memory is tight.

Use the [budget check](references/motion-budget.md) when adding timed effects
or evaluating concurrency. A static press treatment needs no animation plan.
Check the actual state sequence with `ui-review`, including interruption,
re-entry and low-cost fallback. Report observed behaviour and remaining
hardware timing or power questions. [Sources](references/inspiration.md)
