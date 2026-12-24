# Checking an animation budget

Use `CONTEXT` from `design-contract` and a local JSON plan at `PLAN`.
Run from the repository root.

```sh
python3 .agents/skills/motion-interaction/scripts/motion_budget.py \
    --plan "$PLAN" --context "$CONTEXT" --check
```

Example plan for an occasional surface. Replace timings with values that
fit the resolved budget and the purpose.

```json
{
  "items": [
    {"id": "open", "trigger": "open", "mechanism": "lv_anim",
     "property": "translate_y", "duration_ms": 100, "objects": 1,
     "exclusive_phase": "enter"},
    {"id": "close", "trigger": "close", "mechanism": "style_transition",
     "property": "opacity", "duration_ms": 80, "objects": 1,
     "exclusive_phase": "exit"}
  ]
}
```

- Include `profile_id`, `target_id`, `profile_version` and `target_version`
  when saving a plan for reuse. Supplied pins must match.
- Count concurrently animated objects. Use distinct `exclusive_phase` names
  only if the phases cannot overlap even on interruption. Items with no
  phase count alongside the largest named phase.
- `none` describes an instant change with zero duration and zero animated
  objects. For `lv_anim` and `style_transition` choose a supported property
  from [the checker](../scripts/motion_budget.py). Consider the cost of
  repeated layout, custom draws and large effects separately.
- For indeterminate progress, include
  `{"trigger":"loading","mechanism":"spinner","loop":true,"objects":1}`
  in `items`.
  Count the object throughout loading. The checker measures transition
  duration and peak objects. Verify the actual cycle, stop paths and power
  cost separately. Sample a live frame for a looping state.

`--check` reports invalid plans and modeled budget failures. Advisories call
for inspection, including repeated input during motion. Compare the estimate
with the actual redraw area and behaviour under load.
