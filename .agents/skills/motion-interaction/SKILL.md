---
name: motion-interaction
description: Design direct manipulation, gestures, transitions and state feedback. Use when direction, rhythm, timing or interruption changes the experience.
---

# Motion and interaction

Choose what a person should understand from the movement. Follow a change
from its cause through its visible consequence. Decide what should stay
anchored and which relationship could be clearer in motion.

- When the hand leads, make the visible result track the input. Examine
  acquisition, direction changes, release and takeover with the
  [gesture experiments](references/gesture-semantics.md).
- When the system leads, try a path and rhythm derived from the subject.
  Compare with an immediate change during repeated use. Look for the
  moment the person is ready to act again.
- For ongoing or interrupted work, use [feedback through interruptions](references/feedback-patterns.md)
  to test whether the visible outcome still agrees with the operation.

Estimate work from the area invalidated, redraw rate, concurrent objects
and active lifetime. A small translucent change can redraw most of a scene.
Check [timed effects](references/motion-budget.md) against the target when
cost is material. Compare a cheaper expression of the same idea under load.

Use `lvgl-ui-layout` for event delivery, `ui-review` for visible state changes
and `lvgl-integration` for measured frame timing. Report observed behaviour
and remaining device questions. [Sources](references/inspiration.md)
