# Typed-Ops Page Skeletons

Adapt these sketches to the owning headers. Replace placeholders and keep the
stages the task needs. Use `lvgl-ui-layout` for layout and touch behavior.

## Keep an edit across screen rebuilds

Decide what belongs to one intent. In this example an edit callback updates
`value` and `step` as the person works. A new intent starts a fresh edit, even
when the same instance handles it. A remount renders the unfinished edit.
For a static page omit the draft and its initialization.

```c
typedef struct
{
    uint32_t value;
    uint8_t step;
    app_ui_page_t page;
    lv_obj_t *value_label;
} <app>_page_state_t;

_Static_assert(sizeof(<app>_page_state_t) <= APP_MANAGER_PAGE_STATE_BYTES,
               "<app> page state exceeds lifecycle arena slot");

static void _<app>_begin_edit(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    state->value = 0U;
    state->step = 0U;
    if (state->value_label != NULL)
    {
        _<app>_render_edit(state);
    }
}

static void _<app>_mount(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    app_ui_page_create(&state->page, "<title>", true);
    state->value_label = app_ui_add_body_label(state->page.content, "");
    _<app>_build_controls(state);
    _<app>_render_edit(state);
}

static void _<app>_unmount(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    app_ui_page_destroy(&state->page);
    state->value_label = NULL;
}

static const app_manager_page_ops_t s_<app>_ops =
{
    .start = _<app>_begin_edit,
    .mount = _<app>_mount,
    .new_intent = _<app>_begin_edit,
    .unmount = _<app>_unmount,
};

static const app_manager_page_definition_t s_<app>_definition =
{
    .ops = &s_<app>_ops,
    .memory_size = sizeof(<app>_page_state_t),
};

static const app_manager_page_route_t s_<app>_routes[] =
{
    {
        .page_id = "<PAGE_ID>",
        .definition = &s_<app>_definition,
        .user_data = NULL,
    },
};
```

Choose when to discard the draft on cancel or successful submission. Keep
passwords out of the passive draft and clear sensitive fields when leaving
the foreground. If the UI owns pending edits, copy the permitted fields
before releasing the widgets.

## Foreground Refresh Page

Choose whether the subscription can work without a timer. Here the two
refresh paths are independent. Use the saved handles to retry acquisition
on RESUME and release on PAUSE.

```c
typedef struct
{
    app_ui_page_t page;
    lv_obj_t *status_label;
    lv_timer_t *refresh_timer;
    event_bus_sub_handle_t subscription;
} <app>_refresh_state_t;

static void _<app>_subscribe(<app>_refresh_state_t *state)
{
    if (state->subscription != EVENT_BUS_SUB_HANDLE_INVALID)
    {
        return;
    }
    const esp_err_t result = event_bus_subscribe(
                                 <SERVICE_MSG>,
                                 <SERVICE_MSG_SUB_TYPE>,
                                 _<app>_service_event, state,
                                 EVENT_BUS_DISPATCH_UI,
                                 &state->subscription);
    if (result != ESP_OK)
    {
        state->subscription = EVENT_BUS_SUB_HANDLE_INVALID;
        LOG_W("<app> subscription failed: %s", esp_err_to_name(result));
    }
}

static void _<app>_resume(const app_manager_page_context_t *context)
{
    <app>_refresh_state_t *state = context->state;
    if (state->refresh_timer == NULL)
    {
        state->refresh_timer = lv_timer_create(_<app>_timer, 1000U, state);
        if (state->refresh_timer == NULL)
        {
            _<app>_set_refresh_status(state, ESP_ERR_NO_MEM);
        }
    }
    _<app>_subscribe(state);
}

static esp_err_t _<app>_pause(const app_manager_page_context_t *context)
{
    <app>_refresh_state_t *state = context->state;
    esp_err_t first = ESP_OK;
    esp_err_t result;

    if (state->subscription != EVENT_BUS_SUB_HANDLE_INVALID)
    {
        result = event_bus_unsubscribe(state->subscription);
        if (result == ESP_OK || result == ESP_ERR_NOT_FOUND)
        {
            state->subscription = EVENT_BUS_SUB_HANDLE_INVALID;
        }
        else
        {
            first = result;
        }
    }
    if (state->refresh_timer != NULL)
    {
        lv_timer_delete(state->refresh_timer);
        state->refresh_timer = NULL;
    }
    return first;
}
```

