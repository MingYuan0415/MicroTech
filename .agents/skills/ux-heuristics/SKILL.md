---
name: ux-heuristics
description: Improve small-screen task flows, action density, navigation and recovery. Use when a frequent task feels awkward, error-prone, ambiguous or hard to undo.
---

# Task and interaction review

Follow a real task from entry through return. Identify the intended outcome,
frequency, input, and state the person expects to keep. Use the target's input
profile. `visual-design` owns composition and `ui-review` supplies interaction
evidence.

## Find the cost to the person

- **Reading and acting.** Mark what can be read, opened or changed directly.
  Try an exploratory drag over a reading. Could it accidentally edit a value
  or open a page? Count competing gestures separately from visible facts.
- **Frequency and precision.** Compare the cost of an extra step with the
  cost of an imprecise adjustment. Keep related repeated actions within
  reach. Give precision tasks enough travel and a visible value throughout
  contact. Check a short correction, overshoot, reversal and cancellation.
- **Recognition.** Prefer a familiar icon when its meaning survives without
  explanation. Preserve the object, consequence and explicit choice where a
  wrong guess matters. Compare the action someone expects with what a tap does.
- **Navigation.** Distinguish leaving a page, dismissing an overlay and
  cancelling a draft. Check whether the visible route back is discoverable
  and whether another control would add value. Test the actual input path,
  including focus order on non-touch devices.
- **Recovery.** Interrupt the task with a failure, external update or return
  from another page. Check what was saved, what stayed editable and how to
  recover after missing transient feedback. Confirm destructive consequences
  before commitment or provide a reliable undo.

## Recommend the smallest useful change

Explain which step costs time, precision or confidence, what would improve it,
and how to verify the outcome. Prefer a simpler path when it preserves user
control. Separate observed failures from predictions and visual preferences.
For requested scoring use [severity and scoring](references/severity.md).
[Sources](references/inspiration.md)
