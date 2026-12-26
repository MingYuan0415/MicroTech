# Typed Page fragments

Adapt the relevant fragment to the public headers and existing route.
Choose only the phases the Page needs. The definition's `memory_size`
is the private state size, checked against `APP_MANAGER_PAGE_STATE_BYTES`.

## Rebuild from the current intent

Use the same replacement operation for START and NEWINTENT. The App's
`copy_arguments` checks presence, type, version and exact length before
copying a Typed Blob. Clear the old selection even on invalid input.
A remount of the same intent keeps the permitted draft.

```c
static void _replace_intent(const app_manager_page_context_t *context)
{
    page_state_t *state = context->state;
    state->draft = (draft_t){0};
    state->has_input = copy_arguments(context->arguments, &state->draft);
    if (context->screen != NULL)
    {
        render_view(state);
    }
}

static void _mount(const app_manager_page_context_t *context)
{
    page_state_t *state = context->state;
    build_view(state, context->screen);
    render_view(state);
}
```

Render a defined empty state when input is absent. On UNMOUNT cancel
mount-local work and clear widget references. Decide separately when to
clear sensitive input.

## Release independent foreground resources

For a UI-dispatched subscription and a timer whose callbacks are independent,
RESUME acquires only missing handles. PAUSE runs on the UI dispatcher and
leaves a failed subscription available for retry.

```c
static esp_err_t _pause(const app_manager_page_context_t *context)
{
    page_state_t *state = context->state;
    esp_err_t result = ESP_OK;
    if (state->subscription != EVENT_BUS_SUB_HANDLE_INVALID)
    {
        result = event_bus_unsubscribe(state->subscription);
        if (result == ESP_OK || result == ESP_ERR_NOT_FOUND)
        {
            state->subscription = EVENT_BUS_SUB_HANDLE_INVALID;
            result = ESP_OK;
        }
    }
    if (state->timer != NULL)
    {
        lv_timer_delete(state->timer);
        state->timer = NULL;
    }
    return result;
}
```

When a callback depends on the timer, retain that dependency until the
subscription is drained. Publisher dispatch has a different teardown
boundary. See [callback ownership](../references/application-ownership.md).