If a callback needs the timer, return on timer failure before subscribing.
If an unsubscribe fails, retain the handle and any callback dependencies for
the next PAUSE. Release independent resources and return the first error.

An `EVENT_BUS_DISPATCH_PUBLISHER` callback can outlive
`event_bus_unsubscribe()`. A Page-owned publisher subscription whose callback
reads `state` must drain with `event_bus_unsubscribe_sync()`; retain its handle on
timeout and clear it only after the drain succeeds. Alternatively, the callback
must not touch Page-owned storage at all. For both dispatch contexts, the event
payload is valid only during the callback; copy any bytes the Page needs later.
The `EVENT_BUS_DISPATCH_UI` example above must unsubscribe on the UI dispatcher
task, where teardown is serialized with queued callbacks.

## Worker Client Page

An App-private worker or session must stop when no Page of that App is foreground.
Work that must survive App inactivity belongs to an independent service/system
owner with its own explicit stop policy. This skeleton is a Page-side client of
such an owner: it requests work in RESUME, consumes copied results, and never
stores a worker handle or passes a Page arena pointer to the worker.

```c
typedef struct
{
    app_ui_page_t page;
    lv_obj_t *status_label;
    lv_timer_t *poll_timer;
    uint32_t request_generation;
    bool request_pending;
} <app>_worker_client_state_t;

static esp_err_t _<app>_submit_worker_request(
    <app>_worker_client_state_t *state)
{
    uint32_t generation = 0U;
    const esp_err_t result = <app>_worker_submit(..., &generation);
    if (result == ESP_OK)
    {
        state->request_generation = generation;
        state->request_pending = true;
    }
    return result;
}

static void _<app>_worker_resume(const app_manager_page_context_t *context)
{
    <app>_worker_client_state_t *state = context->state;
    if (state->poll_timer == NULL)
    {
        state->poll_timer = lv_timer_create(_<app>_poll_worker, 100U, state);
        if (state->poll_timer == NULL)
        {
            _<app>_set_worker_status(state, ESP_ERR_NO_MEM);
            return;
        }
    }
    if (!state->request_pending)
    {
        const esp_err_t result = _<app>_submit_worker_request(state);
        if (result != ESP_OK)
        {
            _<app>_set_worker_status(state, result);
        }
    }
}

static esp_err_t _<app>_worker_pause(
    const app_manager_page_context_t *context)
{
    <app>_worker_client_state_t *state = context->state;
    if (state->poll_timer != NULL)
    {
        lv_timer_delete(state->poll_timer);
        state->poll_timer = NULL;
    }
    return ESP_OK;
}
```

The independent service owns the worker handle and result storage, and its own
stop policy determines whether the request continues while the App is inactive.
The service records the generation returned by submission and retains one copied
result until the Page consumes it. RESUME reuses the saved generation and pending
flag; it does not query and adopt whatever generation the owner happens to hold
now. The poll callback accepts only a result whose generation matches
`state->request_generation`, then clears `request_pending`. A result for any
other generation is stale and cannot write through Page memory or change a newer
request. PAUSE removes only the foreground poll timer and leaves the passive
pending identity intact.

## Typed Argument Page

A new Page instance receives its first argument through START. NEWINTENT updates
an existing instance. Both paths copy the payload into Page state; MOUNT renders
the saved copy and never retains `context->arguments`.

