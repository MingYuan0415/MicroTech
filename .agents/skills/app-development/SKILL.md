---
name: app-development
description: Use when implementing or reviewing MicroTech App registration, App/Page lifecycle, navigation, static routes, typed arguments, subscriptions, workers or optional App entry points in layers/apps. Skip copy-only edits.
---

# Develop an App or Page

Read the Application Development Contract in `layers/app_manager/README.md`, the App conventions in `layers/apps/README.md` and the public headers for the service being used. Locate the owning route and intended products before choosing the scope of the change.

## Define the Page

1. Give each Page a stable, App-local ID, an immutable definition and a static route. For a new App, register its descriptor, sources, capabilities, resources and persistence reset hook as applicable through the catalog and the intended product manifests. Distinguish a hidden App from one excluded at build time. Check every entry point into an optional App with the App included in and excluded from the product manifest.
2. Choose typed Page ops for a new Page. Set `memory_size = sizeof(state)` in its page definition and keep it within `APP_MANAGER_PAGE_STATE_BYTES`; allocate variable payloads under an explicit owner. Use the examples as starting points. [Page skeletons](assets/page-skeletons.md)
3. Validate Typed Blob type, version and exact length before copying it. Treat lifecycle context and arguments as borrowed for the callback. Handle NEWINTENT as a complete replacement, including an absent or invalid value. Apply it immediately if mounted and retain the inputs needed for the next mount otherwise.

## Assign Each Resource a Lifetime

| Lifetime | Work to perform |
| --- | --- |
| START to successful STOP | Decide which selection, draft and edit step belong to this intent. Preserve them across a screen rebuild or failed STOP. Give sensitive fields a separate clearing policy. |
| MOUNT to UNMOUNT | Build widgets from instance state under the supplied Page Screen. Cancel deferred UI work and clear mount-local pointers on teardown. |
| RESUME to PAUSE | Acquire foreground timers, subscriptions, input, workers and sessions. Handle partial acquisition, compensating PAUSE and retry. Work that must continue in the background needs an independent service owner. |

Keep blocking work off the UI dispatcher. Return typed PAUSE/STOP failures through the typed ops channel. Continue independent releases, preserve the first error and retain failed handles and their dependencies for retry. For callback draining, publisher vs UI dispatch, async navigation admission and late completions, follow the [ownership checklist](references/application-ownership.md).

## Verify the Changed Contract

For an editor, interrupt a partly completed task, rebuild the screen, then edit and submit. Compare with a fresh intent to catch both lost and leaked state. Exercise rejected navigation, teardown failure or a late callback where relevant. Use `lvgl-ui-layout` for geometry, `ui-review` for visible evidence and `doc/verification.md` for verification scope. For an App-owned image, follow the [asset authoring guide](references/asset-authoring.md).
