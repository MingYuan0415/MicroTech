---
name: ux-heuristics
description: Evaluate MicroTech task flows, labels, errors, navigation and cognitive load with Nielsen and Krug usability heuristics. Use for UX review, usability audits, empty/error/loading-state design, and product-level decisions that are not primarily visual styling.
---

# MicroTech UX Heuristics

Use this skill when the question is “can a person complete the task?” rather
than “does it look right?”. It is style-independent: the same flow gets the
same usability verdict in every profile.

## Sources of Truth

- Read the page/flow contract and the target profile's input capabilities.
- Use `visual-design` for visual hierarchy and `aesthetic-review` for visual
  execution; this skill owns task clarity and recoverability.
- Use `ui-review` for the simulator evidence of a flow.
- `references/inspiration.md` records provenance and scope.

## Workflow

1. **Define the task.** Who is doing what, how often, with which input, and
   what counts as success. If the brief does not say, state your assumption.
2. **Walk the flow.** Entry point, primary action, confirmation, error,
   cancellation, return path. Include the state the person expects to survive.
3. **Assess usability.** For a focused question, apply the relevant heuristics
   from `references/nielsen.md` and explain the issues and fixes. For a formal
   audit or a requested score, assess all ten, scoring each applicable heuristic
   and marking the rest `n/a`.
4. **Check clarity.** Apply the relevant tests in `references/krug.md` for
   self-evidence, scanning, orientation and concise copy.
5. **Check target input.** Touch target, keypad/encoder path, one-hand reach,
   and whether a gesture-only action has a visible alternative.
6. **Rank by severity.** Use `references/severity.md`. A blocker is a task that
   cannot be completed or recovered; a major issue costs confidence or time.
7. **Hand off.** Separate product-flow fixes from visual fixes. Do not prescribe
   a style.

## Review Areas

Separate what people need to read from what they can change. Walk through
one frequent task from entry to return. Keep related, frequently repeated
actions directly available and move infrequent alternatives into a clear
choice. Test whether an exploratory drag over a summary can change a value.
Use familiar icons for unambiguous actions. Preserve the object, consequence
and explicit choice in destructive confirmations or unfamiliar operations.

- **Visibility of status** — does the page say what is happening?
- **Match to the user's language** — labels use product/user terms, not system
  internals.
- **User control** — back, cancel, undo, retry, dismissal.
- **Consistency** — same term, same action, same location.
- **Error prevention** — constraints, defaults, confirmation for destructive
  actions.
- **Recognition over recall** — visible options, not memorised codes.
- **Flexibility** — shortcuts for experts, simple path for novices.
- **Aesthetic and minimalist design** — only relevant information; one primary
  action.
- **Feedback duration** — can someone who missed a brief receipt still tell
  whether the action succeeded? Keep actionable errors and recovery steps
  available until the person can act. Verify that feedback preserves the
  current task and input focus.
- **Error recovery** — what happened, what was preserved, what to do next.
- **Help/documentation** — contextual, task-focused, searchable where relevant.

## Prohibited

- Do not turn a visual preference into a usability finding.
- Do not assume hover, keyboard or a large screen when the target does not have
  them.
- Do not add a modal as the first answer to a flow problem.
- Do not demand more features when removing a step would solve the task.
- Do not claim a flow works from source reading alone; use simulator evidence
  or mark it `UNVERIFIED`.

## Handoff

Report the task, the input mode, any required scores, the severity-ranked
findings, and which findings are product-flow vs visual vs implementation.