```c
typedef struct
{
    uint64_t alert_key;
} <app>_arguments_t;

_Static_assert(sizeof(<app>_arguments_t) <=
               APP_MANAGER_TYPED_BLOB_PAYLOAD_BYTES,
               "<app> arguments exceed the Typed Blob payload");

typedef struct
{
    app_ui_page_t page;
    <app>_arguments_t arguments;
    bool has_arguments;
} <app>_page_state_t;

_Static_assert(sizeof(<app>_page_state_t) <= APP_MANAGER_PAGE_STATE_BYTES,
               "<app> page state exceeds lifecycle arena slot");

static bool _<app>_copy_arguments(const app_manager_typed_blob_t *blob,
                                  <app>_arguments_t *target)
{
    if (target == NULL ||
            blob == NULL ||
            blob->version != APP_MANAGER_TYPED_BLOB_VERSION ||
            blob->type != <APP>_ARGUMENT_ALERT_KEY ||
            blob->size != sizeof(*target))
    {
        return false;
    }
    memcpy(target, blob->payload, sizeof(*target));
    return true;
}

static void _<app>_start(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    state->has_arguments =
        _<app>_copy_arguments(context->arguments, &state->arguments);
}

static void _<app>_mount(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    app_ui_page_create(&state->page, "<title>", true);
    /* Build UI under state->page.content, then render state->arguments when
     * state->has_arguments is true. */
}

static void _<app>_unmount(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    app_ui_page_destroy(&state->page);
    /* Clear every separately stored LVGL pointer here. */
}

static void _<app>_new_intent(const app_manager_page_context_t *context)
{
    <app>_page_state_t *state = context->state;
    <app>_arguments_t next;
    const bool has_arguments =
        _<app>_copy_arguments(context->arguments, &next);
    if (has_arguments)
    {
        state->arguments = next;
    }
    else
    {
        memset(&state->arguments, 0, sizeof(state->arguments));
    }
    state->has_arguments = has_arguments;
    if (context->screen != NULL)
    {
        _<app>_render_arguments(state);
    }
}

static const app_manager_page_ops_t s_<app>_ops =
{
    .start = _<app>_start,
    .mount = _<app>_mount,
    .new_intent = _<app>_new_intent,
    .unmount = _<app>_unmount,
};
```

An invalid or absent initial argument leaves `has_arguments` false; MOUNT must
render a defined empty or unavailable state instead of dereferencing stale
payload data. NEWINTENT replaces the complete prior intent even when the new
argument is absent or invalid, so always clear the copied value and update
`has_arguments` before rendering. The target Page must be in the App's static
route table. Use `app_ui_request_*` or `app_manager_navigate_async()` from LVGL
callbacks; never call the synchronous `app_manager_navigate()` on the UI worker.
A custom completion's context is borrowed, not copied, and can outlive this Page:
pass `NULL` or explicitly owned storage, never `state` or a stack object. The
callback runs only after successful admission, so release a newly allocated
context yourself when `app_manager_navigate_async()` returns an error.

## App Registration

Choose a stable `APP_MANAGER_ID_<APP>` in `app_manager_ids.h`. Add the ID to
`MT_APP_CATALOG_IDS` in `layers/apps/app_catalog.cmake` and select the intended
products. Declare the owning `<app>_app/app.cmake` fields together. Use `""`
for deliberately empty optional fields.

```cmake
set(MT_APP_ID <app>)
set(MT_APP_SOURCES src/<app>_app.c)
set(MT_APP_INCLUDE_DIRS src)
set(MT_APP_PRIVATE_REQUIRES app_core app_theme freertos lvgl__lvgl mt_log)
set(MT_APP_CAPABILITIES "")
set(MT_APP_RESOURCE_MANIFEST resource_manifest.cmake)
set(MT_APP_REQUIRED FALSE)
set(MT_APP_HIDDEN FALSE)
set(MT_APP_RESET_HOOK "")
```

Export the descriptor once from the App entry file and match its visibility to
`MT_APP_HIDDEN`.

```c
APP_MANAGER_APP_EXPORT_META(<app>, APP_IMAGE_<APP>_ICON, "<name>",
                            APP_MANAGER_ID_<APP>, "<root-page-id>",
                            <app-flags>, s_<app>_routes,
                            <launcher-order>, "<launcher-subtitle>");
```

Use `APP_MANAGER_APP_FLAG_NONE` for a normal App or
`APP_MANAGER_APP_FLAG_HIDDEN` for a hidden one, matching `MT_APP_HIDDEN` in
`app.cmake`. PINNED is a separate policy that should be reserved for the product
that deliberately requires residency. Do not add a hand-written descriptor, a
runtime Page, or a second source list. For an optional App, keep
`MT_APP_REQUIRED FALSE`, declare its capabilities, and guard every launcher or
settings entry with `app_manager_builtin_has_app()`.
