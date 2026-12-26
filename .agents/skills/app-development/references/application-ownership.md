# Ownership across callbacks

Trace what might still run after PAUSE, UNMOUNT or a navigation request.
Check the affected service's public header for its drain and retry semantics.
The [App Manager contract](../../../../layers/app_manager/README.md#12-application-development-contract)
defines the lifecycle.

## Failed transitions

A partial RESUME can lead to compensating PAUSE. Release independent
resources, return the first error through the typed operation and retain
failed handles with their dependencies. A failed STOP can bring the same
instance back through MOUNT and RESUME. Keep the inputs needed to rebuild
it until STOP succeeds.

## Choose a callback boundary

- **UI dispatch.** Unsubscribe on the UI dispatcher to serialize teardown
  with queued callbacks. Cancel pending `lv_async_call` work using the same
  callback and user data before mount-local storage expires.
- **Publisher dispatch.** A publisher can already be past its liveness
  check when ordinary unsubscribe returns. If the callback reads Page
  storage, drain with `event_bus_unsubscribe_sync()` under the bus's task
  and deadline rules. Keep the handle on timeout. Avoid waiting on the
  callback from within itself. Copy borrowed payloads before returning.
- **Navigation.** Use asynchronous navigation from LVGL callbacks. The
  request is copied but the completion context is borrowed. BACK or EXIT
  can release the source Page before completion. Use a stable owner or
  `NULL`. On rejected admission release any new context immediately because
  completion will never run.
- **Long-running work.** An App-private worker stops when the App leaves
  the foreground. Give work that must continue an independent service owner.
  Save the generation returned on submission. On return, consume only the
  matching copied result. Test a delayed completion after another Page has
  reused the same arena address.
