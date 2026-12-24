# Gesture tests

Trace one contact from the first hit to the state visible after release.
Identify who owns each axis, how to abandon the action and what happens if
a system gesture takes over.

| Input | Try | Observe |
| --- | --- | --- |
| Tap | Start over glyph, label and padding. Move outside or return after a long drag. | Only a deliberate tap activates, once. Small wobble remains tolerable. |
| Direct movement | Reverse halfway or re-grab during settlement. | The object responds from its visible position and respects limits. |
| Precision edit | Touch without moving, make a small correction, travel further, then reverse near a limit. | Fine control stays available while the full range is reachable. Feedback stays visible beyond the fingertip. |
| Shared axis | Start near a screen edge or over a nested control, then drag diagonally. | Navigation, scrolling and editing have an unambiguous handoff. |
| Interruption | Lose contact, cancel, navigate away, or change the value through another input. | The correct owner wins. A late preview cannot overwrite newer state. |

For an absolute scale, divide usable travel by the number of intervals.
Compare that distance per step with movement during an ordinary tap. If the
two are close, try a longer path, a separate fine step or relative movement.
Test a deliberate jump on a marked scale separately from grabbing its thumb.
On a relative pad, preserve the value at contact and try slow corrections
after a fast sweep. Check that durable writes follow intent independently
of pointer sample rate.

For non-touch input, test focus, activation, adjustment and escape using the
available controls.
