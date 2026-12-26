# Evaluating design guidance

Use the [cases](cases/) to test whether a skill helps someone make a better
decision. The [matrix](matrix.json) tests resolver compatibility. A matrix
result cannot assess a composition.

## Compare outcomes

1. Give the author the brief, actual input and the intended target or product.
   Provide a style if the brief selects one. For the unknown-device case, omit
   those hints. Keep the review questions for the evaluator.
2. When testing a revision, compare independent attempts with the same content,
   constraints and evidence. Withhold which version produced which result
   where practical. A concept can be assessed for feasibility and reasoning.
   A rendered comparison needs matched screenshots and relevant interactions.
3. Apply the case's review questions. For each meaningful difference give
   evidence and explain its effect. Mark unavailable evidence as unverified.
   Compare the following dimensions where relevant.

| Dimension | Evidence of improvement |
| --- | --- |
| Fit to the brief | The proposed hierarchy or visual character advances the intended task and respects explicit user choices. |
| Craft | Text, imagery, symbols, rhythm and optical alignment hold up with real content across relevant states. |
| Control | Common actions remain accessible. Precision, interruption, cancellation and return work with the available input. |
| Feasibility | Geometry, physical touch size, type inventory, update cost and fallback fit the target. |
| Judgment | The reviewer distinguishes a verified defect from a preference and identifies a useful experiment for uncertain claims. |

State which attempt worked better, where the result was equivalent or
inconclusive and which tradeoffs remain. Treat loss of required content,
unreachable actions or unsupported claims as substantive regressions.
An alternative style can improve the outcome even if it uses different
colours, proportions or control groupings.

## Open briefs and controls

Use the `open-*` cases together to compare apps under the same hardware
constraints. Give each author the target, actual input and brief. Leave
the visual direction and spatial structure open when the case omits a
profile and archetype. The compatibility matrix exercises named pairs
separately. Keep example implementations and review questions out of the
author's prompt.

For a revision, run each version independently with the same model,
content and output budget. Hide version labels and randomize which set is
shown first. Compare each pair, then look across each set. Which decisions
belong to the subject? Where does a repeated arrangement help orientation,
and where could the same screen be reused by swapping text and icons?
Check the `control-*` cases for restraint on a local repair, fidelity to an
explicit style and efficiency in a simple tool.

Judge critiques independently using the same original captures. Ask which
observations can be verified in the image, which require interaction and
which proposed experiment would clarify the decision. Retest material
regressions on fresh tasks after revising the guidance.

## Optional evidence check

From the repository root, set `CASE` to a case JSON file and `OUTPUT` to the
saved response or resolver/audit output.

```sh
python3 doc/design/evals/check_output.py --case "$CASE" --output "$OUTPUT"
```

The helper lists the review questions and checks declared JSON identifiers
or resolution errors where available. Only identifiers declared by the
case are compared. It exits 1 for empty input or conflicting
claims and 2 for input errors. Exit 0 means `needs_review`. Free-form answers
have no required wording, score or automatic visual verdict. Keep review
artifacts local.
