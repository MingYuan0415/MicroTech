# Checking a timed effect

Set `CONTEXT` to the resolved design context and `PLAN` to a local JSON file.
From the repository root run

```sh
python3 .agents/skills/motion-interaction/scripts/motion_budget.py \
    --plan "$PLAN" --context "$CONTEXT" --check
```

A plan can describe a custom property.

```json
{
  "items": [
    {"id": "advance", "trigger": "update", "mechanism": "lv_anim",
     "property": "arc_angle", "duration_ms": 120, "objects": 1}
  ]
}
```

- Use `lv_anim`, `style_transition` or `custom` with the property that changes.
  Use `none` for an instant state change with zero duration and objects.
  For indeterminate progress use `{"trigger":"loading","mechanism":"spinner","loop":true,"objects":1}`.
- Count concurrent objects. Give phases distinct `exclusive_phase` names only
  when interruption cannot overlap them. Unnamed objects count alongside
  the largest named phase. Check loop lifetime, redraw cost and stop paths
  on the running surface.
- For reusable plans pin `profile_id`, `target_id`, `profile_version` and
  `target_version` to the context.

`--check` returns 2 for invalid input, identity conflicts or target violations.
`--compare-style` adds advice about departures from the selected profile.
Unmodeled motion needs measurement. See the [checker](../scripts/motion_budget.py)
for the supported fields.
