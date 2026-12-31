---
name: app-development
description: Add or review a built-in MicroTech App or Page when registration, lifecycle, navigation, arguments, workers or subscriptions change.
---

# App and Page ownership

Start at the owning route. Use the [development contract](../../../layers/app_manager/README.md#12-application-development-contract)
for callback semantics and [Apps](../../../layers/apps/README.md) for
registration and packaging. Let `visual-design` choose the view and
`lvgl-ui-layout` implement it under the supplied Page Screen. Pages built
through `app_ui` inherit the physical display's content edge. A full-screen
screen or floating surface that assembles its own containers, controls or hit
areas uses `app_manager_display_get_safe_inset()` for the same edge; the page
root remains full-bleed for its background.

## Choose the boundary

- For a new App trace catalog selection through the intended products to
  every entry point. Exercise an optional App both included and excluded.
  A hidden descriptor still participates in the build. Check resource and
  reset ownership where applicable. See [App images](references/asset-authoring.md)
  for artwork.
- For a Page bind typed ops and private state to a static route. Decide what
  belongs to one intent, one mount and one foreground interval. A draft may
  survive a rebuild while its widgets and active subscriptions expire.
  Use the [lifecycle fragments](assets/page-skeletons.md) for replacement
  arguments and retryable release.
- For work that can finish late, follow [ownership across callbacks](references/application-ownership.md).
  Identify the last possible access and the owner still alive at that point.

## Exercise the boundary

Interrupt an in-progress task, rebuild its view and finish it. Compare with
a fresh intent. Exercise rejected navigation, partial acquisition, cleanup
failure or late completion where applicable. Check both the visible result
with `ui-review` and retained state with the owning host tests.
