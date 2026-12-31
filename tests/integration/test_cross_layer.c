#include "apps_integration_runtime.h"

#include "app_manager.h"
#include "app_manager_back_gesture.h"
#include "app_manager_builtin.h"
#include "app_manager_control_center.h"
#include "app_manager_lifecycle.h"
#include "app_manager_mailbox.h"
#include "app_manager_navigation.h"
#include "app_manager_presentation.h"
#include "app_manager_task_switcher.h"
#include "app_theme.h"
#include "app_theme_colors.h"
#include "event_bus.h"
#include "audio_service.h"
#include "app_storage.h"
#include "battery_service.h"
#include "host_freertos.h"
#include "host_connectivity_manager.h"
#include "host_device_link_service.h"
#include "host_factory_reset_service.h"
#include "host_power.h"
#include "music_service.h"
#include "network_service.h"
#include "music_app_internal.h"
#include "home_app_persistence.h"
#include "home_wallpaper.h"
#include "home_shortcuts_page.h"
#include "nv_storage.h"
#include "onboarding_service.h"
#include "power_service.h"
#include "recorder_service.h"
#include "app_wifi_credentials.h"
#include "weather_app_internal.h"
#include "weather_service.h"
#include "app_image_ids.h"
#include "app_ui.h"
#include "bsp_hal.h"
#include "app_manager_charging.h"
#include "esp_timer.h"
#include "timer_service.h"
#include "time_service.h"
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    #include "sim_fakes_camera.h"
#endif
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
    #include "compass_app_persistence.h"
    #include "host_chore.h"
#endif
#include <assert.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define UI_TIMEOUT_MS 1000U
#define WAIT_ATTEMPTS 2000U
#define LIFECYCLE_OBSERVATION_CAPACITY 4096U
#define LIFECYCLE_ID_BYTES 32U

#if defined(MT_FULL_PRODUCT_TEST)
    #define MT_TEST_MAYBE_UNUSED
#else
    #define MT_TEST_MAYBE_UNUSED __attribute__((unused))
#endif

EVENT_BUS_DEFINE_ID(CROSS_LAYER_TEST_MSG);

extern const app_manager_app_desc_t _app_manager_apps_start[];
extern const app_manager_app_desc_t _app_manager_apps_end[];

/* Product App inventory: one entry per App selected by the product manifest.
 * The generated header defines MT_PRODUCT_HAS_<APP>_APP for every selection;
 * the list is checked against the linked `.app_manager_apps` section. */
static const char *const s_expected_app_ids[] =
{
    APP_MANAGER_ID_HOME,
    APP_MANAGER_ID_MENU,
    APP_MANAGER_ID_SETTINGS,
#if defined(MT_PRODUCT_HAS_SETUP_APP)
    APP_MANAGER_ID_SETUP,
#endif
#if defined(MT_PRODUCT_HAS_WEATHER_APP)
    APP_MANAGER_ID_WEATHER,
#endif
#if defined(MT_PRODUCT_HAS_CLOCK_APP)
    APP_MANAGER_ID_CLOCK,
#endif
#if defined(MT_PRODUCT_HAS_CALENDAR_APP)
    APP_MANAGER_ID_CALENDAR,
#endif
#if defined(MT_PRODUCT_HAS_CALCULATOR_APP)
    APP_MANAGER_ID_CALCULATOR,
#endif
#if defined(MT_PRODUCT_HAS_RECORDER_APP)
    APP_MANAGER_ID_RECORDER,
#endif
#if defined(MT_PRODUCT_HAS_FILES_APP)
    APP_MANAGER_ID_FILES,
#endif
#if defined(MT_PRODUCT_HAS_LEVEL_APP)
    APP_MANAGER_ID_LEVEL,
#endif
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
    APP_MANAGER_ID_COMPASS,
#endif
#if defined(MT_PRODUCT_HAS_FLYBIRDS_APP)
    APP_MANAGER_ID_FLYBIRDS,
#endif
#if defined(MT_PRODUCT_HAS_MUSIC_APP)
    APP_MANAGER_ID_MUSIC,
#endif
#if defined(MT_PRODUCT_HAS_NOTES_APP)
    APP_MANAGER_ID_NOTES,
#endif
#if defined(MT_PRODUCT_HAS_DIAGNOSTICS_APP)
    APP_MANAGER_ID_DIAGNOSTICS,
#endif
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    APP_MANAGER_ID_CAMERA,
#endif
#if defined(MT_PRODUCT_HAS_ALBUM_APP)
    APP_MANAGER_ID_ALBUM,
#endif
};

#define BUILTIN_APP_COUNT \
    (sizeof(s_expected_app_ids) / sizeof(s_expected_app_ids[0]))

#if defined(MT_PRODUCT_HAS_SETUP_APP) && \
    defined(MT_PRODUCT_HAS_WEATHER_APP) && \
    defined(MT_PRODUCT_HAS_CLOCK_APP) && \
    defined(MT_PRODUCT_HAS_CALENDAR_APP) && \
    defined(MT_PRODUCT_HAS_CALCULATOR_APP) && \
    defined(MT_PRODUCT_HAS_RECORDER_APP) && \
    defined(MT_PRODUCT_HAS_FILES_APP) && \
    defined(MT_PRODUCT_HAS_LEVEL_APP) && \
    defined(MT_PRODUCT_HAS_FLYBIRDS_APP) && \
    defined(MT_PRODUCT_HAS_MUSIC_APP) && \
    defined(MT_PRODUCT_HAS_NOTES_APP) && \
    defined(MT_PRODUCT_HAS_DIAGNOSTICS_APP)
    #define MT_FULL_PRODUCT_TEST 1
#endif

static atomic_uint s_noop_count;
static atomic_uint s_fifo_completion_count;
static atomic_uint s_fifo_completion_order[2];
static atomic_int s_fifo_completion_results[2];

typedef struct lifecycle_observation
{
    char app_id[LIFECYCLE_ID_BYTES];
    char page_id[LIFECYCLE_ID_BYTES];
    app_manager_msg_type_t message;
    app_manager_lifecycle_observer_phase_t phase;
    size_t live_objects;
    size_t live_timers;
    unsigned weather_snapshot_acquires;
    unsigned weather_snapshot_leases;
} lifecycle_observation_t;

typedef struct lv_resource_counts
{
    size_t objects;
    size_t screens;
    size_t timers;
} lv_resource_counts_t;

typedef struct snapshot_transition_counts
{
    size_t captures;
    size_t animation_starts;
    size_t live_animations;
    size_t live_allocations;
    size_t allocation_calls;
} snapshot_transition_counts_t;

typedef struct first_frame_probe_config
{
    const char *app_id;
    const char *page_id;
    const char *expected_text;
    const char *forbidden_text;
} first_frame_probe_config_t;

typedef struct first_frame_probe
{
    bool armed;
    char app_id[LIFECYCLE_ID_BYTES];
    char page_id[LIFECYCLE_ID_BYTES];
    const char *expected_text;
    const char *forbidden_text;
    lv_obj_t *screen;
    uint64_t sequence;
    uint64_t mount_after_sequence;
    uint64_t resume_after_sequence;
    uint64_t load_start_sequence;
    uint64_t loaded_sequence;
    uint64_t completion_sequence;
    size_t mount_after_count;
    size_t resume_after_count;
    size_t load_start_count;
    size_t loaded_count;
    size_t completion_count;
    size_t load_start_timers;
    esp_err_t completion_result;
    bool load_start_active_target;
    bool loaded_active_target;
    bool expected_text_at_load_start;
    bool forbidden_text_at_load_start;
} first_frame_probe_t;

static lifecycle_observation_t
s_lifecycle_observations[LIFECYCLE_OBSERVATION_CAPACITY];
static size_t s_lifecycle_observation_count;
static first_frame_probe_t s_first_frame_probe;
static lv_indev_read_cb_t s_original_touch_read_cb;

static uint64_t _first_frame_next_sequence(void)
{
    return ++s_first_frame_probe.sequence;
}

static bool _first_frame_target_matches(const char *app_id,
                                        const char *page_id)
{
    return s_first_frame_probe.armed && strcmp(s_first_frame_probe.app_id,
            app_id) == 0 && strcmp(s_first_frame_probe.page_id, page_id) == 0;
}

static void _first_frame_screen_event(lv_event_t *event)
{
    lv_obj_t *screen = lv_event_get_target_obj(event);
    assert(s_first_frame_probe.armed);
    assert(screen == s_first_frame_probe.screen);

    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_SCREEN_LOAD_START)
    {
        ++s_first_frame_probe.load_start_count;
        if (s_first_frame_probe.load_start_sequence == 0U)
        {
            s_first_frame_probe.load_start_sequence =
                _first_frame_next_sequence();
        }
        s_first_frame_probe.load_start_active_target =
            lv_screen_active() == screen;
        s_first_frame_probe.load_start_timers = host_lv_live_timer_count();
        s_first_frame_probe.expected_text_at_load_start =
            host_lv_transition_target_has_text(
                s_first_frame_probe.expected_text);
        s_first_frame_probe.forbidden_text_at_load_start =
            host_lv_transition_target_has_text(
                s_first_frame_probe.forbidden_text);
    }
    else if (code == LV_EVENT_SCREEN_LOADED)
    {
        ++s_first_frame_probe.loaded_count;
        if (s_first_frame_probe.loaded_sequence == 0U)
        {
            s_first_frame_probe.loaded_sequence =
                _first_frame_next_sequence();
        }
        s_first_frame_probe.loaded_active_target = lv_screen_active() == screen;
    }
}

static void _first_frame_observe_lifecycle(
    const char *app_id, const char *page_id,
    app_manager_msg_type_t message,
    app_manager_lifecycle_observer_phase_t phase)
{
    if (!_first_frame_target_matches(app_id, page_id) ||
            phase != APP_MANAGER_LIFECYCLE_OBSERVER_AFTER)
    {
        return;
    }

    if (message == APP_MANAGER_MSG_ONMOUNT)
    {
        ++s_first_frame_probe.mount_after_count;
        if (s_first_frame_probe.mount_after_sequence == 0U)
        {
            s_first_frame_probe.mount_after_sequence =
                _first_frame_next_sequence();
            s_first_frame_probe.screen = app_manager_this_page_screen();
            assert(s_first_frame_probe.screen != NULL);
            assert(lv_obj_add_event_cb(
                       s_first_frame_probe.screen, _first_frame_screen_event,
                       LV_EVENT_SCREEN_LOAD_START, NULL) != NULL);
            assert(lv_obj_add_event_cb(
                       s_first_frame_probe.screen, _first_frame_screen_event,
                       LV_EVENT_SCREEN_LOADED, NULL) != NULL);
        }
    }
    else if (message == APP_MANAGER_MSG_ONRESUME)
    {
        ++s_first_frame_probe.resume_after_count;
        if (s_first_frame_probe.resume_after_sequence == 0U)
        {
            s_first_frame_probe.resume_after_sequence =
                _first_frame_next_sequence();
        }
    }
}

static void _sleep_one_ms(void)
{
    const struct timespec delay =
    {
        .tv_sec = 0,
        .tv_nsec = 1000000L,
    };
    (void)nanosleep(&delay, NULL);
}

static void _fifo_navigation_completed(esp_err_t result, void *context)
{
    const unsigned index = atomic_load_explicit(&s_fifo_completion_count,
        memory_order_relaxed);

    assert(index < sizeof(s_fifo_completion_order) /
           sizeof(s_fifo_completion_order[0]));
    atomic_store_explicit(&s_fifo_completion_order[index],
                          (unsigned)(uintptr_t)context, memory_order_relaxed);
    atomic_store_explicit(&s_fifo_completion_results[index], result,
                          memory_order_relaxed);
    atomic_store_explicit(&s_fifo_completion_count, index + 1U,
                          memory_order_release);
}

static esp_err_t _ui_barrier(void *arg)
{
    (void)arg;
    return ESP_OK;
}

static esp_err_t _step_lv_timers_on_ui(void *arg)
{
    (void)arg;
    host_lv_timer_step();
    return ESP_OK;
}

/* Completing animations also runs ready timers and async callbacks. Keep
 * those callbacks on the same UI worker as normal presentation updates. */
static esp_err_t _complete_animations_on_ui(void *arg)
{
    (void)arg;
    host_lv_complete_generic_animations();
    return ESP_OK;
}

static void _complete_animations(void)
{
    assert(app_manager_ui_call(_complete_animations_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
}

static esp_err_t _navigate(app_manager_nav_operation_t operation,
                           const char *app_id, const char *page_id)
{
    const app_manager_nav_request_t request =
    {
        .operation = operation,
        .app_id = app_id,
        .page_id = page_id,
    };
    return app_manager_navigate(&request, UI_TIMEOUT_MS);
}

static esp_err_t _navigate_music_playlist(const music_playlist_ref_t *ref)
{
    const music_playlist_arguments_t arguments =
    {
        .ref = *ref,
    };
    app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_MUSIC,
        .page_id = MUSIC_PAGE_PLAYLIST,
        .has_arguments = true,
        .arguments =
        {
            .version = APP_MANAGER_TYPED_BLOB_VERSION,
            .type = MUSIC_ARGUMENT_PLAYLIST,
            .size = sizeof(arguments),
        },
    };
    memcpy(request.arguments.payload, &arguments, sizeof(arguments));
    return app_manager_navigate(&request, UI_TIMEOUT_MS);
}

static esp_err_t _navigate_weather_alert_detail(uint64_t alert_key,
        uint16_t argument_type)
{
    const weather_alert_arguments_t arguments =
    {
        .alert_key = alert_key,
    };
    app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_WEATHER,
        .page_id = WEATHER_PAGE_DETAIL,
        .has_arguments = true,
        .arguments =
        {
            .version = APP_MANAGER_TYPED_BLOB_VERSION,
            .type = argument_type,
            .size = sizeof(arguments),
        },
    };
    memcpy(request.arguments.payload, &arguments, sizeof(arguments));
    return app_manager_navigate(&request, UI_TIMEOUT_MS);
}

static void _lifecycle_observer(
    const char *app_id, const char *page_id,
    app_manager_msg_type_t message,
    app_manager_lifecycle_observer_phase_t phase)
{
    assert(s_lifecycle_observation_count <
           LIFECYCLE_OBSERVATION_CAPACITY);
    lifecycle_observation_t *observation =
        &s_lifecycle_observations[s_lifecycle_observation_count++];
    (void)snprintf(observation->app_id, sizeof(observation->app_id),
                   "%s", app_id);
    (void)snprintf(observation->page_id, sizeof(observation->page_id),
                   "%s", page_id);
    observation->message = message;
    observation->phase = phase;
    observation->live_objects = host_lv_live_object_count();
    observation->live_timers = host_lv_live_timer_count();
    observation->weather_snapshot_acquires =
        host_weather_snapshot_acquire_count();
    observation->weather_snapshot_leases = host_weather_snapshot_lease_count();
    _first_frame_observe_lifecycle(app_id, page_id, message, phase);
}

static bool _lifecycle_last_weather_acquisitions(
    const char *app_id, const char *page_id,
    app_manager_msg_type_t message,
    app_manager_lifecycle_observer_phase_t phase,
    unsigned *acquires)
{
    for (size_t index = s_lifecycle_observation_count; index > 0U; --index)
    {
        const lifecycle_observation_t *observation =
            &s_lifecycle_observations[index - 1U];
        if (strcmp(observation->app_id, app_id) == 0 &&
                strcmp(observation->page_id, page_id) == 0 &&
                observation->message == message &&
                observation->phase == phase)
        {
            *acquires = observation->weather_snapshot_acquires;
            return true;
        }
    }
    return false;
}

static bool _lifecycle_last_weather_leases(
    const char *app_id, const char *page_id,
    app_manager_msg_type_t message,
    app_manager_lifecycle_observer_phase_t phase,
    unsigned *leases)
{
    for (size_t index = s_lifecycle_observation_count; index > 0U; --index)
    {
        const lifecycle_observation_t *observation =
            &s_lifecycle_observations[index - 1U];
        if (strcmp(observation->app_id, app_id) == 0 &&
                strcmp(observation->page_id, page_id) == 0 &&
                observation->message == message &&
                observation->phase == phase)
        {
            *leases = observation->weather_snapshot_leases;
            return true;
        }
    }
    return false;
}

static bool _lifecycle_weather_leases_transient(
    const char *app_id, const char *page_id,
    app_manager_msg_type_t message, unsigned *minimum,
    unsigned *maximum)
{
    size_t start_index = 0U;
    bool start_found = false;
    for (size_t index = s_lifecycle_observation_count; index > 0U; --index)
    {
        const lifecycle_observation_t *observation =
            &s_lifecycle_observations[index - 1U];
        if (strcmp(observation->app_id, app_id) == 0 &&
                strcmp(observation->page_id, page_id) == 0 &&
                observation->message == APP_MANAGER_MSG_ONSTART &&
                observation->phase == APP_MANAGER_LIFECYCLE_OBSERVER_AFTER)
        {
            start_index = index;
            start_found = true;
            break;
        }
    }
    bool found = false;
    *minimum = UINT32_MAX;
    *maximum = 0U;
    for (size_t index = start_found ? start_index : 0U;
            index < s_lifecycle_observation_count; ++index)
    {
        const lifecycle_observation_t *observation =
            &s_lifecycle_observations[index];
        if (strcmp(observation->app_id, app_id) == 0 &&
                strcmp(observation->page_id, page_id) == 0 &&
                observation->message == message)
        {
            found = true;
            if (observation->weather_snapshot_leases < *minimum)
            {
                *minimum = observation->weather_snapshot_leases;
            }
            if (observation->weather_snapshot_leases > *maximum)
            {
                *maximum = observation->weather_snapshot_leases;
            }
        }
    }
    return found;
}

static bool _lifecycle_mount_weather_acquisitions(
    const char *app_id, const char *page_id, unsigned *before,
    unsigned *after)
{
    *before = 0U;
    *after = 0U;
    bool before_found = _lifecycle_last_weather_acquisitions(
                            app_id, page_id, APP_MANAGER_MSG_ONMOUNT,
                            APP_MANAGER_LIFECYCLE_OBSERVER_BEFORE, before);
    bool after_found = _lifecycle_last_weather_acquisitions(
                           app_id, page_id, APP_MANAGER_MSG_ONMOUNT,
                           APP_MANAGER_LIFECYCLE_OBSERVER_AFTER, after);
    return before_found && after_found;
}

static size_t _lifecycle_observed(const char *app_id, const char *page_id,
                                  app_manager_msg_type_t message,
                                  app_manager_lifecycle_observer_phase_t phase)
{
    size_t count = 0;
    for (size_t index = 0; index < s_lifecycle_observation_count; ++index)
    {
        const lifecycle_observation_t *observation =
            &s_lifecycle_observations[index];
        if (strcmp(observation->app_id, app_id) == 0 &&
                strcmp(observation->page_id, page_id) == 0 &&
                observation->message == message &&
                observation->phase == phase)
        {
            ++count;
        }
    }
    return count;
}

static esp_err_t _first_frame_probe_arm_on_ui(void *arg)
{
    const first_frame_probe_config_t *config = arg;
    assert(config != NULL);
    assert(config->app_id != NULL && config->page_id != NULL);
    assert(config->expected_text != NULL && config->forbidden_text != NULL);

    memset(&s_first_frame_probe, 0, sizeof(s_first_frame_probe));
    (void)snprintf(s_first_frame_probe.app_id,
                   sizeof(s_first_frame_probe.app_id), "%s", config->app_id);
    (void)snprintf(s_first_frame_probe.page_id,
                   sizeof(s_first_frame_probe.page_id), "%s", config->page_id);
    s_first_frame_probe.expected_text = config->expected_text;
    s_first_frame_probe.forbidden_text = config->forbidden_text;
    s_first_frame_probe.armed = true;
    return ESP_OK;
}

static esp_err_t _first_frame_probe_snapshot_on_ui(void *arg)
{
    first_frame_probe_t *snapshot = arg;
    assert(snapshot != NULL);
    *snapshot = s_first_frame_probe;
    return ESP_OK;
}

static first_frame_probe_t _first_frame_probe_snapshot(void)
{
    first_frame_probe_t snapshot;
    assert(app_manager_ui_call(_first_frame_probe_snapshot_on_ui, &snapshot,
                               UI_TIMEOUT_MS) == ESP_OK);
    return snapshot;
}

static void _first_frame_navigation_completed(esp_err_t result, void *context)
{
    first_frame_probe_t *probe = context;
    assert(probe == &s_first_frame_probe);
    assert(probe->armed);
    ++probe->completion_count;
    if (probe->completion_sequence == 0U)
    {
        probe->completion_sequence = _first_frame_next_sequence();
    }
    probe->completion_result = result;
}

static void _start_first_frame_navigation(
    app_manager_nav_operation_t operation, const char *app_id,
    const char *page_id, const char *expected_text,
    const char *forbidden_text)
{
    const first_frame_probe_config_t config =
    {
        .app_id = app_id,
        .page_id = page_id,
        .expected_text = expected_text,
        .forbidden_text = forbidden_text,
    };
    assert(app_manager_ui_call(_first_frame_probe_arm_on_ui, (void *)&config,
                               UI_TIMEOUT_MS) == ESP_OK);

    const app_manager_nav_request_t request =
    {
        .operation = operation,
        .app_id = app_id,
        .page_id = page_id,
    };
    assert(app_manager_navigate_async(
               &request, _first_frame_navigation_completed,
               &s_first_frame_probe) == ESP_OK);
}

static bool _wait_for_first_frame_completion(void)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        const first_frame_probe_t snapshot = _first_frame_probe_snapshot();
        if (snapshot.completion_count > 0U)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static void _assert_first_frame_probe(size_t expected_timers)
{
    const first_frame_probe_t probe = _first_frame_probe_snapshot();
    assert(probe.armed);
    assert(probe.completion_result == ESP_OK);
    assert(probe.mount_after_count == 1U);
    assert(probe.resume_after_count == 1U);
    assert(probe.load_start_count == 1U);
    assert(probe.loaded_count == 1U);
    assert(probe.completion_count == 1U);
    assert(probe.mount_after_sequence > 0U);
    assert(probe.mount_after_sequence < probe.resume_after_sequence);
    assert(probe.resume_after_sequence < probe.load_start_sequence);
    assert(probe.load_start_sequence < probe.loaded_sequence);
    assert(probe.loaded_sequence < probe.completion_sequence);
    assert(probe.load_start_active_target);
    assert(probe.loaded_active_target);
    assert(probe.expected_text_at_load_start);
    assert(!probe.forbidden_text_at_load_start);
    assert(probe.load_start_timers == expected_timers);
}

static esp_err_t _query_lv_resources_on_ui(void *arg)
{
    lv_resource_counts_t *counts = arg;
    counts->objects = host_lv_live_object_count();
    counts->screens = host_lv_live_screen_count();
    counts->timers = host_lv_live_timer_count();
    return ESP_OK;
}

static lv_resource_counts_t _lv_resource_counts(void)
{
    lv_resource_counts_t counts = {0};
    assert(app_manager_ui_call(_query_lv_resources_on_ui, &counts,
                               UI_TIMEOUT_MS) == ESP_OK);
    return counts;
}

static esp_err_t _screen_pause_on_ui(void *arg)
{
    (void)arg;
    app_manager_back_gesture_screen_suspend();
    return app_manager_lifecycle_screen_pause();
}

static esp_err_t _screen_resume_on_ui(void *arg)
{
    (void)arg;
    esp_err_t result = app_manager_lifecycle_screen_resume();
    if (result == ESP_OK)
    {
        app_manager_back_gesture_screen_resume();
    }
    return result;
}

static void _noop_callback(void *arg)
{
    (void)arg;
    atomic_fetch_add(&s_noop_count, 1U);
}

static void _subscription_probe_callback(event_bus_msg_id_t msg_id,
        uint32_t sub_type, const void *payload, size_t payload_size,
        void *user_data)
{
    (void)msg_id;
    (void)sub_type;
    (void)payload;
    (void)payload_size;
    (void)user_data;
}

static esp_err_t _click_action_on_ui(void *arg)
{
    return host_lv_click_action(arg) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t _swipe_left_on_ui(void *arg)
{
    return host_lv_swipe_left_action(arg) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t _tap_action_on_ui(void *arg)
{
    return host_lv_tap_action(arg) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t _click_back_on_ui(void *arg)
{
    (void)arg;
    return host_lv_click_back() ? ESP_OK : ESP_ERR_NOT_FOUND;
}

typedef struct text_query
{
    const char *text;
    bool found;
} text_query_t;

typedef struct text_count_query
{
    const char *text;
    size_t count;
} text_count_query_t;

typedef struct font_query
{
    const char *text;
    const lv_font_t *font;
    bool found;
} font_query_t;

static lv_font_t s_theme_fonts[APP_THEME_FONT_MAX];

typedef struct label_layout_query
{
    const char *text;
    const lv_font_t *font;
    bool found;
    int long_mode;
    int32_t width;
    int32_t height;
    int32_t parent_height;
    int32_t grandparent_height;
} label_layout_query_t;

typedef struct label_input_query
{
    const char *text;
    const lv_font_t *font;
    bool found;
    bool parent_clickable;
    bool parent_scrollable;
    bool grandparent_clickable;
} label_input_query_t;

typedef enum touch_action
{
    TOUCH_ACTION_PRESS = 0,
    TOUCH_ACTION_MOVE,
    TOUCH_ACTION_RELEASE,
    TOUCH_ACTION_RESET,
} touch_action_t;

typedef struct touch_request
{
    touch_action_t action;
    int32_t x;
    int32_t y;
    lv_obj_t *target;
    bool handled;
} touch_request_t;

typedef struct system_gesture_snapshot
{
    size_t object_count;
    size_t visible_edge_count;
    bool left_edge_found;
    bool right_edge_found;
    bool indicator_found;
    bool indicator_visible;
    bool arrow_found;
    bool arrow_visible;
    bool pointer_target_found;
    bool active_screen_found;
    host_lv_system_object_snapshot_t left_edge;
    host_lv_system_object_snapshot_t right_edge;
    host_lv_system_object_snapshot_t indicator;
    host_lv_system_object_snapshot_t arrow;
    host_lv_system_object_snapshot_t pointer_target;
    host_lv_system_object_snapshot_t active_screen;
} system_gesture_snapshot_t;

#define GESTURE_EDGE_WIDTH         29
#define GESTURE_TRIGGER_DISTANCE   55
#define GESTURE_DIRECTION_SLOP     11
#define GESTURE_CANVAS_WIDTH       64
#define GESTURE_CANVAS_HEIGHT      144
#define GESTURE_CURVE_SAMPLE_COUNT 5U

typedef struct gesture_curve_snapshot
{
    const lv_obj_t *canvas;
    bool valid;
    lv_opa_t alpha[GESTURE_CURVE_SAMPLE_COUNT][GESTURE_CANVAS_WIDTH];
} gesture_curve_snapshot_t;

static const int32_t s_gesture_curve_sample_y[GESTURE_CURVE_SAMPLE_COUNT] =
{
    0, 36, 71, 107, 143,
};

static esp_err_t _query_text_on_ui(void *arg)
{
    text_query_t *query = arg;
    query->found = host_lv_has_text(query->text);
    return ESP_OK;
}

static esp_err_t _query_transition_target_text_on_ui(void *arg)
{
    text_query_t *query = arg;
    query->found = host_lv_transition_target_has_text(query->text);
    return ESP_OK;
}

static esp_err_t _query_text_count_on_ui(void *arg)
{
    text_count_query_t *query = arg;
    query->count = host_lv_visible_text_count(query->text);
    return ESP_OK;
}

static esp_err_t _query_font_on_ui(void *arg)
{
    font_query_t *query = arg;
    query->found = host_lv_text_has_font(query->text, query->font);
    return ESP_OK;
}

static esp_err_t _query_label_layout_on_ui(void *arg)
{
    label_layout_query_t *query = arg;
    host_lv_system_object_snapshot_t snapshot;
    query->found = host_lv_visible_label_snapshot(query->text, query->font,
        &snapshot);
    if (!query->found)
    {
        return ESP_OK;
    }
    query->long_mode = snapshot.label_long_mode;
    query->width = snapshot.width;
    query->height = snapshot.height;
    lv_obj_t *parent = lv_obj_get_parent(snapshot.object);
    lv_obj_t *grandparent = parent == NULL ? NULL : lv_obj_get_parent(parent);
    query->parent_height = lv_obj_get_height(parent);
    query->grandparent_height = lv_obj_get_height(grandparent);
    return ESP_OK;
}

typedef struct label_scroll_query
{
    const char *text;
    const lv_font_t *font;
    size_t depth;
    bool found;
    int32_t scroll_y;
    int32_t requested_y;
} label_scroll_query_t;

static esp_err_t _query_label_scroll_on_ui(void *arg)
{
    label_scroll_query_t *query = arg;
    query->found = host_lv_label_ancestor_scroll_y(
                       query->text, query->font, query->depth,
                       &query->scroll_y);
    return ESP_OK;
}

static int32_t _ui_label_ancestor_scroll_y(const char *text,
        const lv_font_t *font, size_t depth)
{
    label_scroll_query_t query =
    {
        .text = text,
        .font = font,
        .depth = depth,
    };
    assert(app_manager_ui_call(_query_label_scroll_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
    return query.scroll_y;
}

static esp_err_t _query_label_requested_scroll_on_ui(void *arg)
{
    label_scroll_query_t *query = arg;
    query->found = host_lv_label_ancestor_requested_scroll_y(
                       query->text, query->font, query->depth,
                       &query->requested_y);
    return ESP_OK;
}

static int32_t _ui_label_ancestor_requested_scroll_y(const char *text,
        const lv_font_t *font, size_t depth)
{
    label_scroll_query_t query =
    {
        .text = text,
        .font = font,
        .depth = depth,
    };
    assert(app_manager_ui_call(_query_label_requested_scroll_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
    return query.requested_y;
}

static esp_err_t _set_label_ancestor_scroll_on_ui(void *arg)
{
    label_scroll_query_t *query = arg;
    host_lv_system_object_snapshot_t snapshot;
    query->found = host_lv_visible_label_snapshot(
                       query->text, query->font, &snapshot);
    if (!query->found)
    {
        return ESP_OK;
    }
    lv_obj_t *ancestor = (lv_obj_t *)snapshot.object;
    for (size_t index = 0U; index < query->depth; ++index)
    {
        ancestor = lv_obj_get_parent(ancestor);
        if (ancestor == NULL)
        {
            query->found = false;
            return ESP_OK;
        }
    }
    lv_obj_scroll_to_y(ancestor, query->scroll_y, LV_ANIM_OFF);
    return ESP_OK;
}

static void _set_label_ancestor_scroll_y(const char *text,
        const lv_font_t *font, size_t depth, int32_t scroll_y)
{
    label_scroll_query_t query =
    {
        .text = text,
        .font = font,
        .depth = depth,
        .scroll_y = scroll_y,
    };
    assert(app_manager_ui_call(_set_label_ancestor_scroll_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
}

static esp_err_t _query_label_input_on_ui(void *arg)
{
    label_input_query_t *query = arg;
    host_lv_system_object_snapshot_t snapshot;
    query->found = host_lv_visible_label_snapshot(query->text, query->font,
        &snapshot);
    if (!query->found)
    {
        return ESP_OK;
    }
    lv_obj_t *parent = lv_obj_get_parent(snapshot.object);
    lv_obj_t *grandparent = parent == NULL ? NULL : lv_obj_get_parent(parent);
    query->parent_clickable = lv_obj_has_flag(parent, LV_OBJ_FLAG_CLICKABLE);
    query->parent_scrollable = lv_obj_has_flag(parent, LV_OBJ_FLAG_SCROLLABLE);
    query->grandparent_clickable = lv_obj_has_flag(
                                       grandparent, LV_OBJ_FLAG_CLICKABLE);
    return ESP_OK;
}

static esp_err_t _cc_card_height_on_ui(void *arg)
{
    return host_lv_sys_layer_card_height(arg) ? ESP_OK : ESP_ERR_NOT_FOUND;
}

static esp_err_t _cc_slider_count_on_ui(void *arg)
{
    return host_lv_visible_slider_at_count(arg) ? ESP_OK :
           ESP_ERR_NOT_FOUND;
}

static esp_err_t _touch_on_ui(void *arg)
{
    touch_request_t *request = arg;
    if (request->action == TOUCH_ACTION_PRESS)
    {
        request->handled = request->target != NULL ?
                           host_lv_touch_press_object(request->target,
                               request->x, request->y) :
                           host_lv_touch_press(request->x, request->y);
    }
    else if (request->action == TOUCH_ACTION_MOVE)
    {
        request->handled = host_lv_touch_move(request->x, request->y);
    }
    else if (request->action == TOUCH_ACTION_RELEASE)
    {
        request->handled = host_lv_touch_release(request->x, request->y);
    }
    else
    {
        host_lv_touch_reset();
        request->handled = true;
    }
    return ESP_OK;
}

static esp_err_t _query_system_gesture_on_ui(void *arg)
{
    system_gesture_snapshot_t *state = arg;
    memset(state, 0, sizeof(*state));
    state->object_count = host_lv_system_object_count();
    for (size_t index = 0; index < state->object_count; ++index)
    {
        host_lv_system_object_snapshot_t object;
        assert(host_lv_system_object_snapshot(index, &object));
        if (object.text != NULL && strcmp(object.text, LV_SYMBOL_LEFT) == 0 &&
                lv_obj_get_parent(object.object) == state->indicator.object)
        {
            state->arrow_found = true;
            state->arrow_visible = object.visible;
            state->arrow = object;
        }
        else if (object.width == GESTURE_EDGE_WIDTH && object.height == 448)
        {
            if (object.x == 0)
            {
                state->left_edge_found = true;
                state->left_edge = object;
            }
            else
            {
                state->right_edge_found = true;
                state->right_edge = object;
            }
            if (object.visible)
            {
                ++state->visible_edge_count;
            }
        }
        else if (object.canvas && object.width == GESTURE_CANVAS_WIDTH &&
                 object.height == GESTURE_CANVAS_HEIGHT)
        {
            state->indicator_found = true;
            state->indicator_visible = object.visible;
            state->indicator = object;
        }
    }
    state->pointer_target_found = host_lv_pointer_target_snapshot(
                                      &state->pointer_target);
    state->active_screen_found = host_lv_active_screen_snapshot(
                                     &state->active_screen);
    return ESP_OK;
}

static esp_err_t _query_snapshot_transition_counts_on_ui(void *arg)
{
    snapshot_transition_counts_t *counts = arg;
    counts->captures = host_lv_snapshot_capture_count();
    counts->animation_starts = host_lv_generic_animation_start_count();
    counts->live_animations = host_lv_generic_animation_count();
    counts->live_allocations = host_lv_snapshot_live_allocation_count();
    counts->allocation_calls = host_lv_snapshot_allocation_call_count();
    return ESP_OK;
}

static esp_err_t _query_gesture_curve_on_ui(void *arg)
{
    gesture_curve_snapshot_t *snapshot = arg;
    snapshot->valid = true;
    for (size_t row = 0U; row < GESTURE_CURVE_SAMPLE_COUNT; ++row)
    {
        for (int32_t x = 0; x < GESTURE_CANVAS_WIDTH; ++x)
        {
            if (!host_lv_canvas_alpha_snapshot(
                        snapshot->canvas, x, s_gesture_curve_sample_y[row],
                        &snapshot->alpha[row][x]))
            {
                snapshot->valid = false;
                return ESP_OK;
            }
        }
    }
    return ESP_OK;
}

static esp_err_t _presentation_init_on_ui(void *arg)
{
    (void)arg;
    return app_manager_presentation_init();
}

static esp_err_t _back_gesture_init_on_ui(void *arg)
{
    (void)arg;
    s_original_touch_read_cb = lv_indev_get_read_cb(host_lv_pointer_indev());
    return app_manager_back_gesture_init(lv_display_get_default(),
                                         host_lv_pointer_indev());
}

static lv_obj_t *s_modal_probe;
static lv_obj_t *s_screen_modal_probe;
static lv_obj_t *s_sys_modal_probe;

static esp_err_t _create_screen_modal_probe_on_ui(void *arg)
{
    (void)arg;
    lv_display_t *display = lv_display_get_default();
    if (display == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    lv_obj_t *screen = lv_display_get_screen_active(display);
    if (screen == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    s_screen_modal_probe = lv_obj_create(screen);
    if (s_screen_modal_probe == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_pos(s_screen_modal_probe, 0, 0);
    lv_obj_set_size(s_screen_modal_probe,
                    lv_display_get_horizontal_resolution(display),
                    lv_display_get_vertical_resolution(display));
    lv_obj_set_clickable(s_screen_modal_probe, true);
    lv_obj_set_user_flag(s_screen_modal_probe, 1U, true);
    return ESP_OK;
}

static esp_err_t _delete_screen_modal_probe_on_ui(void *arg)
{
    (void)arg;
    if (s_screen_modal_probe != NULL)
    {
        lv_obj_delete(s_screen_modal_probe);
        s_screen_modal_probe = NULL;
    }
    return ESP_OK;
}

static esp_err_t _create_sys_modal_probe_on_ui(void *arg)
{
    (void)arg;
    lv_display_t *display = lv_display_get_default();
    if (display == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    lv_obj_t *layer = lv_display_get_layer_sys(display);
    if (layer == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    s_sys_modal_probe = lv_obj_create(layer);
    if (s_sys_modal_probe == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_pos(s_sys_modal_probe, 0, 0);
    lv_obj_set_size(s_sys_modal_probe,
                    lv_display_get_horizontal_resolution(display),
                    lv_display_get_vertical_resolution(display));
    lv_obj_set_clickable(s_sys_modal_probe, true);
    lv_obj_set_user_flag(s_sys_modal_probe, 1U, true);
    lv_obj_move_to_index(s_sys_modal_probe, -1);
    return ESP_OK;
}

static esp_err_t _delete_sys_modal_probe_on_ui(void *arg)
{
    (void)arg;
    if (s_sys_modal_probe != NULL)
    {
        lv_obj_delete(s_sys_modal_probe);
        s_sys_modal_probe = NULL;
    }
    return ESP_OK;
}

static esp_err_t _create_modal_probe_on_ui(void *arg)
{
    (void)arg;
    lv_obj_t *layer = lv_display_get_layer_top(lv_display_get_default());
    if (layer == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    s_modal_probe = lv_obj_create(layer);
    if (s_modal_probe == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_pos(s_modal_probe, 0, 0);
    lv_obj_set_size(s_modal_probe,
                    lv_display_get_horizontal_resolution(
                        lv_display_get_default()),
                    lv_display_get_vertical_resolution(
                        lv_display_get_default()));
    lv_obj_set_clickable(s_modal_probe, true);
    lv_obj_set_user_flag(s_modal_probe, 1U, true);
    return ESP_OK;
}

static esp_err_t _delete_modal_probe_on_ui(void *arg)
{
    (void)arg;
    if (s_modal_probe != NULL)
    {
        lv_obj_delete(s_modal_probe);
        s_modal_probe = NULL;
    }
    return ESP_OK;
}

static esp_err_t _switcher_init_on_ui(void *arg)
{
    (void)arg;
    return app_manager_task_switcher_init(lv_display_get_default());
}

static esp_err_t _runtime_deinit_on_ui(void *arg)
{
    (void)arg;
    esp_err_t result = app_manager_task_switcher_deinit();
    if (result == ESP_OK)
    {
        result = app_manager_lifecycle_deinit();
    }
    if (result == ESP_OK)
    {
        result = app_manager_back_gesture_deinit();
    }
    if (result == ESP_OK)
    {
        result = app_manager_presentation_deinit();
        assert(lv_indev_get_read_cb(host_lv_pointer_indev()) ==
               s_original_touch_read_cb);
    }
    return result;
}

static bool _ui_has_text(const char *text)
{
    text_query_t query = {.text = text};
    assert(app_manager_ui_call(_query_text_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    return query.found;
}

static bool _transition_target_has_text(const char *text)
{
    text_query_t query = {.text = text};
    assert(app_manager_ui_call(_query_transition_target_text_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    return query.found;
}

static size_t _ui_visible_text_count(const char *text)
{
    text_count_query_t query =
    {
        .text = text,
    };
    assert(app_manager_ui_call(_query_text_count_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    return query.count;
}

static bool _ui_text_has_font(const char *text,
                              const lv_font_t *font)
{
    font_query_t query =
    {
        .text = text,
        .font = font,
    };
    assert(app_manager_ui_call(_query_font_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    return query.found;
}

static label_layout_query_t _ui_label_layout(const char *text,
        const lv_font_t *font)
{
    label_layout_query_t query =
    {
        .text = text,
        .font = font,
    };
    assert(app_manager_ui_call(_query_label_layout_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    if (!query.found)
    {
        fprintf(stderr, "layout query not found: '%s' font=%p\n", text, (void *)font);
    }
    assert(query.found);
    return query;
}

static label_input_query_t _ui_label_input(const char *text,
        const lv_font_t *font)
{
    label_input_query_t query =
    {
        .text = text,
        .font = font,
    };
    assert(app_manager_ui_call(_query_label_input_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
    return query;
}

static snapshot_transition_counts_t _snapshot_transition_counts(void)
{
    snapshot_transition_counts_t counts = {0};
    assert(app_manager_ui_call(_query_snapshot_transition_counts_on_ui,
                               &counts, UI_TIMEOUT_MS) == ESP_OK);
    return counts;
}

static bool _touch(touch_action_t action, int32_t x, int32_t y)
{
    touch_request_t request =
    {
        .action = action,
        .x = x,
        .y = y,
    };
    assert(app_manager_ui_call(_touch_on_ui, &request,
                               UI_TIMEOUT_MS) == ESP_OK);
    return request.handled;
}

static bool _touch_object(lv_obj_t *object, int32_t x, int32_t y)
{
    touch_request_t request =
    {
        .action = TOUCH_ACTION_PRESS,
        .x = x,
        .y = y,
        .target = object,
    };
    assert(app_manager_ui_call(_touch_on_ui, &request,
                               UI_TIMEOUT_MS) == ESP_OK);
    return request.handled;
}

static esp_err_t _pull_active_page_on_ui(void *arg)
{
    bool *handled = arg;
    lv_obj_t *screen = lv_screen_active();
    assert(screen != NULL);
    lv_obj_t *root = NULL;
    const uint32_t child_count = lv_obj_get_child_count(screen);
    for (uint32_t index = 0U; index < child_count; ++index)
    {
        lv_obj_t *child = lv_obj_get_child(screen, (int32_t)index);
        if (child != NULL && lv_obj_is_clickable(child) &&
                lv_obj_get_width(child) >= 300 &&
                lv_obj_get_height(child) >= 400)
        {
            root = child;
            break;
        }
    }
    if (root == NULL)
    {
        *handled = false;
        return ESP_OK;
    }
    *handled = host_lv_touch_press_object(root, 100, 160);
    if (*handled)
    {
        *handled = host_lv_touch_move(100, 220);
    }
    if (*handled)
    {
        *handled = host_lv_touch_release(100, 220);
    }
    return ESP_OK;
}

static bool _try_pull_active_page(void)
{
    bool handled = false;
    assert(app_manager_ui_call(_pull_active_page_on_ui, &handled,
                               UI_TIMEOUT_MS) == ESP_OK);
    return handled;
}

static void _pull_active_page(void)
{
    assert(_try_pull_active_page());
}

static unsigned _page_refresh_count(const char *app_id)
{
    if (strcmp(app_id, APP_MANAGER_ID_WEATHER) == 0)
    {
        return host_weather_refresh_count();
    }
    assert(strcmp(app_id, APP_MANAGER_ID_SETTINGS) == 0);
    return host_connectivity_manager_call_count(
               HOST_CONNECTIVITY_MANAGER_CALL_REQUEST_SCAN);
}

static void _test_real_page_pull_resume(
    const char *app_id, const char *page_id, size_t active_timers)
{
    const unsigned refreshes_before = _page_refresh_count(app_id);
    _pull_active_page();
    assert(_page_refresh_count(app_id) == refreshes_before + 1U);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_lv_resource_counts().timers == 0U);
    assert(!_try_pull_active_page());
    assert(_page_refresh_count(app_id) == refreshes_before + 1U);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_page_is_actived(app_id, page_id));
    assert(_lv_resource_counts().timers == active_timers);
    _pull_active_page();
    assert(_page_refresh_count(app_id) == refreshes_before + 2U);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_lv_resource_counts().timers == 0U);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_page_is_actived(app_id, page_id));
    assert(_lv_resource_counts().timers == active_timers);
}

static system_gesture_snapshot_t _system_gesture_snapshot(void)
{
    system_gesture_snapshot_t state;
    assert(app_manager_ui_call(_query_system_gesture_on_ui, &state,
                               UI_TIMEOUT_MS) == ESP_OK);
    return state;
}

static gesture_curve_snapshot_t _gesture_curve_snapshot(
    const lv_obj_t *canvas)
{
    gesture_curve_snapshot_t snapshot = {.canvas = canvas};
    assert(app_manager_ui_call(_query_gesture_curve_on_ui, &snapshot,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(snapshot.valid);
    return snapshot;
}

static size_t _gesture_curve_coverage(const lv_opa_t *row)
{
    size_t coverage = GESTURE_CANVAS_WIDTH;
    while (coverage > 0U && row[coverage - 1U] == LV_OPA_TRANSP)
    {
        --coverage;
    }
    return coverage;
}

static void _assert_left_gesture_curve(
    const gesture_curve_snapshot_t *curve)
{
    static const size_t expected_coverage[GESTURE_CURVE_SAMPLE_COUNT] =
    {
        28U, 46U, 62U, 46U, 28U,
    };

    for (size_t row = 0U; row < GESTURE_CURVE_SAMPLE_COUNT; ++row)
    {
        assert(_gesture_curve_coverage(curve->alpha[row]) ==
               expected_coverage[row]);
        assert(curve->alpha[row][0] == LV_OPA_COVER);
    }
    assert(memcmp(curve->alpha[0], curve->alpha[4],
                  GESTURE_CANVAS_WIDTH) == 0);
    assert(memcmp(curve->alpha[1], curve->alpha[3],
                  GESTURE_CANVAS_WIDTH) == 0);
    assert(curve->alpha[1][44] == LV_OPA_COVER);
    assert(curve->alpha[1][45] == 46);
    assert(curve->alpha[1][46] == LV_OPA_TRANSP);
    assert(curve->alpha[2][60] == LV_OPA_COVER);
    assert(curve->alpha[2][61] == 253);
    assert(curve->alpha[2][62] == LV_OPA_TRANSP);
}

static void _assert_mirrored_gesture_curve(
    const gesture_curve_snapshot_t *left,
    const gesture_curve_snapshot_t *right)
{
    for (size_t row = 0U; row < GESTURE_CURVE_SAMPLE_COUNT; ++row)
    {
        for (size_t x = 0U; x < GESTURE_CANVAS_WIDTH; ++x)
        {
            assert(right->alpha[row][x] ==
                   left->alpha[row][GESTURE_CANVAS_WIDTH - x - 1U]);
        }
    }
}

static void _assert_same_screen(
    const host_lv_system_object_snapshot_t *expected,
    const host_lv_system_object_snapshot_t *actual)
{
    assert(expected->object == actual->object);
    assert(expected->x == actual->x);
    assert(expected->y == actual->y);
    assert(expected->width == actual->width);
    assert(expected->height == actual->height);
    assert(expected->opacity == actual->opacity);
}

static void _assert_indicator_hidden(void)
{
    const system_gesture_snapshot_t system = _system_gesture_snapshot();
    assert(system.indicator_found);
    assert(!system.indicator_visible);
    assert(system.arrow_found);
    assert(!system.arrow_visible);
}

static void _click_action(const char *title)
{
    const esp_err_t result = app_manager_ui_call(
                                 _click_action_on_ui, (void *)title,
                                 UI_TIMEOUT_MS);
    if (result != ESP_OK)
    {
        fprintf(stderr, "click_action failed: %s\\n", title);
    }
    assert(result == ESP_OK);
}

static esp_err_t _try_tap_action(const char *title)
{
    return app_manager_ui_call(_tap_action_on_ui, (void *)title, UI_TIMEOUT_MS);
}

static void _tap_action(const char *title)
{
    const esp_err_t result = _try_tap_action(title);
    if (result != ESP_OK)
    {
        fprintf(stderr, "tap_action failed: %s\\n", title);
    }
    assert(result == ESP_OK);
}

static void _click_back(void)
{
    const esp_err_t result = app_manager_ui_call(_click_back_on_ui, NULL,
        UI_TIMEOUT_MS);
    if (result == ESP_ERR_NOT_FOUND)
    {
        /* Pages without a title button use the same left-edge gesture as the
         * device.  Keep the test on the real input path instead of invoking
         * navigation directly. */
        assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
        assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
        assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    }
    else
    {
        assert(result == ESP_OK);
    }
}

static bool _wait_for_text(const char *text)
{
    bool found = false;
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS && !found; ++attempt)
    {
        found = _ui_has_text(text);
        if (!found)
        {
            _sleep_one_ms();
        }
    }
    return found;
}

static bool _wait_for_text_with_timers(const char *text)
{
    bool found = false;
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS && !found; ++attempt)
    {
        assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                                   UI_TIMEOUT_MS) == ESP_OK);
        found = _ui_has_text(text);
        if (!found)
        {
            _sleep_one_ms();
        }
    }
    return found;
}

static bool _wait_for_active(const char *app_id)
{
    bool active = false;
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS && !active; ++attempt)
    {
        active = app_manager_is_actived(app_id);
        if (!active)
        {
            _sleep_one_ms();
        }
    }
    return active;
}

static bool _wait_for_page_active(const char *app_id, const char *page_id)
{
    bool active = false;
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS && !active; ++attempt)
    {
        active = app_page_is_actived(app_id, page_id);
        if (!active)
        {
            _sleep_one_ms();
        }
    }
    return active;
}

static __attribute__((unused)) bool _wait_for_time_alarm_state(bool expected)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (host_time_alarm_is_enabled() == expected)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static __attribute__((unused)) bool _wait_for_time_sync_state(bool expected)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (host_time_sync_is_owned() == expected)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static __attribute__((unused)) bool _wait_for_time_sync_request_entered(void)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (host_time_sync_request_entered())
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_for_dynamic_task_count(size_t expected)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (host_dynamic_task_count() == expected)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_for_transitioning(void)
{
    bool transitioning = false;
    for (unsigned attempt = 0;
            attempt < WAIT_ATTEMPTS && !transitioning; ++attempt)
    {
        transitioning = app_manager_is_transitioning();
        if (!transitioning)
        {
            _sleep_one_ms();
        }
    }
    return transitioning;
}

static void _assert_event_slot_headroom(size_t occupied)
{
    event_bus_sub_handle_t handles[EVENT_BUS_MAX_SUBSCRIBERS];
    assert(occupied <= EVENT_BUS_MAX_SUBSCRIBERS);
    const size_t available = EVENT_BUS_MAX_SUBSCRIBERS - occupied;
    for (size_t index = 0; index < available; ++index)
    {
        assert(event_bus_subscribe(CROSS_LAYER_TEST_MSG,
                                   EVENT_BUS_SUB_TYPE_ANY,
                                   _subscription_probe_callback, NULL,
                                   EVENT_BUS_DISPATCH_UI,
                                   &handles[index]) == ESP_OK);
    }
    event_bus_sub_handle_t overflow = EVENT_BUS_SUB_HANDLE_INVALID;
    assert(event_bus_subscribe(CROSS_LAYER_TEST_MSG,
                               EVENT_BUS_SUB_TYPE_ANY,
                               _subscription_probe_callback, NULL,
                               EVENT_BUS_DISPATCH_UI,
                               &overflow) == ESP_ERR_NO_MEM);
    for (size_t index = 0; index < available; ++index)
    {
        assert(event_bus_unsubscribe(handles[index]) == ESP_OK);
    }
}

static bsp_display_metrics_t s_display_metrics;

bsp_display_metrics_t bsp_display_get_metrics(void)
{
    return s_display_metrics;
}

static void _test_safe_padding(void)
{
    host_lv_reset();
    lv_obj_t *content = lv_obj_create(lv_screen_active());
    assert(content != NULL);
    lv_obj_set_style_pad_all(content, 8, 0);
    lv_obj_set_style_pad_left(content, 32, 0);
    app_ui_apply_safe_padding(content, true, true, true);
    assert(lv_obj_get_style_pad_right(content, LV_PART_MAIN) == 8);

    s_display_metrics = (bsp_display_metrics_t)
    {
        .width = 480,
        .height = 480,
        .outline =
        {
            .active_width_um = 38390,
            .active_height_um = 38390,
            .corner_radius_um = {6000, 6000, 6000, 6000},
            .corner_radius_tolerance_um = 200,
        },
    };
    app_ui_apply_safe_padding(content, true, false, true);
    assert(lv_obj_get_style_pad_left(content, LV_PART_MAIN) == 32);
    assert(lv_obj_get_style_pad_right(content, LV_PART_MAIN) == 23);
    assert(lv_obj_get_style_pad_top(content, LV_PART_MAIN) == 8);
    assert(lv_obj_get_style_pad_bottom(content, LV_PART_MAIN) == 23);
    lv_obj_delete(content);
    s_display_metrics = (bsp_display_metrics_t)
    {
        0
    };
}

static void _initialize_stack(void)
{
    host_runtime_reset();
    home_style_prefs_t home_style = {0};
    assert(home_style_load(&home_style) == ESP_OK);
    assert(home_style.style == HOME_STYLE_AQUARIUM);
    /* Existing clock and weather checks need the overview face. */
    home_style.style = HOME_STYLE_TODAY;
    assert(home_style_save(&home_style) == ESP_OK);
    assert(!app_manager_back_gesture_is_enabled());
    assert(app_theme_init() == ESP_OK);
    for (int id = 0; id < APP_THEME_FONT_MAX; ++id)
    {
        s_theme_fonts[id].marker = (uint8_t)(id + 10);
        assert(app_theme_set_font((app_theme_font_id_t)id,
                                  &s_theme_fonts[id]) == ESP_OK);
    }
    assert(app_manager_mailbox_init() == ESP_OK);
    assert(event_bus_init() == ESP_OK);
    assert(onboarding_service_init() == ESP_OK);
    assert(music_service_init(NULL) == ESP_OK);
    const timer_service_config_t timer_config =
    {
        .monotonic_time_us = esp_timer_get_time,
    };
    assert(timer_service_init(&timer_config) == ESP_OK);

    app_manager_ui_dispatch_fn dispatcher = NULL;
    assert(app_manager_get_ui_dispatch_fn(&dispatcher) == ESP_OK);
    assert(dispatcher != NULL);
    assert(event_bus_register_ui_dispatch(
               dispatcher, EVENT_BUS_MAX_PENDING_UI_BATCHES) == ESP_OK);

    const ptrdiff_t app_descriptor_count =
        _app_manager_apps_end - _app_manager_apps_start;
    assert(app_descriptor_count == (ptrdiff_t)BUILTIN_APP_COUNT);
    for (size_t index = 0U; index < BUILTIN_APP_COUNT; ++index)
    {
        bool found = false;
        for (ptrdiff_t slot = 0; slot < app_descriptor_count; ++slot)
        {
            if (strcmp(_app_manager_apps_start[slot].id,
                       s_expected_app_ids[index]) == 0)
            {
                assert(_app_manager_apps_start[slot].icon_id != APP_MANAGER_CHARGING_IMAGE_ID);
                found = true;
                break;
            }
        }
        assert(found);
    }
    assert(app_manager_register_builtin_descriptors(
               _app_manager_apps_start,
               (size_t)app_descriptor_count) == ESP_OK);
    assert(app_manager_builtin_registry_validate() == ESP_OK);
    assert(app_manager_builtin_discover() == (int)BUILTIN_APP_COUNT);
#if defined(MT_PRODUCT_HAS_NOTES_APP)
    const app_manager_app_desc_t *notes =
        app_manager_builtin_find_by_id(APP_MANAGER_ID_NOTES);
    assert(notes != NULL && strcmp(notes->root_page_id, "root") == 0);
    assert(app_manager_builtin_find_page(notes, "editor") != NULL);
#endif
    assert(app_manager_ui_call(_presentation_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_lifecycle_configure(
               0, APP_MANAGER_RESIDENT_REJECT,
               NULL, NULL, NULL, NULL, battery_service_foreground) == ESP_OK);
    assert(app_manager_lifecycle_init() == ESP_OK);
    assert(app_manager_navigation_init() == ESP_OK);
    assert(app_manager_ui_call(_back_gesture_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_switcher_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    memset(s_lifecycle_observations, 0,
           sizeof(s_lifecycle_observations));
    s_lifecycle_observation_count = 0;
    app_manager_lifecycle_host_set_observer(_lifecycle_observer);
}

static void _publish_weather_and_wait(void)
{
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
}

static void _step_weather_clock(int64_t epoch)
{
    host_time_set_local_epoch(epoch);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
}

static void _test_weather_clock_changes(void)
{
    _step_weather_clock(1785931210);
    assert(_ui_has_text("更新于 08:00"));
    _step_weather_clock(1785974400);
    assert(_ui_has_text("08/05 08:00"));
    _step_weather_clock(1785931210);
    assert(_ui_has_text("更新于 08:00"));
    assert(_ui_has_text("预警记录"));
    assert(_ui_has_text("时段已过"));

    host_time_set_local_epoch(1785909590);
    host_weather_set_hourly_freshness(true, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("暴雨红色预警"));
    assert(_ui_has_text("2 条"));
    assert(_ui_has_text("更新于 08:00"));
    host_weather_set_current_freshness(true, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("缓存 08:00"));
    host_weather_set_current_freshness(true, true);
    _publish_weather_and_wait();
    assert(_ui_has_text("已过期 08:00"));
    host_weather_set_current_freshness(false, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("更新于 08:00"));
    host_weather_set_service_state(WEATHER_SERVICE_STATE_WAITING_NETWORK, 0U);
    _publish_weather_and_wait();
    assert(_ui_has_text("离线 · 缓存 08:00"));
    assert(!_ui_visible_text_count("Wi-Fi 设置"));
    host_weather_set_refresh_result(ESP_ERR_INVALID_STATE);
    _click_action(LV_SYMBOL_REFRESH);
    assert(_ui_has_text("离线 · 缓存 08:00"));
    host_weather_set_refresh_result(ESP_OK);
    host_weather_set_current_freshness(true, true);
    _publish_weather_and_wait();
    assert(_ui_has_text("离线 · 已过期 08:00"));
    _step_weather_clock(1785974400);
    assert(_ui_has_text("离线 · 已过期\n08/05 08:00"));
    host_weather_set_current_freshness(false, false);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    host_time_set_local_epoch(1785909590);
    _publish_weather_and_wait();
    const label_layout_query_t alert_layout =
        _ui_label_layout("暴雨红色预警", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(alert_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(alert_layout.parent_height == APP_UI_CHIP_HEIGHT);
    assert(_ui_has_text("最高降水率 24%"));
    assert(!_ui_has_text("缓存预报"));

    host_time_set_local_epoch(1785909600);
    host_weather_set_hourly_freshness(false, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("高温橙色预警"));
    assert(_ui_has_text("1 条"));

    host_time_set_local_epoch(1785931210);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("时段已过"));
    host_time_set_local_epoch(1785931190);
    host_weather_set_alert_freshness(true, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("20时"));
    assert(!_ui_has_text("时段已过"));

    host_time_set_local_epoch(-1);
    host_weather_set_alert_freshness(false, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("预警记录"));
    host_time_set_local_epoch(1785909590);
    host_weather_set_hourly_freshness(true, false);
    _publish_weather_and_wait();
    assert(_ui_has_text("暴雨红色预警"));
    host_time_set_local_epoch(0);
    host_weather_set_hourly_freshness(false, false);
    _publish_weather_and_wait();
}

static void _test_weather_hour_batches(void)
{
    const lv_resource_counts_t first = _lv_resource_counts();
    /* The active page clock outlives the incremental hourly-card loader. */
    assert(first.timers == 2U);
    assert(_ui_has_text("12:00"));
    assert(!_ui_has_text("13:00"));
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("14:00"));
    assert(!_ui_has_text("15:00"));
    _click_action("实况");
    assert(_lv_resource_counts().timers == 1U);
    const size_t paused = _lv_resource_counts().objects;
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_lv_resource_counts().objects == paused);
    host_weather_set_hour_count(3U);
    _publish_weather_and_wait();
    _click_action("逐小时");
    assert(_ui_has_text("09:00 - 11:00"));
    assert(!_ui_has_text("12:00"));
    assert(_lv_resource_counts().timers == 1U);
    host_weather_set_hour_count(12U);
    _publish_weather_and_wait();
    assert(_lv_resource_counts().objects == first.objects);
    for (unsigned step = 0U; step < 4U; ++step)
    {
        assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    }
    assert(_ui_has_text("20:00"));
    assert(_lv_resource_counts().timers == 1U);
}

static void MT_TEST_MAYBE_UNUSED _test_first_run_setup(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_START_EXCLUSIVE, APP_MANAGER_ID_SETUP, NULL) == ESP_OK);
    assert(_wait_for_text("欢迎使用 MicroTech"));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) == ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_ERR_INVALID_STATE);
    host_onboarding_set_save_result(ESP_FAIL);
    _click_action("稍后设置");
    assert(_wait_for_text("引导记录未保存"));
    _click_action("重试保存");
    assert(_wait_for_text("仅本次进入主页"));
    _click_action("仅本次进入主页");
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!app_manager_is_page_present(APP_MANAGER_ID_SETUP, "root"));
    assert(app_manager_get_running_apps() == 1U);
    onboarding_service_state_t state;
    assert(onboarding_service_get_state(&state) == ESP_OK && state == ONBOARDING_SERVICE_PENDING);
    host_onboarding_set_save_result(ESP_OK);
}

static void MT_TEST_MAYBE_UNUSED _test_real_app_navigation(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_ui_has_text("08:30"));
    assert(_ui_has_text("00"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_HOME, "root"));
    assert(_lv_resource_counts().screens == 2U);

    power_service_snapshot_t snapshot =
    {
        .info = {
            .battery_voltage_mv = 4020,
            .battery_percent = 90,
            .is_charging = true,
            .is_vbus_connected = true,
        },
        .sampled_at_ms = 234567,
        .valid = true,
    };
    host_power_set_snapshot(&snapshot);
    assert(event_bus_publish(
               POWER_SERVICE_MSG,
               POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE,
               &snapshot, sizeof(snapshot),
               EVENT_BUS_PUBLISH_FLAG_UI_LATEST) == ESP_OK);
    assert(_wait_for_text("90%"));
    assert(_ui_has_text(LV_SYMBOL_CHARGE));
    const unsigned reads = host_weather_snapshot_acquire_count();
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_weather_snapshot_acquire_count() == reads);
    host_weather_set_current_freshness(true, true);
    assert(host_weather_publish(true) == ESP_OK);
    assert(_wait_for_text("已过期 08/05 08:00"));
    host_weather_set_current_freshness(true, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(_wait_for_text("缓存 08/05 08:00"));
    host_weather_set_current_freshness(false, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(_wait_for_text("多云"));

    _click_action("Shenzhen");
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    assert(_ui_has_text("Shenzhen"));
    assert(_ui_has_text("31°"));
    assert(_ui_has_text("多云"));
    assert(_ui_has_text("体感36°  高34°  低27°"));
    assert(_ui_has_text("08/05 08:00"));
    assert(_ui_has_text("72%"));
    assert(_ui_has_text("1.8 mm"));
    assert(_ui_visible_text_count(LV_SYMBOL_IMAGE) >= 1U);
    assert(_ui_text_has_font("Shenzhen", &s_theme_fonts[APP_THEME_FONT_HEAD]));
    assert(_ui_text_has_font("31°", &s_theme_fonts[APP_THEME_FONT_DISPLAY]));
    assert(_ui_text_has_font("多云", &s_theme_fonts[APP_THEME_FONT_HEAD]));
    assert(_ui_text_has_font("08/05 08:00",
                             &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(_ui_text_has_font("72%", &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(_ui_text_has_font(LV_SYMBOL_REFRESH, LV_FONT_DEFAULT));
    assert(_ui_text_has_font(LV_SYMBOL_IMAGE, LV_FONT_DEFAULT));
    assert(_ui_text_has_font(LV_SYMBOL_RIGHT, LV_FONT_DEFAULT));
    _assert_event_slot_headroom(1U);

    _test_weather_clock_changes();
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    const label_layout_query_t city_layout = _ui_label_layout(
            "Shenzhen", &s_theme_fonts[APP_THEME_FONT_HEAD]);
    const label_layout_query_t hero_layout = _ui_label_layout(
            "31°", &s_theme_fonts[APP_THEME_FONT_DISPLAY]);
    const label_layout_query_t range_layout = _ui_label_layout(
            "体感36°  高34°  低27°", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    const label_layout_query_t status_layout =
        _ui_label_layout("08/05 08:00",
                         &s_theme_fonts[APP_THEME_FONT_SMALL]);
    const label_layout_query_t metric_layout = _ui_label_layout(
            "72%", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    const label_layout_query_t detail_layout =
        _ui_label_layout("7 天预报",
                         &s_theme_fonts[APP_THEME_FONT_BODY]);
    assert(city_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(hero_layout.parent_height == LV_SIZE_CONTENT);
    assert(range_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(status_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(metric_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(metric_layout.parent_height == LV_SIZE_CONTENT);
    assert(metric_layout.grandparent_height == LV_SIZE_CONTENT);
    assert(detail_layout.parent_height == APP_UI_CHIP_HEIGHT);
    assert(_ui_has_text("最高降水率 9%"));
    assert(_ui_has_text("09时"));
    assert(_ui_has_text("12时"));
    assert(!_ui_has_text("13时"));

    host_weather_set_city("Shenzhen-Guangdong-Weather-Location");
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    const label_layout_query_t long_city_layout =
        _ui_label_layout("Shenzhen-Guangdong-Weather-Location",
                         &s_theme_fonts[APP_THEME_FONT_HEAD]);
    assert(long_city_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(long_city_layout.parent_height == LV_SIZE_CONTENT);
    assert(_ui_text_has_font("Shenzhen-Guangdong-Weather-Location",
                             &s_theme_fonts[APP_THEME_FONT_HEAD]));

    host_weather_set_city("Shenzhen");
    host_weather_set_district("Nanshan");
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("Shenzhen·Nanshan"));
    assert(_ui_text_has_font("Shenzhen·Nanshan",
                             &s_theme_fonts[APP_THEME_FONT_HEAD]));
    host_weather_set_district(NULL);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("Shenzhen"));
    assert(!_ui_has_text("Shenzhen·"));
    host_weather_set_city(NULL);
    host_weather_set_district("Nanshan");
    assert(host_weather_publish(false) == ESP_OK);
    assert(_wait_for_text("Nanshan"));
    host_weather_set_district(NULL);
    assert(host_weather_publish(false) == ESP_OK);
    assert(_wait_for_text("Guangdong"));
    host_weather_set_region(NULL);
    assert(host_weather_publish(false) == ESP_OK);
    assert(_wait_for_text("当前位置"));
    host_weather_set_previous_location(true);
    assert(host_weather_publish(false) == ESP_OK);
    assert(_wait_for_text("上次位置"));
    assert(!_ui_has_text("当前无气象预警"));
    assert(!_ui_visible_text_count("7 天预报"));
    assert(!_ui_visible_text_count("逐小时"));
    assert(_ui_has_text("体感36°"));
    host_weather_set_previous_location(false);
    host_weather_set_region("Guangdong");
    host_weather_set_city("Shenzhen");

    host_weather_set_layout_extremes(true);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("雷阵雨伴有冰雹和大风"));
    assert(_ui_has_text("体感-100°  高100°  低-100°"));
    assert(_ui_has_text("6553.5 mm"));
    assert(_ui_has_text("1000 km/h"));
    const label_layout_query_t long_condition_layout = _ui_label_layout(
            "雷阵雨伴有冰雹和大风", &s_theme_fonts[APP_THEME_FONT_HEAD]);
    const label_layout_query_t extreme_range_layout = _ui_label_layout(
            "体感-100°  高100°  低-100°",
            &s_theme_fonts[APP_THEME_FONT_SMALL]);
    const label_layout_query_t extreme_metric_layout = _ui_label_layout(
            "1000 km/h", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(long_condition_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(long_condition_layout.parent_height == LV_SIZE_CONTENT);
    assert(extreme_range_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(extreme_metric_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(extreme_metric_layout.parent_height == LV_SIZE_CONTENT);
    assert(extreme_metric_layout.grandparent_height == LV_SIZE_CONTENT);
    host_weather_set_layout_extremes(false);
    host_weather_set_city("Shenzhen");
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    unsigned refreshes = host_weather_refresh_count();
    _click_action(LV_SYMBOL_REFRESH);
    assert(host_weather_refresh_count() == refreshes + 1U);
    assert(_ui_has_text("已请求更新"));
    host_weather_set_refresh_result(ESP_ERR_TIMEOUT);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_RATE_LIMITED, 23U);
    _click_action(LV_SYMBOL_REFRESH);
    assert(_ui_has_text("23 秒后可刷新"));
    host_weather_set_refresh_result(ESP_OK);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);

    _click_action("7 天预报");
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "forecast"));
    assert(_ui_has_text("降水 0.0 mm"));
    assert(_ui_has_text("UV 7"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _click_action("09时");
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "forecast"));
    assert(_ui_has_text("09:00"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _click_action("多云");
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "forecast"));
    assert(_ui_has_text("实况"));
    assert(_ui_has_text("逐小时"));
    assert(_ui_has_text("7 天"));
    assert(_ui_has_text("35.6°C"));
    assert(_ui_text_has_font("实况", &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(_ui_text_has_font("35.6°C",
                             &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(_ui_has_text("3 级"));
    assert(!_ui_has_text("3 级 级"));
    host_weather_set_service_state(WEATHER_SERVICE_STATE_AUTH_ERROR, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("认证失败，显示已有数据"));
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_current_freshness(true, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("实况数据来自缓存"));
    host_weather_set_current_freshness(false, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("实况数据来自缓存"));

    _click_action("逐小时");
    _test_weather_hour_batches();
    assert(_ui_has_text("09:00 - 20:00"));
    assert(_ui_has_text("29° ~ 32°"));
    assert(_ui_text_has_font("29° ~ 32°", &s_theme_fonts[APP_THEME_FONT_SMALL]));
    const label_layout_query_t chart_scale_layout =
        _ui_label_layout("29° ~ 32°", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(chart_scale_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(chart_scale_layout.width == LV_SIZE_CONTENT);
    assert(chart_scale_layout.height == LV_SIZE_CONTENT);
    assert(chart_scale_layout.parent_height == LV_SIZE_CONTENT);
    assert(_ui_has_text("降水 0%"));
    assert(_ui_has_text("湿度 65% · 10 km/h"));
    assert(_ui_text_has_font("湿度 65% · 10 km/h",
                             &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("湿度 65% · 10 km/h"));

    /* A live snapshot rebuild must preserve the hourly list position. The
     * label is inside the row; two parent hops reach the scrolling list. */
    const char *hourly_anchor = "湿度 65% · 10 km/h";
    const lv_font_t *hourly_font = &s_theme_fonts[APP_THEME_FONT_SMALL];
    const label_layout_query_t hourly_layout =
        _ui_label_layout(hourly_anchor, hourly_font);
    const label_input_query_t hourly_input =
        _ui_label_input(hourly_anchor, hourly_font);
    assert(hourly_layout.found);
    assert(!hourly_input.parent_scrollable);
    _set_label_ancestor_scroll_y(hourly_anchor, hourly_font, 3U, 4096);
    const int32_t hourly_scroll =
        _ui_label_ancestor_scroll_y(hourly_anchor, hourly_font, 3U);
    const int32_t hourly_requested =
        _ui_label_ancestor_requested_scroll_y(hourly_anchor, hourly_font, 3U);
    assert(hourly_requested == 4096);
    assert(hourly_scroll > 0);
    assert(hourly_scroll < hourly_requested);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_RATE_LIMITED, 75U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text(hourly_anchor));
    assert(_ui_has_text("请求受限，显示已有数据"));
    assert(_ui_label_ancestor_scroll_y(hourly_anchor, hourly_font, 3U) ==
           hourly_scroll);
    assert(_ui_label_ancestor_requested_scroll_y(hourly_anchor, hourly_font,
            3U) == hourly_requested);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_layout_extremes(true);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("6553.5 mm"));
    assert(_ui_has_text("-100°"));
    assert(_ui_has_text("降水 100%"));
    assert(_ui_has_text("湿度 100% · 1000 km/h"));
    _click_action("7 天");
    assert(_ui_has_text("雷阵雨伴有冰雹"));
    assert(_ui_has_text("降水 6553.5 mm"));
    assert(_ui_has_text("UV 100"));
    const label_layout_query_t long_daily_layout = _ui_label_layout(
            "雷阵雨伴有冰雹",
            &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(long_daily_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(long_daily_layout.parent_height == LV_SIZE_CONTENT);
    host_weather_set_layout_extremes(false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("晴"));
    assert(_ui_has_text("降水 0.0 mm"));
    assert(_ui_has_text("UV 7"));
    assert(_ui_text_has_font("晴",
                             &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("晴"));

    const uint32_t forecast_only = WEATHER_SERVICE_DATA_LOCATION |
                                   WEATHER_SERVICE_DATA_ALERTS |
                                   WEATHER_SERVICE_DATA_HOURLY |
                                   WEATHER_SERVICE_DATA_DAILY;
    host_weather_set_available_mask(forecast_only);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_AUTH_ERROR, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _click_action("实况");
    assert(_ui_has_text("暂无实况数据"));
    assert(_ui_has_text("认证失败，显示已有数据"));
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _click_action("逐小时");
    assert(_ui_has_text("湿度 65% · 10 km/h"));
    host_weather_set_available_mask(
        WEATHER_SERVICE_DATA_LOCATION | WEATHER_SERVICE_DATA_CURRENT |
        WEATHER_SERVICE_DATA_ALERTS | WEATHER_SERVICE_DATA_HOURLY |
        WEATHER_SERVICE_DATA_DAILY);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("湿度 65% · 10 km/h"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _complete_animations();

    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("当前无气象预警"));
    host_weather_set_alert_freshness(true, false);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("预警数据暂不可用"));
    assert(!_ui_has_text("当前无气象预警"));
    assert(!_ui_has_text("缓存"));
    host_weather_set_alert_freshness(false, false);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("当前无气象预警"));
    host_weather_set_alert_freshness(false, true);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("预警数据暂不可用"));
    assert(!_ui_has_text("当前无气象预警"));
    assert(!_ui_has_text("已过期"));
    host_weather_set_alert_freshness(false, false);
    assert(host_weather_publish(true) == ESP_OK);
    host_weather_set_alert_truncated(true);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("预警记录"));
    assert(!_ui_has_text("暴雨红色预警"));
    assert(_ui_has_text("2 条\n已截断"));
    const label_layout_query_t truncated_alert_layout =
        _ui_label_layout("2 条\n已截断", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(truncated_alert_layout.parent_height > APP_UI_CHIP_HEIGHT);
    host_weather_set_alert_truncated(false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_available_mask(forecast_only);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("--°"));
    host_weather_set_available_mask(
        WEATHER_SERVICE_DATA_LOCATION | WEATHER_SERVICE_DATA_CURRENT |
        WEATHER_SERVICE_DATA_ALERTS | WEATHER_SERVICE_DATA_HOURLY |
        WEATHER_SERVICE_DATA_DAILY);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_current_freshness(false, true);
    host_weather_set_location_reused(true);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_AUTH_ERROR, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("认证失败"));
    assert(!_ui_has_text("沿用位置"));
    assert(!_ui_has_text("实况过期"));
    host_weather_set_current_freshness(false, false);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("08/05 08:00"));
    assert(!_ui_has_text("沿用位置"));
    host_weather_set_location_reused(false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_current_freshness(true, false);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_DEGRADED, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("服务降级"));
    assert(!_ui_has_text("缓存"));
    host_weather_set_current_freshness(false, true);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("服务降级"));
    assert(!_ui_has_text("实况过期"));
    host_weather_set_current_freshness(false, false);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_available_mask(0U);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_WAITING_NETWORK, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("等待网络"));
    assert(_ui_has_text("Wi-Fi 设置"));
    _click_action("Wi-Fi 设置");
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, APP_MANAGER_ID_SETTINGS_WIFI));
    _complete_animations();
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _complete_animations();
    assert(_ui_has_text("等待网络"));
    host_weather_set_available_mask(
        WEATHER_SERVICE_DATA_LOCATION | WEATHER_SERVICE_DATA_CURRENT |
        WEATHER_SERVICE_DATA_ALERTS | WEATHER_SERVICE_DATA_HOURLY |
        WEATHER_SERVICE_DATA_DAILY);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);

    host_weather_set_alert_freshness(true, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_WEATHER,
                     WEATHER_PAGE_ALERTS) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "alerts"));
    assert(_ui_has_text("共 2 条气象预警，使用缓存数据"));
    assert(_ui_has_text("严重 · 状态未知"));
    assert(!_ui_has_text("严重 · 预警中"));
    host_weather_set_alert_freshness(false, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("生效 0 条 · 共 2 条"));
    assert(_ui_has_text("严重 · 未生效"));
    assert(_ui_has_text("中等 · 未生效"));
    assert(host_weather_publish(false) == ESP_OK);
    host_weather_set_alert_freshness(true, false);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("预警数据来自缓存，当前预警未知"));
    assert(!_ui_has_text("当前没有生效预警"));
    host_weather_set_alert_freshness(false, false);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("当前没有生效预警"));
    host_weather_set_alert_freshness(false, true);
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("预警数据已过期，当前预警未知"));
    assert(!_ui_has_text("当前没有生效预警"));
    host_weather_set_alert_freshness(false, false);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    host_weather_set_available_mask(
        WEATHER_SERVICE_DATA_LOCATION | WEATHER_SERVICE_DATA_CURRENT |
        WEATHER_SERVICE_DATA_HOURLY | WEATHER_SERVICE_DATA_DAILY);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_RATE_LIMITED, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("请求受限"));
    host_weather_set_available_mask(
        WEATHER_SERVICE_DATA_LOCATION | WEATHER_SERVICE_DATA_CURRENT |
        WEATHER_SERVICE_DATA_ALERTS | WEATHER_SERVICE_DATA_HOURLY |
        WEATHER_SERVICE_DATA_DAILY);
    host_weather_set_service_state(WEATHER_SERVICE_STATE_READY, 0U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("生效 0 条 · 共 2 条"));
    _step_weather_clock(1785888000);
    assert(_ui_has_text("生效 1 条 · 共 2 条"));
    assert(_ui_has_text("严重 · 预警中"));
    assert(_ui_has_text("中等 · 未生效"));
    _step_weather_clock(1785909600);
    assert(_ui_has_text("严重 · 已结束"));
    assert(!_ui_has_text("严重 · 预警中"));
    assert(_ui_has_text("中等 · 预警中"));
    _step_weather_clock(-1);
    assert(_ui_has_text("严重 · 状态未知"));
    assert(_ui_has_text("共 2 条气象预警，时间未校准"));
    _step_weather_clock(1785909590);
    assert(_ui_has_text("共 2 条气象预警"));
    assert(_ui_has_text("严重 · 预警中"));
    assert(_ui_has_text("中等 · 预警中"));
    assert(_ui_text_has_font("08-05 08:00 - 14:00",
                             &s_theme_fonts[APP_THEME_FONT_SMALL]));
    assert(_ui_text_has_font("暴雨红色预警",
                             &s_theme_fonts[APP_THEME_FONT_BODY]));
    const label_layout_query_t alert_title_layout =
        _ui_label_layout("暴雨红色预警",
                         &s_theme_fonts[APP_THEME_FONT_BODY]);
    assert(alert_title_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(alert_title_layout.grandparent_height == LV_SIZE_CONTENT);
    const label_input_query_t alert_title_input = _ui_label_input(
            "暴雨红色预警", &s_theme_fonts[APP_THEME_FONT_BODY]);
    assert(!alert_title_input.parent_clickable);
    assert(!alert_title_input.parent_scrollable);
    assert(alert_title_input.grandparent_clickable);
    assert(_ui_text_has_font(LV_SYMBOL_WARNING, LV_FONT_DEFAULT));
    const char *long_type = "风风风风风风风风风风风风";
    host_weather_set_alert_type_name(long_type);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _click_action("暴雨红色预警");
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "alert-detail"));
    assert(_ui_has_text("严重 · 预警中"));
    _step_weather_clock(1785909600);
    assert(_ui_has_text("严重 · 已结束"));
    assert(!_ui_has_text("严重 · 预警中"));
    _step_weather_clock(1785887999);
    assert(_ui_has_text("严重 · 未生效"));
    _step_weather_clock(1785909590);
    assert(_ui_has_text("严重 · 预警中"));
    assert(_ui_has_text(long_type));
    const label_layout_query_t type_layout =
        _ui_label_layout(long_type, &s_theme_fonts[APP_THEME_FONT_BODY]);
    assert(type_layout.long_mode == LV_LABEL_LONG_WRAP);
    assert(_ui_has_text("预计未来三小时有强降雨。"));
    assert(_ui_has_text("请减少外出。"));
    assert(_ui_text_has_font("预计未来三小时有强降雨。",
                             &s_theme_fonts[APP_THEME_FONT_BODY]));
    host_weather_set_alert_type_name("暴雨");
    _publish_weather_and_wait();
    assert(_ui_has_text("暴雨"));
    assert(!_ui_has_text(long_type));
    assert(_navigate_weather_alert_detail(
               UINT64_C(0x5678), WEATHER_ARGUMENT_ALERT_KEY) == ESP_OK);
    assert(_ui_has_text("中等 · 预警中"));
    _step_weather_clock(1785931200);
    assert(_ui_has_text("中等 · 已结束"));
    _step_weather_clock(0);
    assert(_ui_has_text("预计午后最高气温超过三十七度。"));
    assert(_ui_has_text("请减少户外活动。"));
    assert(_navigate_weather_alert_detail(
               UINT64_C(0x1234), WEATHER_ARGUMENT_ALERT_KEY + 1U) == ESP_OK);
    assert(_ui_has_text("该预警已失效或被撤销"));
    assert(!_ui_visible_text_count("请减少户外活动。"));
    assert(host_weather_publish(false) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("该预警已失效或被撤销"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "alerts"));
    assert(_ui_has_text("当前没有生效预警"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _click_back();
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_weather_publish(true) == ESP_OK);

    /* Home reaches the launcher via a physical HOME key (no host key stub);
     * drive the same RUN op the power manager submits. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(app_manager_is_page_present(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_MENU, "root"));
    /* Home must cancel both UI subscriptions as part of real ONPAUSE. */
    _assert_event_slot_headroom(0);

    static const struct
    {
        const char *action;
        const char *app_id;
        const char *visible_text;
    } product_apps[] =
    {
        {"时钟", APP_MANAGER_ID_CLOCK, "倒计时"},
        {"计算器", APP_MANAGER_ID_CALCULATOR, "="},
        {"录音", APP_MANAGER_ID_RECORDER, "录音服务不可用"},
        {"水平仪", APP_MANAGER_ID_LEVEL, "校准当前位置"},
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
        {"指南针", APP_MANAGER_ID_COMPASS, "开始校准"},
#endif
        {"飞鸟", APP_MANAGER_ID_FLYBIRDS, "最高 0"},
    };
    for (size_t index = 0U; index < sizeof(product_apps) /
            sizeof(product_apps[0]); ++index)
    {
        _click_action(product_apps[index].action);
        assert(_wait_for_active(product_apps[index].app_id));
        assert(_ui_has_text(product_apps[index].visible_text));
        assert(_navigate(APP_MANAGER_NAV_OP_EXIT, product_apps[index].app_id,
                         NULL) == ESP_OK);
        assert(_wait_for_active(APP_MANAGER_ID_MENU));
    }
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_DIAGNOSTICS,
                     NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_DIAGNOSTICS));
    assert(_ui_has_text("诊断页面仅供维护使用"));
    host_recorder_set_operation_pending(true);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("可用") && !_ui_has_text("占用中"));
    host_recorder_set_operation_pending(false);
    audio_service_lease_t playback;
    assert(audio_service_acquire(AUDIO_SERVICE_SESSION_PLAYBACK, &playback) == ESP_OK);
    assert(_wait_for_text_with_timers("占用中"));
    assert(audio_service_release(playback) == ESP_OK);
    assert(_wait_for_text_with_timers("可用"));
    host_audio_set_available(false);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("可用") && !_ui_has_text("占用中"));
    host_audio_set_available(true);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_DIAGNOSTICS,
                     NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    _click_action("系统设置");
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    assert(app_manager_is_page_present(APP_MANAGER_ID_SETTINGS, "root"));

    _start_first_frame_navigation(
        APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_SETTINGS, "display",
        "亮度", "读取中");
    assert(_wait_for_transitioning());
    assert(_transition_target_has_text("亮度"));
    assert(!_transition_target_has_text("读取中"));
    assert(_lv_resource_counts().timers == 1U);
    _assert_event_slot_headroom(0);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "display"));
    assert(_ui_has_text("自动熄屏"));
    assert(_wait_for_first_frame_completion());
    _assert_first_frame_probe(1U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(!app_manager_is_page_present(APP_MANAGER_ID_SETTINGS, "display"));

    _click_action("关于与维护");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "about"));
    assert(_ui_has_text("test-version"));
    const label_layout_query_t version_layout = _ui_label_layout(
            "test-version", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    const label_input_query_t version_input = _ui_label_input(
            "test-version", &s_theme_fonts[APP_THEME_FONT_SMALL]);
    assert(version_layout.parent_height == LV_SIZE_CONTENT);
    assert(!version_input.parent_clickable);
    assert(!version_input.parent_scrollable);
    assert(!version_input.grandparent_clickable);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(!app_manager_is_page_present(APP_MANAGER_ID_SETTINGS, "about"));

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETUP, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    assert(app_manager_is_page_present(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_MENU, "root"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_SETTINGS, "root"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_SETUP, "root"));
    assert(host_connectivity_manager_current_operation() == 0U);
    assert(_wait_for_text("手机配网"));
    assert(_ui_has_text("在设备上配网"));
    assert(!_ui_has_text(LV_SYMBOL_LEFT));
    assert(!_ui_has_text("忘记网络"));

    assert(device_link_service_set_enabled(false, 0U) == ESP_OK);
    const unsigned opens = host_device_link_service_open_count();
    const unsigned closes = host_device_link_service_close_count();
    device_link_service_status_t pending;
    assert(device_link_service_get_status(&pending) == ESP_OK);
    pending.enabled = true;
    pending.desired_enabled = true;
    pending.transitioning = true;
    ++pending.generation;
    assert(host_device_link_service_publish_status(&pending) == ESP_OK);
    _click_action("手机配网");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(_wait_for_text("正在开启蓝牙"));
    assert(host_device_link_service_open_count() == opens);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "root"));
    assert(device_link_service_set_enabled(true, 0U) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_device_link_service_open_count() == opens);
    assert(device_link_service_set_enabled(false, 0U) == ESP_OK);
    _click_action("手机配网");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(_wait_for_text("MT"));
    assert(_wait_for_text("在配套 App 中查找 MT"));
    assert(host_pm_display_hold_ms() == DEVICE_LINK_SERVICE_WINDOW_MS);
    assert(host_device_link_service_open_count() == opens + 1U);
    device_link_service_status_t pairing;
    assert(device_link_service_get_status(&pairing) == ESP_OK);
    assert(pairing.enabled && pairing.active);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "root"));
    assert(host_device_link_service_close_count() >= closes + 1U);
    assert(!device_link_service_is_active());

    _click_back();
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_back();
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    _click_back();
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void _test_home_resume_before_first_draw(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    /* Home reaches the launcher via a physical HOME key (no host key stub);
     * drive the same RUN op the power manager submits. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    _start_first_frame_navigation(
        APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, "root", "08:30", "--:--");
    assert(_wait_for_transitioning());
    assert(_transition_target_has_text("08:30"));
    assert(_transition_target_has_text("00"));
    assert(!_transition_target_has_text("--:--"));
    assert(_lv_resource_counts().timers == 1U);
    _assert_event_slot_headroom(app_manager_builtin_has_app(APP_MANAGER_ID_WEATHER) ? 3U : 2U);

    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_wait_for_first_frame_completion());
    _assert_first_frame_probe(1U);
    assert(_ui_has_text("08:30"));
    assert(_ui_has_text("00"));
    assert(_lv_resource_counts().timers == 1U);
    _assert_event_slot_headroom(app_manager_builtin_has_app(APP_MANAGER_ID_WEATHER) ? 3U : 2U);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(app_manager_get_running_apps() == 1U);
}

static void _test_latest_power_backpressure(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    atomic_store(&s_noop_count, 0U);
    app_manager_mailbox_host_timer_pause(true);

    power_service_snapshot_t snapshot =
    {
        .info =
        {
            .battery_voltage_mv = 3900,
            .battery_percent = 0,
            .is_charging = false,
            .is_vbus_connected = false,
        },
        .sampled_at_ms = 0,
        .valid = true,
    };
    for (unsigned index = 0; index < 1000U; ++index)
    {
        snapshot.info.battery_percent = (int8_t)(index % 100U);
        snapshot.sampled_at_ms = (int64_t)index;
        assert(event_bus_publish(
                   POWER_SERVICE_MSG,
                   POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE,
                   &snapshot, sizeof(snapshot),
                   EVENT_BUS_PUBLISH_FLAG_UI_LATEST) == ESP_OK);
    }

    const unsigned mailbox_available =
        CONFIG_APP_MANAGER_MAILBOX_CAPACITY - 1U;
    for (unsigned index = 0; index < mailbox_available; ++index)
    {
        assert(app_manager_ui_post(_noop_callback, NULL) == ESP_OK);
    }
    assert(app_manager_ui_post(_noop_callback, NULL) == ESP_ERR_NO_MEM);
    assert(atomic_load(&s_noop_count) == 0U);

    app_manager_mailbox_host_timer_step();
    app_manager_mailbox_host_timer_step();
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            atomic_load(&s_noop_count) != mailbox_available; ++attempt)
    {
        _sleep_one_ms();
    }
    assert(atomic_load(&s_noop_count) == mailbox_available);
    app_manager_mailbox_host_timer_pause(false);
    /* The fake service serves the stored snapshot; the coalesced UI_LATEST
     * delivery must reflect the final (99%) publish. */
    host_power_set_snapshot(&snapshot);
    assert(_wait_for_text_with_timers("99%"));
}

static esp_err_t _charging_init_on_ui(void *arg)
{
    (void)arg;
    return app_manager_charging_init(NULL);
}

static esp_err_t _charging_deinit_on_ui(void *arg)
{
    (void)arg;
    return app_manager_charging_deinit();
}

static esp_err_t _charging_suspend_on_ui(void *arg)
{
    (void)arg;
    app_manager_charging_screen_suspend();
    return ESP_OK;
}

static esp_err_t _charging_resume_on_ui(void *arg)
{
    (void)arg;
    app_manager_charging_screen_resume();
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _test_charging_overlay_lifecycle(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_charging_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    /* Idempotent: a second init is rejected. */
    assert(app_manager_ui_call(_charging_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_ERR_INVALID_STATE);

    /* The first valid snapshot after init is already a charging rising edge;
     * this is also the boot-already-charging case. */
    app_manager_charging_info_t charging =
    {
        .battery_voltage_mv = 4020,
        .battery_percent = 42,
        .is_charging = true,
        .is_vbus_connected = true,
        .valid = true,
    };

    /* A failed screen-resume must leave the session latched and retry on the
     * next charging snapshot instead of silently showing on a dark panel. */
    host_power_reset_screen();
    host_power_fail_screen_resume(1U);
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(!_ui_has_text("充电中"));
    assert(!host_screen_is_resumed());
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(_ui_has_text("充电中"));
    assert(host_screen_is_resumed());

    /* Fast unplug/replug while the surface is visible must not leave the old
     * percentage behind when the queued dismiss is superseded by the new
     * rising edge. */
    app_manager_mailbox_host_timer_pause(true);
    charging.battery_percent = 66;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.battery_percent = 77;
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    app_manager_mailbox_host_timer_pause(false);
    app_manager_mailbox_host_timer_step();
    assert(_wait_for_text_with_timers("77%"));
    assert(_ui_has_text("充电中"));

    /* The logical show intent survives while its UI post is queued; the
     * adapter snapshot uses this instead of the LVGL visible flag. First let
     * the queued dismiss hide the surface so the assertion cannot be
     * satisfied by a still-visible overlay. */
    app_manager_mailbox_host_timer_pause(true);
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    app_manager_mailbox_host_timer_pause(false);
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            app_manager_charging_is_visible(); ++attempt)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(!app_manager_charging_is_visible());

    app_manager_mailbox_host_timer_pause(true);
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(!app_manager_charging_is_visible());
    assert(app_manager_charging_should_restore());
    app_manager_mailbox_host_timer_pause(false);
    app_manager_mailbox_host_timer_step();
    assert(_wait_for_text_with_timers("77%"));
    assert(_ui_has_text("充电中"));

    /* A visible surface refreshes its percentage without being rebuilt. */
    charging.battery_percent = 55;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("55%"));

    /* An invalid sample is fail-static: the last valid surface stays visible. */
    charging.valid = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_ui_has_text("55%"));
    charging.valid = true;

    /* Unknown percentage is shown as unavailable, never as a false 0%. */
    charging.battery_percent = -1;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("--"));

    /* A touch press dismisses synchronously and resets the touched indev. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 224));
    (void)_touch(TOUCH_ACTION_RELEASE, 184, 224);
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            _ui_has_text("充电中"); ++attempt)
    {
        _sleep_one_ms();
    }
    assert(!_ui_has_text("充电中"));

    /* The session latch holds: a repeated charging snapshot does not re-show. */
    charging.battery_percent = 42;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(!_ui_has_text("充电中"));

    /* Unplugging resets the latch; the next rising edge shows again. */
    charging.is_charging = false;
    charging.is_vbus_connected = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = true;
    charging.is_vbus_connected = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(_ui_has_text("充电中"));

    /* A complete physical key sequence is consumed: DOWN dismisses, and the
     * trailing UP and CLICK must not reach the PM policy. */
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_DOWN));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_UP));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_CLICK));
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            _ui_has_text("充电中"); ++attempt)
    {
        _sleep_one_ms();
    }
    assert(!_ui_has_text("充电中"));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_HOME,
                                            APP_MANAGER_KEY_EVENT_DOWN));

    /* A sampling gap can end a press with UP alone. A new DOWN starts
     * a fresh sequence even when the previous CLICK never arrived. */
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("充电中"));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_HOME, APP_MANAGER_KEY_EVENT_DOWN));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_DOWN));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_UP));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_POWER, APP_MANAGER_KEY_EVENT_CLICK));

    /* A long press owns DOWN/LONG_PRESS/UP and must release its key latch so
     * the next HOME sequence is not swallowed. */
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_DOWN));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_LONG_PRESS));
    assert(app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                           APP_MANAGER_KEY_EVENT_UP));
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            _ui_has_text("充电中"); ++attempt)
    {
        _sleep_one_ms();
    }
    assert(!_ui_has_text("充电中"));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_HOME,
                                            APP_MANAGER_KEY_EVENT_DOWN));

    /* A queued show must be cancelled if charging ends before the UI worker
     * drains the mailbox. */
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    app_manager_mailbox_host_timer_pause(true);
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    app_manager_mailbox_host_timer_pause(false);
    app_manager_mailbox_host_timer_step();
    assert(!_ui_has_text("充电中"));

    /* Screen suspend hides a visible surface without clearing the session
     * latch, and the first wake key is not swallowed. */
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(app_manager_ui_call(_charging_suspend_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("充电中"));
    assert(!app_manager_charging_handle_key(APP_MANAGER_KEY_POWER,
                                            APP_MANAGER_KEY_EVENT_DOWN));

    /* An aborted sleep restores the session that was visible before suspend. */
    assert(app_manager_ui_call(_charging_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(_ui_has_text("充电中"));
    assert(app_manager_ui_call(_charging_suspend_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("充电中"));

    /* A failed falling-edge dismiss keeps its generation latch; the next
     * charging snapshot retries after the mailbox drains. */
    assert(app_manager_ui_call(_charging_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(_ui_has_text("充电中"));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    atomic_store(&s_noop_count, 0U);
    app_manager_mailbox_host_timer_pause(true);
    unsigned posted = 0U;
    bool posted_full = false;
    for (unsigned attempt = 0U;
            attempt < CONFIG_APP_MANAGER_MAILBOX_CAPACITY * 2U; ++attempt)
    {
        const esp_err_t post = app_manager_ui_post(_noop_callback, NULL);
        if (post == ESP_ERR_NO_MEM)
        {
            posted_full = true;
            break;
        }
        assert(post == ESP_OK);
        ++posted;
    }
    assert(posted_full);
    assert(posted > 0U);
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_ERR_NO_MEM);
    assert(app_manager_charging_is_visible());
    assert(!app_manager_charging_should_restore());

    app_manager_mailbox_host_timer_pause(false);
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            atomic_load(&s_noop_count) != posted; ++attempt)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(atomic_load(&s_noop_count) == posted);
    assert(app_manager_charging_update(&charging) == ESP_OK);
    app_manager_mailbox_host_timer_step();
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            _ui_has_text("充电中"); ++attempt)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(!_ui_has_text("充电中"));

    /* A falling edge with no visible surface queues nothing: the generation
     * bump already cancels queued work, so a paused UI worker cannot
     * accumulate one dismiss retry per power snapshot until the mailbox fills
     * (screen-off unplug or charge termination). */
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(app_manager_ui_call(_charging_suspend_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("充电中"));
    app_manager_mailbox_host_timer_pause(true);
    charging.is_charging = false;
    for (unsigned step = 0U; step < 6U; ++step)
    {
        assert(app_manager_charging_update(&charging) == ESP_OK);
    }
    atomic_store(&s_noop_count, 0U);
    posted = 0U;
    while (app_manager_ui_post(_noop_callback, NULL) == ESP_OK)
    {
        ++posted;
    }
    assert(posted == CONFIG_APP_MANAGER_MAILBOX_CAPACITY);
    assert(!app_manager_charging_should_restore());
    app_manager_mailbox_host_timer_pause(false);
    for (unsigned step = 0; step < WAIT_ATTEMPTS &&
            atomic_load(&s_noop_count) != posted; ++step)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(atomic_load(&s_noop_count) == posted);
    assert(!_ui_has_text("充电中"));

    /* A dismiss that already entered the mailbox is not re-posted by every
     * later not-charging snapshot. */
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    app_manager_mailbox_host_timer_pause(true);
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    for (unsigned step = 0U; step < 4U; ++step)
    {
        assert(app_manager_charging_update(&charging) == ESP_OK);
    }
    atomic_store(&s_noop_count, 0U);
    posted = 0U;
    while (app_manager_ui_post(_noop_callback, NULL) == ESP_OK)
    {
        ++posted;
    }
    assert(posted == CONFIG_APP_MANAGER_MAILBOX_CAPACITY - 1U);
    app_manager_mailbox_host_timer_pause(false);
    for (unsigned step = 0; step < WAIT_ATTEMPTS &&
            atomic_load(&s_noop_count) != posted; ++step)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(atomic_load(&s_noop_count) == posted);
    for (unsigned step = 0; step < WAIT_ATTEMPTS &&
            _ui_has_text("充电中"); ++step)
    {
        app_manager_mailbox_host_timer_step();
        _sleep_one_ms();
    }
    assert(!_ui_has_text("充电中"));

    /* Deinit tears down a visible surface on the UI worker. */
    assert(app_manager_charging_update(&charging) == ESP_OK);
    /* The session was already shown, so explicitly unplug/replug to get a new
     * visible session before deinit. */
    charging.is_charging = false;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    charging.is_charging = true;
    assert(app_manager_charging_update(&charging) == ESP_OK);
    assert(_wait_for_text_with_timers("42%"));
    assert(app_manager_ui_call(_charging_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("充电中"));
    /* Deinit is idempotent. */
    assert(app_manager_ui_call(_charging_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
}

static esp_err_t _publish_status_and_exit_setup_on_ui(void *arg)
{
    const connectivity_manager_status_snapshot_t *snapshot = arg;
    esp_err_t result = event_bus_publish(
                           CONNECTIVITY_MANAGER_MSG,
                           CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
                           snapshot, sizeof(*snapshot),
                           EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
    if (result != ESP_OK)
    {
        return result;
    }
    const app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_EXIT,
        .app_id = APP_MANAGER_ID_SETUP,
    };
    return app_manager_navigate_async(&request, NULL, NULL);
}

static esp_err_t _finish_setup_on_ui(void *arg)
{
    (void)arg;
    assert(host_lv_click_action("完成并返回设置"));
    assert(host_lv_has_text("Wi-Fi 已连接"));
    assert(host_lv_has_text("WiFi 999"));
    assert(host_lv_has_text("完成并返回设置"));
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _test_latest_wifi_backpressure_and_reopen(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    connectivity_manager_status_snapshot_t status =
    {
        .state = CONNECTIVITY_MANAGER_STATE_IP_READY,
        .failure = CONNECTIVITY_MANAGER_FAILURE_NONE,
        .last_error = ESP_OK,
        .ipv4_address = UINT32_C(0x0100000a),
        .available = true,
        .radio_available = true,
        .saved_profile = true,
        .profile_persisted = true,
        .wifi_enabled = true,
    };
    memcpy(status.ssid, "Selected WiFi", sizeof("Selected WiFi"));
    memcpy(status.connected_ssid, "Saved WiFi", sizeof("Saved WiFi"));
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETUP, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    assert(_wait_for_text("尚未连接所选网络"));
    assert(!_ui_has_text("完成并返回设置"));
    status.profile_persisted = false;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_STORAGE;
    status.last_error = ESP_ERR_NO_MEM;
    status.profile_count = CONNECTIVITY_MANAGER_MAX_PROFILES;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接但未保存，列表已满\n请在设置中删除旧网络"));
    assert(!_ui_has_text("尚未连接所选网络"));
    assert(!_ui_has_text("完成并返回设置"));
    status.profile_persisted = true;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_NONE;
    status.last_error = ESP_OK;
    memcpy(status.ssid, "Saved WiFi", sizeof("Saved WiFi"));
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("Wi-Fi 已连接"));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_text_has_font(
               "Wi-Fi 已连接", &s_theme_fonts[APP_THEME_FONT_HEAD]));
    assert(_ui_text_has_font(
               "Saved WiFi", &s_theme_fonts[APP_THEME_FONT_BODY]));
    assert(_ui_has_text("完成并返回设置"));

    status.profile_persisted = false;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接，但未保存此网络"));
    assert(!_ui_has_text("完成并返回设置"));
    status.profile_persisted = true;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_STORAGE;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接，但设置未保存"));
    status.failure = CONNECTIVITY_MANAGER_FAILURE_NONE;
    status.ipv4_address = 0U;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("手机配网"));
    status.ipv4_address = UINT32_C(0x0100000a);
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("Wi-Fi 已连接"));

    atomic_store(&s_noop_count, 0U);
    app_manager_mailbox_host_timer_pause(true);
    for (unsigned index = 0; index < 1000U; ++index)
    {
        (void)snprintf(status.connected_ssid, sizeof(status.connected_ssid),
                       "WiFi %03u", index);
        memcpy(status.ssid, status.connected_ssid, sizeof(status.ssid));
        assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    }

    const unsigned mailbox_available =
        CONFIG_APP_MANAGER_MAILBOX_CAPACITY - 1U;
    for (unsigned index = 0; index < mailbox_available; ++index)
    {
        assert(app_manager_ui_post(_noop_callback, NULL) == ESP_OK);
    }
    assert(app_manager_ui_post(_noop_callback, NULL) == ESP_ERR_NO_MEM);
    assert(atomic_load(&s_noop_count) == 0U);
    app_manager_mailbox_host_timer_step();
    app_manager_mailbox_host_timer_step();
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS &&
            atomic_load(&s_noop_count) != mailbox_available; ++attempt)
    {
        _sleep_one_ms();
    }
    assert(atomic_load(&s_noop_count) == mailbox_available);
    app_manager_mailbox_host_timer_pause(false);
    assert(_ui_has_text("WiFi 999"));

    assert(!_ui_has_text("关闭 Wi-Fi"));
    assert(!_ui_has_text("忘记网络"));
    const connectivity_manager_operation_id_t old_operation = 99U;
    connectivity_manager_status_snapshot_t queued =
    {
        .generation = UINT64_C(100000),
        .operation_id = old_operation,
        .state = CONNECTIVITY_MANAGER_STATE_IDLE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_NONE,
        .last_error = ESP_OK,
        .available = true,
        .radio_available = true,
        .wifi_enabled = true,
    };
    assert(app_manager_ui_call(_publish_status_and_exit_setup_on_ui, &queued,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _assert_event_slot_headroom(3);

    assert(onboarding_service_complete() == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    _click_action("连接向导");
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    assert(host_connectivity_manager_current_operation() == 0U);
    connectivity_manager_status_snapshot_t stale =
    {
        .generation = UINT64_C(200000),
        .operation_id = old_operation,
        .state = CONNECTIVITY_MANAGER_STATE_IDLE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_NONE,
        .last_error = ESP_OK,
        .available = true,
        .radio_available = true,
        .wifi_enabled = true,
        .operation_complete = true,
    };
    assert(event_bus_publish(
               CONNECTIVITY_MANAGER_MSG,
               CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &stale, sizeof(stale), 0U) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("操作已取消"));
    assert(_ui_has_text("WiFi 999"));
    assert(!_ui_has_text("扫描网络"));
    assert(app_manager_ui_call(_finish_setup_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(onboarding_service_reset() == ESP_OK);
    _assert_event_slot_headroom(3);
}

static void MT_TEST_MAYBE_UNUSED _test_optional_services_unavailable(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    host_optional_services_set_available(false);
    const connectivity_manager_status_snapshot_t offline =
    {
        .state = CONNECTIVITY_MANAGER_STATE_OFFLINE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_RADIO_UNAVAILABLE,
        .last_error = ESP_ERR_NOT_SUPPORTED,
        .available = false,
    };
    assert(host_connectivity_manager_publish_status(&offline) == ESP_OK);
    assert(_wait_for_text_with_timers("时间不可用"));

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("设备状态");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));
    _complete_animations();
    assert(_wait_for_text_with_timers("未挂载"));
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    _complete_animations();
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    /* Home reaches the launcher via a physical HOME key (no host key stub);
     * drive the same RUN op the power manager submits. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    static const struct
    {
        const char *action;
        const char *app_id;
        const char *unavailable_text;
    } product_apps[] =
    {
        {"时钟", APP_MANAGER_ID_CLOCK, "--:--"},
        {"录音", APP_MANAGER_ID_RECORDER, "录音服务不可用"},
        {"水平仪", APP_MANAGER_ID_LEVEL, "传感器不可用"},
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
        {"指南针", APP_MANAGER_ID_COMPASS, "磁力计不可用"},
#endif
    };
    for (size_t index = 0U; index < sizeof(product_apps) /
            sizeof(product_apps[0]); ++index)
    {
        _click_action(product_apps[index].action);
        assert(_wait_for_active(product_apps[index].app_id));
        assert(_ui_has_text(product_apps[index].unavailable_text));
        assert(_navigate(APP_MANAGER_NAV_OP_EXIT, product_apps[index].app_id,
                         NULL) == ESP_OK);
        assert(_wait_for_active(APP_MANAGER_ID_MENU));
    }

    /* Setup is hidden from the launcher and entered from settings. */
    _click_action("系统设置");
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("连接向导");
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    assert(_wait_for_text("Wi-Fi 服务不可用，请重启设备"));
    assert(!_ui_has_text("重试"));
    assert(!_ui_has_text("手机配网"));
    assert(!_ui_has_text(LV_SYMBOL_LEFT));
    _complete_animations();
    connectivity_manager_status_snapshot_t radio_fault = offline;
    radio_fault.available = true;
    assert(host_connectivity_manager_publish_status(&radio_fault) == ESP_OK);
    assert(_wait_for_text("Wi-Fi 启动失败，请重新扫描"));
    _click_action("重新扫描");
    assert(_wait_for_text("正在扫描附近网络…"));
    assert(host_connectivity_manager_current_operation() != 0U);
    _complete_animations();
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(host_connectivity_manager_current_operation() == 0U);
    _complete_animations();
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    host_optional_services_set_available(true);
    const connectivity_manager_status_snapshot_t idle =
    {
        .state = CONNECTIVITY_MANAGER_STATE_IDLE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_NONE,
        .last_error = ESP_OK,
        .available = true,
        .radio_available = true,
        .wifi_enabled = true,
    };
    assert(host_connectivity_manager_publish_status(&idle) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_wait_for_text("08:30"));
    assert(_ui_has_text("00"));
    _assert_event_slot_headroom(3);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(app_manager_get_running_apps() == 1U);

    const connectivity_manager_status_snapshot_t uninitialized =
    {
        .state = CONNECTIVITY_MANAGER_STATE_OFFLINE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_INTERNAL,
        .last_error = ESP_ERR_INVALID_STATE,
        .available = false,
    };
    assert(host_connectivity_manager_cache_status(&uninitialized) == ESP_OK);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    assert(_wait_for_text_with_timers("不可用"));
    assert(host_connectivity_manager_publish_status(&idle) == ESP_OK);
    assert(_wait_for_text_with_timers("未连接"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void MT_TEST_MAYBE_UNUSED _assert_real_page_start_contract(void)
{
    static const struct
    {
        const char *app_id;
        const char *page_id;
    } expected_pages[] =
    {
        {APP_MANAGER_ID_HOME, "root"},
        {APP_MANAGER_ID_WEATHER, "root"},
        {APP_MANAGER_ID_WEATHER, "forecast"},
        {APP_MANAGER_ID_WEATHER, "alerts"},
        {APP_MANAGER_ID_WEATHER, "alert-detail"},
        {APP_MANAGER_ID_MENU, "root"},
        {APP_MANAGER_ID_CLOCK, "root"},
        {APP_MANAGER_ID_RECORDER, "root"},
        {APP_MANAGER_ID_LEVEL, "root"},
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
        {APP_MANAGER_ID_COMPASS, "root"},
#endif
        {APP_MANAGER_ID_CALCULATOR, "root"},
        {APP_MANAGER_ID_FLYBIRDS, "root"},
        {APP_MANAGER_ID_DIAGNOSTICS, "root"},
        {APP_MANAGER_ID_SETTINGS, "root"},
        {APP_MANAGER_ID_SETTINGS, "display"},
        {APP_MANAGER_ID_SETTINGS, "about"},
        {APP_MANAGER_ID_SETUP, "root"},
        {APP_MANAGER_ID_MUSIC, "player"},
        {APP_MANAGER_ID_MUSIC, "sidebar"},
        {APP_MANAGER_ID_MUSIC, "playlist"},
        {APP_MANAGER_ID_MUSIC, "queue"},
        {APP_MANAGER_ID_MUSIC, "lyrics"},
        {APP_MANAGER_ID_MUSIC, "login"},
    };

    for (size_t page = 0;
            page < sizeof(expected_pages) / sizeof(expected_pages[0]); ++page)
    {
        size_t starts_before = 0;
        size_t starts = 0;
        size_t objects_before = 0;
        size_t timers_before = 0;
        bool awaiting_after = false;
        for (size_t index = 0; index < s_lifecycle_observation_count; ++index)
        {
            const lifecycle_observation_t *observation =
                &s_lifecycle_observations[index];
            if (strcmp(observation->app_id,
                       expected_pages[page].app_id) == 0 &&
                    strcmp(observation->page_id,
                           expected_pages[page].page_id) == 0 &&
                    observation->message == APP_MANAGER_MSG_ONSTART)
            {
                if (observation->phase ==
                        APP_MANAGER_LIFECYCLE_OBSERVER_BEFORE)
                {
                    assert(!awaiting_after);
                    objects_before = observation->live_objects;
                    timers_before = observation->live_timers;
                    awaiting_after = true;
                    ++starts_before;
                }
                else
                {
                    assert(awaiting_after);
                    assert(observation->live_objects == objects_before);
                    assert(observation->live_timers == timers_before);
                    awaiting_after = false;
                    ++starts;
                }
            }
        }
        assert(!awaiting_after);
        assert(starts > 0);
        assert(starts == starts_before);
    }
}

static void _exercise_real_page_screen_lifecycle(
    const char *app_id, const char *page_id, const char *visible_text,
    size_t active_timers, size_t active_workers,
    size_t active_subscriptions, size_t active_weather_snapshots)
{
    assert(app_manager_is_actived(app_id));
    assert(app_page_is_actived(app_id, page_id));
    lv_resource_counts_t resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.timers == active_timers);
    assert(_wait_for_dynamic_task_count(active_workers));
    _assert_event_slot_headroom(active_subscriptions);
    assert(host_weather_snapshot_lease_count() == active_weather_snapshots);
    unsigned leases_before_mount = 0U;
    if (!_lifecycle_last_weather_leases(
                app_id, page_id, APP_MANAGER_MSG_ONSTART,
                APP_MANAGER_LIFECYCLE_OBSERVER_AFTER, &leases_before_mount))
    {
        leases_before_mount = host_weather_snapshot_lease_count() -
                              active_weather_snapshots;
    }
    unsigned leases_after_mount = 0U;
    assert(_lifecycle_last_weather_leases(
               app_id, page_id, APP_MANAGER_MSG_ONMOUNT,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER, &leases_after_mount));
    assert(leases_after_mount == leases_before_mount);
    unsigned mount_lease_minimum = 0U;
    unsigned mount_lease_maximum = 0U;
    assert(_lifecycle_weather_leases_transient(
               app_id, page_id, APP_MANAGER_MSG_ONMOUNT,
               &mount_lease_minimum, &mount_lease_maximum));
    assert(mount_lease_minimum == leases_before_mount);
    assert(mount_lease_maximum == leases_before_mount);
    unsigned mount_acquires_before = 0U;
    unsigned mount_acquires_after = 0U;
    assert(_lifecycle_mount_weather_acquisitions(
               app_id, page_id, &mount_acquires_before,
               &mount_acquires_after));
    assert(mount_acquires_after == mount_acquires_before);

    const size_t starts_before = _lifecycle_observed(
                                     app_id, page_id,
                                     APP_MANAGER_MSG_ONSTART,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t resumes_before = _lifecycle_observed(
                                      app_id, page_id,
                                      APP_MANAGER_MSG_ONRESUME,
                                      APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t pauses_before = _lifecycle_observed(
                                     app_id, page_id,
                                     APP_MANAGER_MSG_ONPAUSE,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    resources = _lv_resource_counts();
    assert(resources.objects == 0);
    assert(resources.screens == 1U);
    assert(resources.timers == 0U);
    assert(_wait_for_dynamic_task_count(0U));
    _assert_event_slot_headroom(0);
    assert(host_weather_snapshot_lease_count() == 0U);
    unsigned leases_after_pause = 1U;
    assert(_lifecycle_last_weather_leases(
               app_id, page_id, APP_MANAGER_MSG_ONPAUSE,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER, &leases_after_pause));
    assert(leases_after_pause == 0U);
    assert(!app_manager_is_actived(app_id));
    assert(!app_page_is_actived(app_id, page_id));
    assert(app_manager_get_active_app_id() == NULL);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_is_actived(app_id));
    assert(app_page_is_actived(app_id, page_id));
    assert(app_manager_is_page_present(app_id, page_id));
    resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.screens == 2U);
    assert(resources.timers == active_timers);
    assert(_wait_for_dynamic_task_count(active_workers));
    _assert_event_slot_headroom(active_subscriptions);
    assert(host_weather_snapshot_lease_count() == active_weather_snapshots);
    assert(_ui_has_text(visible_text));

    assert(_lifecycle_observed(
               app_id, page_id, APP_MANAGER_MSG_ONSTART,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == starts_before);
    assert(_lifecycle_observed(
               app_id, page_id, APP_MANAGER_MSG_ONRESUME,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == resumes_before + 1U);
    assert(_lifecycle_observed(
               app_id, page_id, APP_MANAGER_MSG_ONPAUSE,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == pauses_before + 1U);
}

static void _test_weather_refresh_without_snapshots(void)
{
    const snapshot_transition_counts_t before = _snapshot_transition_counts();
    host_weather_set_current_freshness(true, false);
    _publish_weather_and_wait();
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _publish_weather_and_wait();
    _click_action(LV_SYMBOL_REFRESH);
    _publish_weather_and_wait();
    host_weather_set_current_freshness(false, false);
    _publish_weather_and_wait();
    const snapshot_transition_counts_t after = _snapshot_transition_counts();
    assert(after.allocation_calls == before.allocation_calls);
    assert(after.live_allocations == before.live_allocations);
    assert(after.captures == before.captures);
}

static esp_err_t _fail_weather_allocation_on_ui(void *arg)
{
    host_lv_snapshot_fail_next_allocations(*(const unsigned *)arg);
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _test_weather_page_screen_lifecycles(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(host_weather_snapshot_lease_count() == 0U);
    const size_t baseline = _snapshot_transition_counts().live_allocations;
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) ==
           ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    const size_t captures = _snapshot_transition_counts().captures;
    assert(_snapshot_transition_counts().live_allocations == baseline + 1U);
    assert(host_weather_publish(true) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_snapshot_transition_counts().captures == captures);
    _test_weather_refresh_without_snapshots();
    _test_real_page_pull_resume(APP_MANAGER_ID_WEATHER, "root", 1U);
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_WEATHER, "root", "Shenzhen", 1U, 0U, 1U, 1U);

    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE,
                     APP_MANAGER_ID_WEATHER, WEATHER_PAGE_FORECAST) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER,
                                 WEATHER_PAGE_FORECAST));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_WEATHER, WEATHER_PAGE_FORECAST,
        "逐小时", 1U, 0U, 1U, 1U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));

    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE,
                     APP_MANAGER_ID_WEATHER, WEATHER_PAGE_ALERTS) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER,
                                 WEATHER_PAGE_ALERTS));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_WEATHER, WEATHER_PAGE_ALERTS,
        "气象预警", 1U, 0U, 1U, 1U);

    assert(_navigate_weather_alert_detail(
               UINT64_C(0x1234), WEATHER_ARGUMENT_ALERT_KEY) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER,
                                 WEATHER_PAGE_DETAIL));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_WEATHER, WEATHER_PAGE_DETAIL,
        "预计未来三小时有强降雨。", 1U, 0U, 1U, 1U);

    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER,
                                 WEATHER_PAGE_ALERTS));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
    _click_back();
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_weather_snapshot_lease_count() == 0U);
    assert(_snapshot_transition_counts().live_allocations == baseline);

    /* Fall back to the compact texture, then to a solid background. */
    for (unsigned failures = 1U; failures <= 2U; ++failures)
    {
        assert(app_manager_ui_call(_fail_weather_allocation_on_ui, &failures, UI_TIMEOUT_MS) == ESP_OK);
        assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) == ESP_OK);
        assert(_wait_for_page_active(APP_MANAGER_ID_WEATHER, "root"));
        const size_t textures = failures == 1U ? 1U : 0U;
        assert(_snapshot_transition_counts().live_allocations == baseline + textures);
        assert(_ui_has_text("31°"));
        _test_weather_refresh_without_snapshots();
        _click_back();
        assert(_wait_for_active(APP_MANAGER_ID_HOME));
        assert(host_weather_snapshot_lease_count() == 0U);
        assert(_snapshot_transition_counts().live_allocations == baseline);
    }
}

static void MT_TEST_MAYBE_UNUSED _test_clock_redesign_interactions(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_CLOCK, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_CLOCK));
    _complete_animations();
    assert(_ui_has_text("倒计时"));

    _click_action("倒计时");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "countdown"));
    _complete_animations();

    const size_t animations_before = _snapshot_transition_counts().animation_starts;
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text("进行中"));
    assert(!_ui_has_text("5 分"));
    assert(_snapshot_transition_counts().animation_starts > animations_before);
    assert(timer_service_countdown_pause() == ESP_OK);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text("已暂停"));
    _tap_action(LV_SYMBOL_LIST);
    assert(!_ui_has_text("自定义"));
    _tap_action("重置倒计时");
    assert(_wait_for_text("准备"));
    _tap_action(LV_SYMBOL_EDIT);
    assert(_ui_has_text("自定义"));
    _tap_action("10 分");
    assert(_ui_has_text("已选 10 分钟"));

    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "root"));
    _complete_animations();
    const time_service_quality_t previous_quality = time_service_get_quality();
    host_time_set_quality(TIME_SERVICE_QUALITY_PHONE);
    assert(_wait_for_text_with_timers("手机校时"));
    host_time_set_quality(previous_quality);
    _click_action("秒表");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "stopwatch"));
    _complete_animations();
    _tap_action(LV_SYMBOL_PLAY);
    assert(_wait_for_text("正在计时"));
    assert(_ui_has_text("轻触旗帜记录分段"));
    _tap_action(LV_SYMBOL_PLUS);
    assert(!_ui_has_text("还没有分段"));
    timer_service_snapshot_t laps;
    assert(timer_service_get_snapshot(&laps) == ESP_OK);
    assert(laps.stopwatch_lap_count == 1U);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "stopwatch"));
    _complete_animations();
    assert(_ui_has_text("正在计时") && !_ui_has_text("还没有分段"));
    _tap_action(LV_SYMBOL_PLUS);
    assert(timer_service_get_snapshot(&laps) == ESP_OK);
    assert(laps.stopwatch_lap_count == 2U);
    assert(!_ui_has_text("秒表选项"));
    _tap_action(LV_SYMBOL_PAUSE);
    assert(_wait_for_text("已暂停"));
    assert(_try_tap_action(LV_SYMBOL_PLUS) == ESP_ERR_NOT_FOUND);
    _tap_action(LV_SYMBOL_LIST);
    assert(!_ui_has_text("记录分段"));
    _tap_action("重置秒表");
    assert(_wait_for_text("还没有分段"));
    assert(timer_service_get_snapshot(&laps) == ESP_OK);
    assert(laps.stopwatch_lap_count == 0U);

    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "root"));
    _complete_animations();
    _click_action("专注");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "focus"));
    _complete_animations();
    assert(_ui_has_text("25 分专注 · 5 分休息"));
    _tap_action(LV_SYMBOL_EDIT);
    _tap_action("45 分 / 10 分");
    assert(_ui_has_text("45 分专注 · 10 分休息"));
    _tap_action(LV_SYMBOL_PLAY);
    assert(_wait_for_text("专注中"));
    _tap_action(LV_SYMBOL_LIST);
    assert(!_ui_has_text("25 分 / 5 分"));
    _tap_action(LV_SYMBOL_CLOSE);
    _tap_action(LV_SYMBOL_PAUSE);
    assert(_wait_for_text("已暂停"));
    _tap_action(LV_SYMBOL_LIST);
    _tap_action("重置专注");
    assert(_wait_for_text("准备"));

    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "root"));
    _complete_animations();

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_CLOCK, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void MT_TEST_MAYBE_UNUSED _test_other_real_app_screen_lifecycles(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_manager_get_running_apps() == 1U);

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_MENU, "root", "系统设置", 0U, 0U, 0U, 0U);

    static const struct
    {
        const char *action;
        const char *app_id;
        const char *visible_text;
        size_t timers;
    } product_apps[] =
    {
        {"时钟", APP_MANAGER_ID_CLOCK, "倒计时", 1U},
        /* The calculator is a static page: it owns no timer or subscription. */
        {"计算器", APP_MANAGER_ID_CALCULATOR, "=", 0U},
        {"录音", APP_MANAGER_ID_RECORDER, "播放库", 1U},
        {"水平仪", APP_MANAGER_ID_LEVEL, "校准当前位置", 1U},
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
        {"指南针", APP_MANAGER_ID_COMPASS, "开始校准", 1U},
#endif
    };
    for (size_t index = 0U; index < sizeof(product_apps) /
            sizeof(product_apps[0]); ++index)
    {
        _click_action(product_apps[index].action);
        assert(_wait_for_active(product_apps[index].app_id));
        _exercise_real_page_screen_lifecycle(
            product_apps[index].app_id, "root",
            product_apps[index].visible_text, product_apps[index].timers,
            0U, 0U, 0U);
        assert(_navigate(APP_MANAGER_NAV_OP_EXIT, product_apps[index].app_id,
                         NULL) == ESP_OK);
        assert(_wait_for_active(APP_MANAGER_ID_MENU));
    }

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "root", "系统设置", 1U, 0U, 0U, 0U);

    _click_action("Wi-Fi");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "wifi"));
    _test_real_page_pull_resume(APP_MANAGER_ID_SETTINGS, "wifi", 1U);
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "wifi", "Wi-Fi 开关", 1U, 0U, 1U, 0U);
    connectivity_manager_operation_id_t scan_operation =
        host_connectivity_manager_current_operation();
    if (scan_operation != 0U)
    {
        const connectivity_manager_scan_snapshot_t finished_scan =
        {
            .operation_id = scan_operation,
            .last_error = ESP_OK,
            .running = false,
        };
        assert(host_connectivity_manager_publish_scan(&finished_scan) == ESP_OK);
        scan_operation = host_connectivity_manager_current_operation();
    }
    assert(scan_operation == 0U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));

    _click_action("显示与电源");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "display"));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "display", "亮度", 1U, 0U, 0U, 0U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));

    _click_action("设备状态");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "device", "供电来源", 1U, 0U, 0U, 0U);

    network_service_set_phone(true, false);
    assert(_wait_for_text_with_timers("手机共享"));
    network_service_set_wifi(1U);
    assert(_wait_for_text_with_timers("Wi-Fi"));
    network_service_reset();
    assert(_wait_for_text_with_timers("离线"));
    const time_service_quality_t stored_quality = time_service_get_quality();
    host_time_set_quality(TIME_SERVICE_QUALITY_PHONE);
    _click_action("时间设置");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "time"));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "time", "手机校时", 1U, 0U, 0U, 0U);
    host_time_set_quality(stored_quality);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));

    _click_action("存储管理");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "storage"));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "storage", MT_PRODUCT_INTERNAL_STORAGE ? "内置存储" : "存储管理", 1U, 0U, 0U, 0U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));

    assert(host_factory_reset_service_request_count() == 0U);
    _click_action("设备状态");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));
    _complete_animations();
    _click_action("存储管理");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "storage"));
    _complete_animations();
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "device"));
    _complete_animations();
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    _complete_animations();
    _click_action("关于与维护");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "about"));
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "about",
        "test-version", 0U, 0U, 0U, 0U);
    _click_action("恢复出厂设置");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "factory-reset"));
    assert(host_factory_reset_service_request_count() == 0U);
    _exercise_real_page_screen_lifecycle(
        APP_MANAGER_ID_SETTINGS, "factory-reset",
        "确认恢复出厂设置", 0U, 0U, 0U, 0U);
    _click_action("确认恢复出厂设置");
    assert(host_factory_reset_service_request_count() == 0U);
    _click_action("恢复出厂设置");
    assert(host_factory_reset_service_request_count() == 1U);
    assert(_wait_for_text_with_timers("已保存，下次启动时生效"));
    assert(app_manager_ui_call(
               _click_action_on_ui, (void *)"确认恢复出厂设置",
               UI_TIMEOUT_MS) == ESP_ERR_NOT_FOUND);
    assert(host_factory_reset_service_request_count() == 1U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "about"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_get_running_apps() == 1U);
    assert(app_manager_is_page_present(APP_MANAGER_ID_HOME, "root"));
    assert(_ui_has_text("08:30"));
    assert(_ui_has_text("00"));
    _assert_event_slot_headroom(3);
}

static void _assert_music_no_leases(void)
{
    for (int resource = 0; resource < HOST_MUSIC_RESOURCE_COUNT; ++resource)
    {
        assert(host_music_active_lease_count(resource) == 0U);
    }
}

static bool _wait_for_music_lease(int resource, unsigned expected)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (host_music_active_lease_count(resource) == expected)
        {
            return true;
        }
        assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                                   UI_TIMEOUT_MS) == ESP_OK);
        _sleep_one_ms();
    }
    return false;
}

/**
 * Exercise the screen lifecycle of one Music page.
 *
 * Music pages own one foreground timer and one subscription.  A page that
 * retains an immutable service snapshot across navigation declares it through
 * retained_resource; pages with a cover expect one image lease.  Screen pause
 * unmounts the page and must drop every lease, while screen resume remounts
 * and re-establishes the foreground resources.
 */
static void _exercise_music_page_screen_lifecycle(
    const char *page_id, const char *visible_text,
    int retained_resource, bool expects_image)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_MUSIC));
    assert(app_page_is_actived(APP_MANAGER_ID_MUSIC, page_id));
    assert(_wait_for_text_with_timers(visible_text));
    if (retained_resource >= 0)
    {
        assert(_wait_for_music_lease(retained_resource, 1U));
    }
    if (expects_image)
    {
        assert(_wait_for_music_lease(HOST_MUSIC_RESOURCE_IMAGE, 1U));
    }
    lv_resource_counts_t resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.timers == 1U);
    assert(_wait_for_dynamic_task_count(0U));
    _assert_event_slot_headroom(1U);

    const size_t starts_before = _lifecycle_observed(
                                     APP_MANAGER_ID_MUSIC, page_id,
                                     APP_MANAGER_MSG_ONSTART,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t resumes_before = _lifecycle_observed(
                                      APP_MANAGER_ID_MUSIC, page_id,
                                      APP_MANAGER_MSG_ONRESUME,
                                      APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t pauses_before = _lifecycle_observed(
                                     APP_MANAGER_ID_MUSIC, page_id,
                                     APP_MANAGER_MSG_ONPAUSE,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    resources = _lv_resource_counts();
    assert(resources.objects == 0);
    assert(resources.screens == 1U);
    assert(resources.timers == 0U);
    assert(_wait_for_dynamic_task_count(0U));
    _assert_event_slot_headroom(0U);
    _assert_music_no_leases();
    assert(!app_manager_is_actived(APP_MANAGER_ID_MUSIC));
    assert(!app_page_is_actived(APP_MANAGER_ID_MUSIC, page_id));
    assert(app_manager_get_active_app_id() == NULL);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_is_actived(APP_MANAGER_ID_MUSIC));
    assert(app_page_is_actived(APP_MANAGER_ID_MUSIC, page_id));
    assert(app_manager_is_page_present(APP_MANAGER_ID_MUSIC, page_id));
    resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.screens == 2U);
    assert(resources.timers == 1U);
    assert(_wait_for_dynamic_task_count(0U));
    _assert_event_slot_headroom(1U);
    assert(_wait_for_text_with_timers(visible_text));
    if (retained_resource >= 0)
    {
        assert(_wait_for_music_lease(retained_resource, 1U));
    }
    if (expects_image)
    {
        assert(_wait_for_music_lease(HOST_MUSIC_RESOURCE_IMAGE, 1U));
    }

    assert(_lifecycle_observed(
               APP_MANAGER_ID_MUSIC, page_id, APP_MANAGER_MSG_ONSTART,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == starts_before);
    assert(_lifecycle_observed(
               APP_MANAGER_ID_MUSIC, page_id, APP_MANAGER_MSG_ONRESUME,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == resumes_before + 1U);
    assert(_lifecycle_observed(
               APP_MANAGER_ID_MUSIC, page_id, APP_MANAGER_MSG_ONPAUSE,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == pauses_before + 1U);
}

static void MT_TEST_MAYBE_UNUSED _test_music_page_screen_lifecycles(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    host_music_seed_success();

    const size_t start_mounts = _lifecycle_observed(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_START,
        APP_MANAGER_MSG_ONMOUNT, APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    _start_first_frame_navigation(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MUSIC, MUSIC_PAGE_PLAYER,
                                  "测试曲目 1", "正在启动音乐服务…");
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_PLAYER));
    assert(_wait_for_first_frame_completion());
    _assert_first_frame_probe(1U);
    assert(_lifecycle_observed(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_START,
                               APP_MANAGER_MSG_ONMOUNT, APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == start_mounts);
    _exercise_music_page_screen_lifecycle(
        "player", "测试曲目 1", -1, false);

    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_MUSIC,
                     "sidebar") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "sidebar"));
    _exercise_music_page_screen_lifecycle(
        "sidebar", "我的测试歌单", -1, false);

    music_playlist_ref_t playlist_ref = {0};
    playlist_ref.id = 0U;
    playlist_ref.dirid = 201U;
    playlist_ref.kind = MUSIC_PLAYLIST_KIND_MY_FAVORITE;
    assert(_navigate_music_playlist(&playlist_ref) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "playlist"));
    _exercise_music_page_screen_lifecycle(
        "playlist", "测试曲目 1", HOST_MUSIC_RESOURCE_PLAYLIST, true);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "sidebar"));

    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_MUSIC,
                     "queue") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "queue"));
    _exercise_music_page_screen_lifecycle(
        "queue", "测试曲目 1", HOST_MUSIC_RESOURCE_QUEUE, false);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "sidebar"));

    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_MUSIC,
                     "lyrics") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "lyrics"));
    _exercise_music_page_screen_lifecycle(
        "lyrics", "第一行测试歌词", HOST_MUSIC_RESOURCE_LYRIC, false);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "sidebar"));

    assert(music_service_login_begin(MUSIC_LOGIN_TYPE_QQ) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_MUSIC,
                     "login") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "login"));
    assert(_wait_for_text_with_timers("QQ 扫码登录"));
    assert(_wait_for_music_lease(HOST_MUSIC_RESOURCE_QR, 1U));
    lv_resource_counts_t login_resources = _lv_resource_counts();
    assert(login_resources.timers == 1U);
    const unsigned cancels_before = host_music_login_cancel_count();
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(host_music_login_cancel_count() == cancels_before + 1U);
    login_resources = _lv_resource_counts();
    assert(login_resources.objects == 0);
    assert(login_resources.timers == 0U);
    _assert_music_no_leases();
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text_with_timers("已登录"));
    assert(host_music_active_lease_count(HOST_MUSIC_RESOURCE_QR) == 0U);
    login_resources = _lv_resource_counts();
    assert(login_resources.timers == 1U);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "sidebar"));

    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, "player"));

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MUSIC, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_get_running_apps() == 1U);
    _assert_music_no_leases();
    host_music_reset();
}

typedef struct flybirds_progress
{
    lv_obj_t *field;
    int32_t bird_y;
    bool game_over;
} flybirds_progress_t;

static esp_err_t _flybirds_progress_on_ui(void *arg)
{
    flybirds_progress_t *progress = arg;
    if (progress->field == NULL)
    {
        host_lv_system_object_snapshot_t launch;
        if (!host_lv_visible_label_snapshot(
                    LV_SYMBOL_PLAY, LV_FONT_DEFAULT, &launch))
        {
            return ESP_ERR_NOT_FOUND;
        }
        lv_obj_t *button = lv_obj_get_parent(launch.object);
        /* The launch control may be nested in passive layout objects. */
        progress->field = lv_obj_get_parent(button);
        while (progress->field != NULL && !lv_obj_is_clickable(progress->field))
        {
            progress->field = lv_obj_get_parent(progress->field);
        }
        assert(progress->field != NULL);
        assert(lv_obj_send_event(progress->field, LV_EVENT_PRESSED, NULL) == LV_RESULT_OK);
    }
    lv_obj_t *field = progress->field;
    lv_obj_t *bird = NULL;
    const uint32_t children = lv_obj_get_child_count(field);
    for (uint32_t index = 0U; index < children; ++index)
    {
        lv_obj_t *child = lv_obj_get_child(field, (int32_t)index);
        if (lv_obj_get_width(child) == 30 && lv_obj_get_height(child) == 24 &&
                lv_obj_get_x(child) == 88)
        {
            assert(bird == NULL);
            bird = child;
        }
    }
    if (bird == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }
    progress->bird_y = lv_obj_get_y(bird);
    progress->game_over = host_lv_has_text("本局得分");
    assert(host_lv_has_text("得分") != progress->game_over);
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _test_flybirds_failed_pause_keeps_ticking(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_manager_get_running_apps() == 1U);
    assert(_wait_for_dynamic_task_count(0U));
    const lv_resource_counts_t baseline = _lv_resource_counts();

    for (unsigned screen_pause = 0U; screen_pause < 2U; ++screen_pause)
    {
        assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_FLYBIRDS,
                         NULL) == ESP_OK);
        assert(app_page_is_actived(APP_MANAGER_ID_FLYBIRDS, "root"));
        assert(_wait_for_dynamic_task_count(1U));
        assert(audio_service_get_state() == AUDIO_SERVICE_STATE_RUNNING);
        flybirds_progress_t progress = {0};
        assert(app_manager_ui_call(_flybirds_progress_on_ui, &progress,
                                   UI_TIMEOUT_MS) == ESP_OK);
        assert(!progress.game_over);
        const int32_t starting_y = progress.bird_y;
        const lv_resource_counts_t playing = _lv_resource_counts();
        const size_t resumes_before = _lifecycle_observed(
                                          APP_MANAGER_ID_FLYBIRDS, "root", APP_MANAGER_MSG_ONRESUME,
                                          APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);

        host_audio_fail_next_release();
        if (screen_pause != 0U)
        {
            assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                                       UI_TIMEOUT_MS) == ESP_FAIL);
        }
        else
        {
            assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_FLYBIRDS,
                             NULL) == ESP_FAIL);
        }
        assert(app_manager_is_actived(APP_MANAGER_ID_FLYBIRDS));
        assert(app_page_is_actived(APP_MANAGER_ID_FLYBIRDS, "root"));
        assert(_lv_resource_counts().timers == playing.timers);
        assert(audio_service_get_state() == AUDIO_SERVICE_STATE_ERROR);
        audio_service_lease_t blocked = {0};
        assert(audio_service_acquire(AUDIO_SERVICE_SESSION_RECORD, &blocked) ==
               ESP_ERR_INVALID_STATE);
        assert(blocked.token == 0U && blocked.generation == 0U);
        assert(_lifecycle_observed(
                   APP_MANAGER_ID_FLYBIRDS, "root", APP_MANAGER_MSG_ONRESUME,
                   APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == resumes_before);

        /* Drive actual page timers, not wall-clock guesses or page internals.
         * A failed PAUSE gets no compensating RESUME from App Manager. */
        assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                                   UI_TIMEOUT_MS) == ESP_OK);
        assert(app_manager_ui_call(_flybirds_progress_on_ui, &progress,
                                   UI_TIMEOUT_MS) == ESP_OK);
        assert(progress.bird_y != starting_y);
        for (unsigned frame = 1U; frame < 120U && !progress.game_over; ++frame)
        {
            assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                                       UI_TIMEOUT_MS) == ESP_OK);
            assert(app_manager_ui_call(_flybirds_progress_on_ui, &progress,
                                       UI_TIMEOUT_MS) == ESP_OK);
        }
        assert(progress.game_over);
        assert(app_page_is_actived(APP_MANAGER_ID_FLYBIRDS, "root"));

        if (screen_pause != 0U)
        {
            assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                                       UI_TIMEOUT_MS) == ESP_OK);
            assert(_lv_resource_counts().timers == 0U);
            assert(_wait_for_dynamic_task_count(0U));
            assert(audio_service_get_state() == AUDIO_SERVICE_STATE_READY);
            assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                                       UI_TIMEOUT_MS) == ESP_OK);
        }
        assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_FLYBIRDS,
                         NULL) == ESP_OK);
        assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
        assert(!app_manager_is_page_present(APP_MANAGER_ID_FLYBIRDS, "root"));
        assert(_wait_for_dynamic_task_count(0U));
        assert(audio_service_get_state() == AUDIO_SERVICE_STATE_READY);
        const lv_resource_counts_t after = _lv_resource_counts();
        assert(after.objects == baseline.objects);
        assert(after.screens == baseline.screens);
        assert(after.timers == baseline.timers);
        assert(audio_service_acquire(AUDIO_SERVICE_SESSION_RECORD, &blocked) ==
               ESP_OK);
        assert(audio_service_release(blocked) == ESP_OK);
    }
}

static void _test_screen_pause_finishes_transition(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    const snapshot_transition_counts_t before =
        _snapshot_transition_counts();

    /* App-level transitions fade; only page transitions capture snapshots. */
    const app_manager_nav_request_t display_request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = "display",
    };
    assert(app_manager_navigate_async(&display_request, NULL, NULL) == ESP_OK);
    assert(_wait_for_transitioning());
    const snapshot_transition_counts_t started =
        _snapshot_transition_counts();
    assert(started.captures == before.captures + 2U);
    assert(started.animation_starts == before.animation_starts + 1U);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!app_manager_is_transitioning());
    const snapshot_transition_counts_t paused_transition =
        _snapshot_transition_counts();
    assert(paused_transition.captures == started.captures);
    assert(paused_transition.animation_starts == started.animation_starts);
    assert(paused_transition.live_animations == 0U);

    const lv_resource_counts_t paused = _lv_resource_counts();
    assert(paused.objects == 0U);
    assert(paused.screens == 1U);
    assert(paused.timers == 0U);
    _assert_event_slot_headroom(0);
    assert(app_manager_get_running_apps() == 2U);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_is_actived(APP_MANAGER_ID_SETTINGS));
    assert(app_page_is_actived(APP_MANAGER_ID_SETTINGS, "display"));
    assert(_ui_has_text("亮度"));
    assert(_lv_resource_counts().screens == 2U);

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS,
                     NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void _test_bluetooth_service_unavailable(void)
{
    const device_link_service_status_t unavailable = {.generation = 1U};
    assert(host_device_link_service_publish_status(&unavailable) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_SETTINGS, "bluetooth") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "bluetooth"));
    assert(_wait_for_text_with_timers("蓝牙不可用"));
    assert(!_ui_has_text("配对手机"));
    assert(!_ui_has_text("解除绑定"));
    host_device_link_service_reset();
    assert(_wait_for_text_with_timers("配对手机"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void _test_fifo_navigation_finishes_snapshot_transition(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    const lv_resource_counts_t baseline = _lv_resource_counts();
    const snapshot_transition_counts_t snapshot_baseline =
        _snapshot_transition_counts();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    /* App transitions fade without snapshots; queue two page pushes so the
     * FIFO completion runs against real snapshot transitions. */
    const app_manager_nav_request_t first =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = "wifi",
    };
    const app_manager_nav_request_t second =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = "bluetooth",
    };

    atomic_store(&s_fifo_completion_count, 0U);
    for (size_t index = 0U;
            index < sizeof(s_fifo_completion_order) /
            sizeof(s_fifo_completion_order[0]); ++index)
    {
        atomic_store(&s_fifo_completion_order[index], 0U);
        atomic_store(&s_fifo_completion_results[index], ESP_OK);
    }
    assert(app_manager_navigate_async(
               &first, _fifo_navigation_completed,
               (void *)(uintptr_t)1U) == ESP_OK);
    assert(app_manager_navigate_async(
               &second, _fifo_navigation_completed,
               (void *)(uintptr_t)2U) == ESP_OK);

    for (unsigned attempt = 0U;
            attempt < WAIT_ATTEMPTS &&
            atomic_load_explicit(&s_fifo_completion_count,
                                 memory_order_acquire) < 2U; ++attempt)
    {
        _sleep_one_ms();
    }
    assert(atomic_load_explicit(&s_fifo_completion_count,
                                memory_order_acquire) == 2U);
    assert(atomic_load(&s_fifo_completion_order[0]) == 1U);
    assert(atomic_load(&s_fifo_completion_order[1]) == 2U);
    assert(atomic_load(&s_fifo_completion_results[0]) == ESP_OK);
    assert(atomic_load(&s_fifo_completion_results[1]) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "bluetooth"));
    assert(!app_manager_is_transitioning());
    const snapshot_transition_counts_t snapshot_finished =
        _snapshot_transition_counts();
    assert(snapshot_finished.captures >= snapshot_baseline.captures + 4U);
    assert(snapshot_finished.animation_starts >=
           snapshot_baseline.animation_starts + 2U);
    assert(snapshot_finished.live_animations == 0U);
    assert(snapshot_finished.live_allocations == snapshot_baseline.live_allocations);

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    const lv_resource_counts_t restored = _lv_resource_counts();
    assert(restored.objects == baseline.objects);
    assert(restored.screens == baseline.screens);
    assert(restored.timers == baseline.timers);
    assert(_snapshot_transition_counts().live_allocations == snapshot_baseline.live_allocations);
}

static void _test_home_screen_lifecycle(void)
{
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_page_is_actived(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_get_running_apps() == 1U);
    lv_resource_counts_t resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.timers == 1U);
    _assert_event_slot_headroom(app_manager_builtin_has_app(APP_MANAGER_ID_WEATHER) ? 3U : 2U);

    const size_t starts_before = _lifecycle_observed(
                                     APP_MANAGER_ID_HOME, "root",
                                     APP_MANAGER_MSG_ONSTART,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t resumes_before = _lifecycle_observed(
                                      APP_MANAGER_ID_HOME, "root",
                                      APP_MANAGER_MSG_ONRESUME,
                                      APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t pauses_before = _lifecycle_observed(
                                     APP_MANAGER_ID_HOME, "root",
                                     APP_MANAGER_MSG_ONPAUSE,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    resources = _lv_resource_counts();
    assert(resources.objects == 0);
    assert(resources.screens == 1U);
    assert(resources.timers == 0);
    _assert_event_slot_headroom(0);
    assert(!app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(!app_page_is_actived(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_get_active_app_id() == NULL);
    assert(app_manager_get_running_apps() == 1U);
    assert(!app_manager_is_all_closed());

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_HOME, NULL) ==
           ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_SETTINGS,
                     "about") == ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) ==
           ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK_TO, APP_MANAGER_ID_HOME,
                     "root") == ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_REMOVE_PAGE, APP_MANAGER_ID_HOME,
                     "root") == ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT_SELF, NULL, NULL) ==
           ESP_ERR_INVALID_STATE);
    assert(app_manager_get_running_apps() == 1U);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_page_is_actived(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_HOME, "root"));
    assert(app_manager_get_running_apps() == 1U);
    resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.screens == 2U);
    assert(resources.timers == 1U);
    _assert_event_slot_headroom(app_manager_builtin_has_app(APP_MANAGER_ID_WEATHER) ? 3U : 2U);
    assert(_ui_has_text("08:30"));
    assert(_ui_has_text("00"));

    assert(_lifecycle_observed(
               APP_MANAGER_ID_HOME, "root", APP_MANAGER_MSG_ONSTART,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == starts_before);
    assert(_lifecycle_observed(
               APP_MANAGER_ID_HOME, "root", APP_MANAGER_MSG_ONRESUME,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == resumes_before + 1U);
    assert(_lifecycle_observed(
               APP_MANAGER_ID_HOME, "root", APP_MANAGER_MSG_ONPAUSE,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == pauses_before + 1U);
}

static void MT_TEST_MAYBE_UNUSED _test_setup_screen_lifecycle(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETUP, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    assert(_wait_for_text("手机配网"));
    _click_action("手机配网");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(_wait_for_text("在配套 App 中查找 MT"));
    assert(_ui_text_has_font(
               "手机配网", &s_theme_fonts[APP_THEME_FONT_BIGL]));
    assert(_ui_text_has_font(
               "MT", &s_theme_fonts[APP_THEME_FONT_HUGE]));
    assert(_ui_text_has_font(
               "在配套 App 中查找 MT", &s_theme_fonts[APP_THEME_FONT_BODY]));
    assert(_ui_text_has_font(
               "剩余 2:00", &s_theme_fonts[APP_THEME_FONT_SMALL]));
    const unsigned closes_before =
        host_device_link_service_close_count();
    const size_t starts_before = _lifecycle_observed(
                                     APP_MANAGER_ID_SETUP, "provisioning",
                                     APP_MANAGER_MSG_ONSTART,
                                     APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);
    const size_t resumes_before = _lifecycle_observed(
                                      APP_MANAGER_ID_SETUP, "provisioning",
                                      APP_MANAGER_MSG_ONRESUME,
                                      APP_MANAGER_LIFECYCLE_OBSERVER_AFTER);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    lv_resource_counts_t resources = _lv_resource_counts();
    assert(resources.objects == 0);
    assert(resources.screens == 1U);
    assert(resources.timers == 0);
    _assert_event_slot_headroom(0);
    assert(!app_manager_is_actived(APP_MANAGER_ID_SETUP));
    assert(!app_page_is_actived(APP_MANAGER_ID_SETUP, "root"));
    assert(app_manager_get_running_apps() == 2U);

    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_is_actived(APP_MANAGER_ID_SETUP));
    assert(app_page_is_actived(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(app_manager_is_page_present(APP_MANAGER_ID_SETUP,
                                       "provisioning"));
    assert(app_manager_get_running_apps() == 2U);
    resources = _lv_resource_counts();
    assert(resources.objects > 0);
    assert(resources.screens == 2U);
    assert(resources.timers == 1U);
    _assert_event_slot_headroom(2);
    assert(!device_link_service_is_active());
    assert(host_pm_display_hold_ms() == 0U);
    assert(_wait_for_text("重新配对"));
    _click_action("重新配对");
    assert(_wait_for_text("在配套 App 中查找 MT"));

    assert(_lifecycle_observed(
               APP_MANAGER_ID_SETUP, "provisioning", APP_MANAGER_MSG_ONSTART,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == starts_before);
    assert(_lifecycle_observed(
               APP_MANAGER_ID_SETUP, "provisioning", APP_MANAGER_MSG_ONRESUME,
               APP_MANAGER_LIFECYCLE_OBSERVER_AFTER) == resumes_before + 1U);

    device_link_service_status_t connected =
    {
        .generation = UINT64_C(300000),
        .state = DEVICE_LINK_SERVICE_STATE_CONNECTED,
        .last_error = ESP_OK,
        .window_remaining_ms = 110000U,
        .available = true,
        .enabled = true,
        .desired_enabled = true,
        .active = true,
        .client_connected = true,
    };
    assert(host_device_link_service_publish_status(&connected) == ESP_OK);
    assert(_wait_for_text("手机已连接，等待配对"));
    assert(_ui_text_has_font(
               "手机已连接，等待配对",
               &s_theme_fonts[APP_THEME_FONT_BODY]));

    assert(host_device_link_service_offer_numeric_comparison(
               UINT64_C(0x1020304050607080), 123456U) == ESP_OK);
    device_link_service_status_t confirmation;

    assert(device_link_service_get_status(&confirmation) == ESP_OK);
    assert(_wait_for_text("核对手机上的数字后确认"));
    assert(_wait_for_text("123456"));
    assert(_ui_text_has_font(
               "核对手机上的数字后确认",
               &s_theme_fonts[APP_THEME_FONT_BODY]));
    assert(_ui_text_has_font(
               "123456", &s_theme_fonts[APP_THEME_FONT_HUGE]));
    assert(_ui_text_has_font(
               "确认绑定", &s_theme_fonts[APP_THEME_FONT_BODY]));
    assert(_ui_text_has_font(
               "拒绝", &s_theme_fonts[APP_THEME_FONT_BODY]));
    const unsigned confirmations_before =
        host_device_link_service_confirm_count();

    host_device_link_service_set_close_result(ESP_ERR_NO_MEM);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_ERR_NO_MEM);
    assert(app_page_is_actived(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(host_pm_display_hold_ms() > 0U);
    assert(_ui_has_text("123456"));
    ++confirmation.generation;
    confirmation.window_remaining_ms = 90000U;
    assert(host_device_link_service_publish_status(&confirmation) == ESP_OK);
    assert(_wait_for_text("剩余 1:30"));
    host_device_link_service_set_close_result(ESP_OK);

    host_device_link_service_set_confirm_result(ESP_FAIL);
    _click_action("确认绑定");
    assert(_wait_for_text("确认提交失败，请重试"));
    assert(host_device_link_service_confirm_count() ==
           confirmations_before + 1U);
    assert(host_device_link_service_last_confirmation_token() ==
           confirmation.confirmation_token);

    host_device_link_service_set_confirm_result(ESP_OK);
    _click_action("确认绑定");
    assert(host_device_link_service_confirm_count() ==
           confirmations_before + 2U);
    assert(host_device_link_service_last_confirmation_token() ==
           confirmation.confirmation_token);
    assert(_wait_for_text("正在确认绑定"));
    ++confirmation.generation;
    confirmation.last_error = ESP_FAIL;
    assert(host_device_link_service_publish_status(&confirmation) == ESP_OK);
    assert(_wait_for_text("确认提交失败，请重试"));
    assert(_ui_has_text("123456"));
    _click_action("确认绑定");
    assert(_wait_for_text("正在确认绑定"));
    assert(host_device_link_service_confirm_count() == confirmations_before + 3U);
    assert(host_device_link_service_last_confirmation_token() == confirmation.confirmation_token);

    device_link_service_status_t fault = confirmation;
    fault.generation += 2U;
    fault.state = DEVICE_LINK_SERVICE_STATE_ERROR;
    fault.last_error = ESP_FAIL;
    fault.window_remaining_ms = 0U;
    fault.active = false;
    fault.client_connected = false;
    fault.pending_confirmation = false;
    fault.confirmation_token = 0U;
    assert(host_device_link_service_publish_status(&fault) == ESP_OK);
    assert(_wait_for_text("蓝牙不可用，请重试"));

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETUP, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_device_link_service_close_count() >= closes_before + 1U);
    assert(!device_link_service_is_active());
    host_device_link_service_reset();
    _assert_event_slot_headroom(3);
}

static esp_err_t _publish_overlapping_scans_on_ui(void *arg)
{
    (void)arg;
    connectivity_manager_scan_snapshot_t scan =
    {
        .operation_id = host_connectivity_manager_current_operation(),
        .record_count = 1U,
        .records = {{.ssid = "Cafe", .security = CONNECTIVITY_MANAGER_SECURITY_OPEN}},
    };
    assert(scan.operation_id != 0U);
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    ++scan.operation_id;
    memcpy(scan.records[0].ssid, "Other", sizeof("Other"));
    return host_connectivity_manager_publish_scan(&scan);
}

static void MT_TEST_MAYBE_UNUSED _test_setup_scan(void)
{
    host_connectivity_manager_reset();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETUP, NULL) == ESP_OK);
    _complete_animations();
    _click_action("在设备上配网");
    assert(_wait_for_text("正在扫描附近网络…"));
    _complete_animations();
    host_connectivity_manager_block_cancel(true);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_ERR_NO_MEM);
    assert(app_page_is_actived(APP_MANAGER_ID_SETUP, "wifi"));
    host_connectivity_manager_block_cancel(false);
    assert(app_manager_ui_call(_publish_overlapping_scans_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text("Cafe"));
    assert(!_ui_has_text("Other"));
    _click_action(LV_SYMBOL_REFRESH);
    connectivity_manager_scan_snapshot_t scan =
    {
        .operation_id = host_connectivity_manager_current_operation(),
        .last_error = ESP_FAIL,
    };
    assert(scan.operation_id != 0U);
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    assert(_wait_for_text("扫描失败，显示上次结果"));
    _click_action(LV_SYMBOL_PLUS);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "wifi-credentials"));
    _complete_animations();
    _click_back();
    assert(_wait_for_text("扫描失败，显示上次结果"));
    _complete_animations();
    assert(_ui_has_text("Cafe"));
    _click_action(LV_SYMBOL_REFRESH);
    scan.operation_id = host_connectivity_manager_current_operation();
    scan.last_error = ESP_OK;
    assert(scan.operation_id != 0U);
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    assert(_wait_for_text("未发现网络，可重新扫描"));
    assert(!_ui_has_text("Cafe"));
    _click_action(LV_SYMBOL_REFRESH);
    assert(_wait_for_text_with_timers("扫描超时，请重试"));
    assert(host_connectivity_manager_current_operation() == 0U);
    _click_action(LV_SYMBOL_REFRESH);
    assert(host_connectivity_manager_current_operation() != 0U);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETUP, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_connectivity_manager_current_operation() == 0U);
    _assert_event_slot_headroom(3);
}

static void MT_TEST_MAYBE_UNUSED _test_system_edge_back_gesture(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(app_manager_back_gesture_is_enabled());
    system_gesture_snapshot_t system = _system_gesture_snapshot();
    /* Input blocker, two edges, canvas, arrow and the unopened switcher root. */
    assert(system.object_count == 6U);
    assert(system.left_edge_found && system.right_edge_found);
    assert((system.left_edge.flags & LV_OBJ_FLAG_CLICKABLE) == 0U);
    assert((system.right_edge.flags & LV_OBJ_FLAG_CLICKABLE) == 0U);
    assert(system.indicator_found && system.arrow_found);
    assert(system.indicator.canvas);
    assert(system.indicator.canvas_color_format == LV_COLOR_FORMAT_A8);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.height == GESTURE_CANVAS_HEIGHT);
    assert(system.indicator.image_recolor ==
           lv_color_hex(APP_THEME_COLOR_PLUME_HI));
    assert(system.indicator.image_opacity == 220);
    assert(system.indicator.canvas_flush_count == 1U);
    assert(system.indicator.invalidation_count == 1U);
    assert(system.active_screen_found);
    assert(system.visible_edge_count == 0U);
    _assert_indicator_hidden();

    /* Home's root page remains non-interactive even when an App history target
     * exists. A press at the edge must still reach the screen as an ordinary
     * touch, not a gesture capture. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    system = _system_gesture_snapshot();
    assert(system.visible_edge_count == 0U);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    system = _system_gesture_snapshot();
    assert(system.pointer_target_found);
    assert(system.pointer_target.object != system.left_edge.object);
    _assert_indicator_hidden();
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);

    /* A Home sub-page may gesture back to its previous Page; only Home's root
     * page stays non-interactive even when an App history target exists. */
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_HOME,
                     HOME_SHORTCUTS_PAGE_ID) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_HOME,
                                 HOME_SHORTCUTS_PAGE_ID));
    system = _system_gesture_snapshot();
    assert(system.visible_edge_count == 2U);

    /* A modal scrim on the top layer (for example a system-surface sheet)
     * must make the pass-through gate decline before it captures the press. */
    assert(app_manager_ui_call(_create_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(app_page_is_actived(APP_MANAGER_ID_HOME,
                               HOME_SHORTCUTS_PAGE_ID));
    assert(app_manager_ui_call(_delete_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_wait_for_page_active(APP_MANAGER_ID_HOME,
                                 APP_MANAGER_ID_HOME_ROOT));
    assert(!app_manager_is_page_present(APP_MANAGER_ID_HOME,
                                        HOME_SHORTCUTS_PAGE_ID));

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    system = _system_gesture_snapshot();
    assert(system.visible_edge_count == 2U);

    const host_lv_system_object_snapshot_t menu_screen = system.active_screen;
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    system = _system_gesture_snapshot();
    assert(system.pointer_target_found);
    assert(system.pointer_target.object != system.left_edge.object);
    assert(system.indicator.x == -GESTURE_CANVAS_WIDTH);
    assert(system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.height == GESTURE_CANVAS_HEIGHT);
    assert(system.indicator.image_opacity == 220);
    assert(system.indicator.canvas_flush_count == 1U);
    assert(system.indicator.invalidation_count == 1U);
    _assert_indicator_hidden();
    const gesture_curve_snapshot_t left_curve =
        _gesture_curve_snapshot(system.indicator.object);
    _assert_left_gesture_curve(&left_curve);
    _assert_same_screen(&menu_screen, &system.active_screen);

    /* A short horizontal wobble inside the edge is not a back gesture. */
    assert(_touch(TOUCH_ACTION_MOVE, 28, 220));
    assert(!_system_gesture_snapshot().indicator_visible);

    /* Crossing the start distance takes over the press only now. */
    assert(_touch(TOUCH_ACTION_MOVE, 33, 230));
    system = _system_gesture_snapshot();
    assert(system.indicator_visible);
    assert(system.indicator.x == -26);
    assert(system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.image_opacity == 220);
    _assert_same_screen(&menu_screen, &system.active_screen);
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 280));
    system = _system_gesture_snapshot();
    assert(system.indicator.x == 0 && system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.image_opacity == 220);
    assert(system.arrow_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 44, 180));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_system_gesture_snapshot().indicator.y == 148);
    assert(_touch(TOUCH_ACTION_MOVE, 43, 140));
    system = _system_gesture_snapshot();
    assert(!system.arrow_visible && system.indicator.y == 148);
    assert(_touch(TOUCH_ACTION_RELEASE, 43, 140));
    system = _system_gesture_snapshot();
    assert(!system.pointer_target_found);
    _assert_indicator_hidden();
    _assert_same_screen(&menu_screen, &system.active_screen);

    assert(_touch(TOUCH_ACTION_PRESS, 0, 0));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 33, 10));
    system = _system_gesture_snapshot();
    assert(system.indicator_visible && system.indicator.y == 8);
    assert(_touch(TOUCH_ACTION_RELEASE, 33, 10));
    _assert_indicator_hidden();
    assert(_touch(TOUCH_ACTION_PRESS, 0, 447));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 33, 437));
    system = _system_gesture_snapshot();
    assert(system.indicator_visible && system.indicator.y == 296);
    assert(_touch(TOUCH_ACTION_RELEASE, 33, 437));
    _assert_indicator_hidden();

    /* The 29 px left start region includes x=28 and excludes x=29. */
    assert(_touch(TOUCH_ACTION_PRESS, 29, 220));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 84, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 84, 220));
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    assert(_touch(TOUCH_ACTION_PRESS, 28, 220));
    system = _system_gesture_snapshot();
    assert(system.pointer_target_found);
    assert(system.pointer_target.object != system.left_edge.object);
    assert(!system.indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 83, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 72, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 71, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 71, 220));
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    /* A 2:1 diagonal locks horizontally but 54 px remains sub-threshold. */
    size_t lifecycle_before = s_lifecycle_observation_count;
    lv_resource_counts_t resources_before = _lv_resource_counts();
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_DIRECTION_SLOP, 242));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 54, 328));
    assert(_system_gesture_snapshot().indicator_visible);
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(s_lifecycle_observation_count == lifecycle_before);
    assert(!app_manager_is_transitioning());
    assert(_lv_resource_counts().screens == resources_before.screens);
    assert(_touch(TOUCH_ACTION_RELEASE, 54, 328));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 5, 243));
    _assert_indicator_hidden();
    assert(_touch(TOUCH_ACTION_RELEASE, 5, 243));
    _assert_indicator_hidden();
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 40, 220));
    assert(_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_RESET, 0, 0));
    system = _system_gesture_snapshot();
    assert(!system.pointer_target_found);
    _assert_indicator_hidden();
    assert(!_touch(TOUCH_ACTION_RELEASE, 40, 220));
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    lifecycle_before = s_lifecycle_observation_count;
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(s_lifecycle_observation_count == lifecycle_before);
    assert(!app_manager_is_transitioning());
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE,
                     APP_MANAGER_ID_SETTINGS, "display") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "display"));
    lifecycle_before = s_lifecycle_observation_count;
    resources_before = _lv_resource_counts();
    assert(_touch(TOUCH_ACTION_PRESS, 0, 120));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 120));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(s_lifecycle_observation_count == lifecycle_before);
    assert(_lv_resource_counts().screens == resources_before.screens);
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 120));
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(!app_manager_is_page_present(APP_MANAGER_ID_SETTINGS, "display"));

    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 40, 220));
    assert(_system_gesture_snapshot().indicator_visible);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    system = _system_gesture_snapshot();
    assert(!system.pointer_target_found);
    _assert_indicator_hidden();
    assert(!_touch(TOUCH_ACTION_RELEASE, 40, 220));
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_system_gesture_snapshot().visible_edge_count == 2U);

    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_back_gesture_set_enabled(false) == ESP_OK);
    assert(!app_manager_back_gesture_is_enabled());
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_system_gesture_snapshot().visible_edge_count == 0U);
    assert(app_manager_back_gesture_set_enabled(true) == ESP_OK);
    assert(!_ui_has_text(LV_SYMBOL_LEFT));
    assert(_system_gesture_snapshot().visible_edge_count == 2U);

    assert(app_manager_back_gesture_set_enabled(false) == ESP_OK);
    assert(!app_manager_back_gesture_is_enabled());
    assert(_system_gesture_snapshot().visible_edge_count == 0U);
    assert(_ui_has_text(LV_SYMBOL_LEFT));
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));

    assert(app_manager_back_gesture_set_enabled(true) == ESP_OK);
    assert(app_manager_back_gesture_is_enabled());
    assert(_system_gesture_snapshot().visible_edge_count == 2U);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(app_manager_back_gesture_set_enabled(false) == ESP_OK);
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_system_gesture_snapshot().visible_edge_count == 0U);
    assert(!_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    assert(app_manager_back_gesture_set_enabled(true) == ESP_OK);
    assert(_system_gesture_snapshot().visible_edge_count == 2U);

    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 40, 220));
    assert(_system_gesture_snapshot().indicator_visible);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    system = _system_gesture_snapshot();
    assert(!system.pointer_target_found);
    _assert_indicator_hidden();
    assert(!_touch(TOUCH_ACTION_RELEASE, 40, 220));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    system = _system_gesture_snapshot();
    assert(system.visible_edge_count == 2U);

    /* The 29 px right start region includes x=339 and excludes x=338. */
    assert(_touch(TOUCH_ACTION_PRESS, 338, 220));
    assert(!_system_gesture_snapshot().indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 283, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 283, 220));
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));

    assert(_touch(TOUCH_ACTION_PRESS, 339, 220));
    system = _system_gesture_snapshot();
    assert(system.pointer_target_found);
    assert(system.pointer_target.object != system.right_edge.object);
    assert(!system.indicator_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 284, 220));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_MOVE, 296, 220));
    assert(!_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 296, 220));
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));

    const host_lv_system_object_snapshot_t settings_screen =
        system.active_screen;
    assert(_touch(TOUCH_ACTION_PRESS, 367, 220));
    system = _system_gesture_snapshot();
    assert(system.pointer_target_found);
    assert(system.pointer_target.object != system.right_edge.object);
    assert(system.indicator.x == 368);
    assert(system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.height == GESTURE_CANVAS_HEIGHT);
    assert(system.indicator.image_opacity == 220);
    assert(system.indicator.canvas_flush_count == 2U);
    assert(system.indicator.invalidation_count == 2U);
    _assert_indicator_hidden();
    const gesture_curve_snapshot_t right_curve =
        _gesture_curve_snapshot(system.indicator.object);
    _assert_mirrored_gesture_curve(&left_curve, &right_curve);
    assert(_touch(TOUCH_ACTION_MOVE, 338, 230));
    system = _system_gesture_snapshot();
    assert(system.indicator.visible);
    assert(system.indicator.x == 334 && system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.image_opacity == 220);
    _assert_same_screen(&settings_screen, &system.active_screen);
    assert(_touch(TOUCH_ACTION_MOVE, 312, 280));
    system = _system_gesture_snapshot();
    assert(system.arrow_visible);
    assert(system.indicator.x == 304 && system.indicator.y == 148);
    assert(system.indicator.width == GESTURE_CANVAS_WIDTH);
    assert(system.indicator.image_opacity == 220);
    _assert_same_screen(&settings_screen, &system.active_screen);
    assert(_touch(TOUCH_ACTION_RELEASE, 312, 280));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETUP, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETUP));
    _click_action("手机配网");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(device_link_service_is_active());
    assert(_touch(TOUCH_ACTION_PRESS, 0, 300));
    assert(_touch(TOUCH_ACTION_MOVE, 40, 300));
    assert(_touch(TOUCH_ACTION_RELEASE, 40, 300));
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "provisioning"));
    assert(device_link_service_is_active());

    assert(_touch(TOUCH_ACTION_PRESS, 0, 300));
    assert(_touch(TOUCH_ACTION_MOVE, 56, 300));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 56, 300));
    assert(_wait_for_page_active(APP_MANAGER_ID_SETUP, "root"));
    assert(!device_link_service_is_active());

    assert(_touch(TOUCH_ACTION_PRESS, 0, 300));
    assert(_touch(TOUCH_ACTION_MOVE, 56, 300));
    assert(_system_gesture_snapshot().arrow_visible);
    assert(_touch(TOUCH_ACTION_RELEASE, 56, 300));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_connectivity_manager_current_operation() == 0U);
    assert(_system_gesture_snapshot().visible_edge_count == 0U);
}

static esp_err_t _switcher_visible_on_ui(void *arg)
{
    bool *visible = arg;
    *visible = app_manager_task_switcher_is_visible();
    return ESP_OK;
}

static bool _switcher_visible(void)
{
    bool visible = false;
    assert(app_manager_ui_call(_switcher_visible_on_ui, &visible,
                               UI_TIMEOUT_MS) == ESP_OK);
    return visible;
}

static void _wait_for_switcher(bool expected)
{
    for (unsigned attempt = 0; attempt < WAIT_ATTEMPTS; ++attempt)
    {
        if (_switcher_visible() == expected)
        {
            return;
        }
        _sleep_one_ms();
    }
    assert(_switcher_visible() == expected);
}

static void _open_task_switcher(void)
{
    assert(app_manager_navigation_submit_system_op(
               APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW, NULL, NULL) ==
           ESP_OK);
    _wait_for_switcher(true);
}

static void MT_TEST_MAYBE_UNUSED _test_system_task_switcher(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    /* Opening the switcher keeps the foreground task running and lists every
     * eligible resident task, most recently used first, each on its own row
     * with a status line. */
    const size_t unopened_objects = _system_gesture_snapshot().object_count;
    _open_task_switcher();
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(_ui_has_text("最近任务"));
    assert(_ui_has_text("应用"));
    assert(_ui_has_text("前台运行"));
    assert(_ui_has_text("天气"));
    assert(_ui_has_text("后台运行"));
    assert(_ui_has_text(LV_SYMBOL_TRASH));
    assert(_ui_has_text("RAM"));
    assert(_ui_has_text("108/204 KB"));
    assert(_ui_has_text("1.3/8.0 MB"));
    {
        app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
        size_t task_count = 0U;
        assert(app_manager_get_recent_tasks(tasks,
                                            APP_MANAGER_MAX_RECENT_TASKS,
                                            &task_count) == ESP_OK);
        assert(task_count == 2U);
        assert(strcmp(tasks[0].app_id, APP_MANAGER_ID_MENU) == 0);
        assert(tasks[0].active);
        assert(tasks[0].icon_id == APP_IMAGE_MENU_ICON);
        assert(strcmp(tasks[1].app_id, APP_MANAGER_ID_WEATHER) == 0);
        assert(!tasks[1].active);
        assert(tasks[1].icon_id == APP_IMAGE_WEATHER_APP);
    }

    /* A leftward swipe on a background row closes that task; the switcher
     * stays open and the foreground task is unchanged. */
    assert(app_manager_ui_call(_swipe_left_on_ui, "天气", UI_TIMEOUT_MS) == ESP_OK);
    for (int i = 0; i < 5000; ++i)
    {
        app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
        size_t task_count = 0U;
        assert(app_manager_get_recent_tasks(tasks,
                                            APP_MANAGER_MAX_RECENT_TASKS,
                                            &task_count) == ESP_OK);
        if (task_count == 1U &&
                strcmp(tasks[0].app_id, APP_MANAGER_ID_MENU) == 0)
        {
            break;
        }
        usleep(1000);
    }
    assert(_switcher_visible());
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    {
        app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
        size_t task_count = 0U;
        assert(app_manager_get_recent_tasks(tasks,
                                            APP_MANAGER_MAX_RECENT_TASKS,
                                            &task_count) == ESP_OK);
        assert(task_count == 1U);
        assert(strcmp(tasks[0].app_id, APP_MANAGER_ID_MENU) == 0);
    }

    /* Tapping the current row only dismisses the switcher. */
    const size_t open_objects = _system_gesture_snapshot().object_count;
    _click_action("应用");
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    const size_t hidden_objects = _system_gesture_snapshot().object_count;
    assert(hidden_objects > unopened_objects && hidden_objects < open_objects);

    /* Tapping a background row restores that task and closes the switcher. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    _open_task_switcher();
    assert(_ui_has_text("应用"));
    assert(_ui_has_text("后台运行"));
    _click_action("应用");
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    /* A repeated open while visible dismisses back to the task. */
    _open_task_switcher();
    assert(app_manager_navigation_submit_system_op(
               APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW, NULL, NULL) ==
           ESP_OK);
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(_system_gesture_snapshot().object_count == hidden_objects);

    /* Recreate a background task, then close the current task through its own
     * close button; the switcher stays open and the remaining row is shown. */
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    _open_task_switcher();
    assert(_ui_has_text("天气"));
    assert(_ui_has_text("前台运行"));
    _click_action(LV_SYMBOL_CLOSE);
    for (int i = 0; i < 5000; ++i)
    {
        app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
        size_t task_count = 0U;
        assert(app_manager_get_recent_tasks(tasks,
                                            APP_MANAGER_MAX_RECENT_TASKS,
                                            &task_count) == ESP_OK);
        if (task_count == 1U &&
                strcmp(tasks[0].app_id, APP_MANAGER_ID_MENU) == 0)
        {
            break;
        }
        usleep(1000);
    }
    assert(_switcher_visible());
    assert(_ui_has_text("应用"));
    {
        app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
        size_t task_count = 0U;
        assert(app_manager_get_recent_tasks(tasks,
                                            APP_MANAGER_MAX_RECENT_TASKS,
                                            &task_count) == ESP_OK);
        assert(task_count == 1U);
        assert(strcmp(tasks[0].app_id, APP_MANAGER_ID_MENU) == 0);
    }

    /* Switch to the remaining task. */
    _click_action("应用");
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));

    /* Clearing all tasks requires a second explicit confirmation. */
    _open_task_switcher();
    _click_action(LV_SYMBOL_TRASH);
    assert(_switcher_visible());
    assert(_ui_has_text("确认清除"));
    assert(_ui_has_text("1 个任务"));
    _click_action("取消");
    assert(_ui_has_text(LV_SYMBOL_TRASH));
    assert(!_ui_has_text("确认清除"));
    _click_action(LV_SYMBOL_TRASH);
    _click_action("应用");
    assert(_switcher_visible());
    assert(_ui_has_text(LV_SYMBOL_TRASH));
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    _click_action(LV_SYMBOL_TRASH);
    _click_action("确认清除");
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    _wait_for_switcher(false);

    /* The empty state shows and a plain tap on the backdrop still dismisses
     * (the memory footer stays visible while open). */
    _open_task_switcher();
    assert(_ui_has_text("暂无最近任务"));
    assert(!_ui_has_text(LV_SYMBOL_TRASH));
    assert(_ui_has_text("RAM"));
    assert(_touch(TOUCH_ACTION_PRESS, 184, 200));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 200));
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    _open_task_switcher();
    _click_action("全部应用");
    _wait_for_switcher(false);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

/* Whole-page pull-to-refresh must keep its hold while a refresh is in flight:
 * an incidental tap during "refreshing" must neither collapse the revealed
 * hint nor start a new pull. */
typedef struct pull_refresh_tap_result
{
    size_t anim_before;
    size_t anim_after;
    int32_t offset;
    bool refreshing;
} pull_refresh_tap_result_t;

static app_ui_pull_refresh_t s_pull_refresh;
static size_t s_pull_refresh_fired;

static void _pull_refresh_on_refresh(void *user_data)
{
    (void)user_data;
    ++s_pull_refresh_fired;
}

static esp_err_t _pull_refresh_attach_on_ui(void *arg)
{
    (void)arg;
    app_ui_page_t page;
    memset(&page, 0, sizeof(page));
    page.root = lv_obj_create(lv_screen_active());
    assert(page.root != NULL);
    lv_obj_remove_style_all(page.root);
    lv_obj_set_pos(page.root, 0, 0);
    lv_obj_set_size(page.root, 368, 448);
    page.content = lv_obj_create(page.root);
    assert(page.content != NULL);
    lv_obj_remove_style_all(page.content);
    lv_obj_set_pos(page.content, 0, 64);
    lv_obj_set_size(page.content, 368, 384);
    lv_obj_set_scroll_dir(page.content, LV_DIR_VER);
    lv_obj_set_scrollable(page.content, true);
    lv_obj_set_clickable(page.content, true);
    lv_obj_set_clickable(page.root, false);
    const bool root_was_clickable = lv_obj_is_clickable(page.root);
    app_ui_pull_refresh_attach(&s_pull_refresh, &page,
                               _pull_refresh_on_refresh, NULL);
    assert(s_pull_refresh.root_event == NULL);
    assert(s_pull_refresh.content_event == NULL);
    assert(lv_obj_is_clickable(page.root) == root_was_clickable);
    assert(s_pull_refresh.hint != NULL);
    assert(lv_obj_has_flag(s_pull_refresh.hint, LV_OBJ_FLAG_HIDDEN));
    app_ui_pull_refresh_resume(&s_pull_refresh);
    assert(s_pull_refresh.root_event != NULL);
    assert(s_pull_refresh.content_event != NULL);
    assert(lv_obj_is_clickable(page.root));
    return ESP_OK;
}

static esp_err_t _pull_refresh_stray_tap_on_ui(void *arg)
{
    pull_refresh_tap_result_t *result = arg;
    result->anim_before = host_lv_generic_animation_start_count();
    (void)host_lv_touch_press(184, 300);
    (void)host_lv_touch_release(184, 300);
    result->anim_after = host_lv_generic_animation_start_count();
    result->offset = s_pull_refresh.offset;
    result->refreshing = s_pull_refresh.refreshing;
    return ESP_OK;
}

static esp_err_t _pull_refresh_pause_on_ui(void *arg)
{
    size_t *timers_before = arg;
    const bool root_was_clickable = s_pull_refresh.root_was_clickable;
    *timers_before = host_lv_live_timer_count();
    assert(s_pull_refresh.timeout != NULL);
    assert(s_pull_refresh.root_event != NULL);
    assert(s_pull_refresh.content_event != NULL);
    app_ui_pull_refresh_pause(&s_pull_refresh);
    assert(s_pull_refresh.timeout == NULL);
    assert(s_pull_refresh.root_event == NULL);
    assert(s_pull_refresh.content_event == NULL);
    assert(lv_obj_is_clickable(s_pull_refresh.root) == root_was_clickable);
    assert(host_lv_live_timer_count() + 1U == *timers_before);
    assert(!s_pull_refresh.refreshing);
    assert(s_pull_refresh.offset == 0);
    assert(lv_obj_has_flag(s_pull_refresh.hint, LV_OBJ_FLAG_HIDDEN));
    return ESP_OK;
}

static esp_err_t _pull_refresh_resume_on_ui(void *arg)
{
    (void)arg;
    app_ui_pull_refresh_resume(&s_pull_refresh);
    assert(s_pull_refresh.root_event != NULL);
    assert(s_pull_refresh.content_event != NULL);
    assert(lv_obj_is_clickable(s_pull_refresh.root));
    return ESP_OK;
}

static esp_err_t _pull_refresh_resumed_drag_on_ui(void *arg)
{
    bool *handled = arg;
    *handled = host_lv_touch_press(184, 300);
    return ESP_OK;
}

static esp_err_t _pull_refresh_finish_on_ui(void *arg)
{
    (void)arg;
    app_ui_pull_refresh_set_refreshing(&s_pull_refresh, false);
    if (s_pull_refresh.root != NULL)
    {
        lv_obj_delete(s_pull_refresh.root);
    }
    app_ui_pull_refresh_detach(&s_pull_refresh);
    return ESP_OK;
}

static void _test_pull_refresh_hold(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_pull_refresh_attach_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    /* Drag past the trigger and release: the page holds open and the refresh
     * callback fires exactly once. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 300));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 360));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 420));
    assert(s_pull_refresh.armed);
    assert(s_pull_refresh.offset == 56);
    assert(!lv_obj_has_flag(s_pull_refresh.hint, LV_OBJ_FLAG_HIDDEN));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 420));
    assert(s_pull_refresh.refreshing);
    assert(s_pull_refresh.offset == 56);
    assert(s_pull_refresh_fired == 1U);

    /* A stray tap during the hold must not collapse it or start a new pull. */
    pull_refresh_tap_result_t tap;
    assert(app_manager_ui_call(_pull_refresh_stray_tap_on_ui, &tap,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(tap.refreshing);
    assert(tap.offset == 56);
    assert(tap.anim_after == tap.anim_before);

    /* PAUSE drops the foreground timer and hold; RESUME restores the gesture. */
    size_t timers_before_pause = 0U;
    assert(app_manager_ui_call(_pull_refresh_pause_on_ui, &timers_before_pause,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_pull_refresh_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    bool resumed_press_handled = false;
    assert(app_manager_ui_call(_pull_refresh_resumed_drag_on_ui,
                               &resumed_press_handled, UI_TIMEOUT_MS) == ESP_OK);
    assert(resumed_press_handled);
    assert(_touch(TOUCH_ACTION_MOVE, 184, 360));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 420));
    assert(s_pull_refresh.armed);
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 420));
    assert(s_pull_refresh.refreshing);
    assert(s_pull_refresh_fired == 2U);

    /* Completion closes the hold and animates the page back to rest. */
    assert(app_manager_ui_call(_pull_refresh_finish_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!s_pull_refresh.refreshing);
}

static esp_err_t _control_center_init_on_ui(void *arg)
{
    (void)arg;
    return app_manager_control_center_init(lv_display_get_default(),
                                           host_lv_pointer_indev());
}

static esp_err_t _control_center_deinit_on_ui(void *arg)
{
    (void)arg;
    return app_manager_control_center_deinit();
}

typedef struct cc_show_twice_result
{
    esp_err_t first;
    esp_err_t second;
    bool visible_after_first;
    bool visible_after_second;
} cc_show_twice_result_t;

static esp_err_t _cc_show_twice_on_ui(void *arg)
{
    cc_show_twice_result_t *result = arg;
    result->first = app_manager_control_center_show();
    result->visible_after_first = app_manager_control_center_is_visible();
    result->second = app_manager_control_center_show();
    result->visible_after_second = app_manager_control_center_is_visible();
    return ESP_OK;
}

/* Opening settles into CC_STATE_VISIBLE only when the entrance animation
 * completes, and the surface ignores taps before that. */
static esp_err_t _cc_show_settled_on_ui(void *arg)
{
    (void)arg;
    const esp_err_t result = app_manager_control_center_show();
    host_lv_complete_generic_animations();
    return result;
}

static esp_err_t _control_center_hide_on_ui(void *arg)
{
    (void)arg;
    return app_manager_control_center_hide();
}

static esp_err_t _cc_show_on_ui(void *arg)
{
    (void)arg;
    return app_manager_control_center_show();
}

static esp_err_t MT_TEST_MAYBE_UNUSED _cc_fail_object_after_on_ui(void *arg)
{
    const unsigned *successful_creations = arg;
    assert(successful_creations != NULL);
    host_lv_snapshot_fail_object_creation_after(*successful_creations);
    return ESP_OK;
}

typedef struct cc_system_text_query
{
    const char *text;
    bool found;
    const lv_obj_t *object;
    lv_obj_t *parent;
} cc_system_text_query_t;

static esp_err_t _query_cc_system_text_on_ui(void *arg)
{
    cc_system_text_query_t *query = arg;
    host_lv_system_object_snapshot_t snapshot = {0};
    query->found = host_lv_system_label_snapshot(query->text, &snapshot);
    query->object = query->found ? snapshot.object : NULL;
    query->parent = query->found ? lv_obj_get_parent(snapshot.object) : NULL;
    return ESP_OK;
}

static bool _cc_system_has_text(const char *text)
{
    cc_system_text_query_t query = {.text = text};
    assert(app_manager_ui_call(_query_cc_system_text_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    return query.found;
}

static const lv_obj_t *_cc_system_text_object(const char *text)
{
    cc_system_text_query_t query = {.text = text};
    assert(app_manager_ui_call(_query_cc_system_text_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
    return query.object;
}

static void _assert_passive_children(lv_obj_t *row)
{
    for (uint32_t index = 0; index < lv_obj_get_child_count(row); ++index)
    {
        lv_obj_t *child = lv_obj_get_child(row, (int32_t)index);
        assert(!lv_obj_is_clickable(child));
        _assert_passive_children(child);
    }
}

static esp_err_t _cc_summary_on_ui(void *arg)
{
    host_lv_system_object_snapshot_t snapshot = {0};
    assert(host_lv_system_label_snapshot(arg, &snapshot));
    lv_obj_t *row = (lv_obj_t *)snapshot.object;
    while (row != NULL && !lv_obj_is_clickable(row))
    {
        row = lv_obj_get_parent(row);
    }
    assert(row != NULL);
    _assert_passive_children(row);
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _assert_cc_summary(const char *title)
{
    assert(app_manager_ui_call(_cc_summary_on_ui, (void *)title, UI_TIMEOUT_MS) == ESP_OK);
}

static esp_err_t _cc_system_object_count_on_ui(void *arg)
{
    size_t *count = arg;
    *count = host_lv_system_object_count();
    return ESP_OK;
}

static size_t _cc_system_object_count(void)
{
    size_t count = 0U;
    assert(app_manager_ui_call(_cc_system_object_count_on_ui, &count,
                               UI_TIMEOUT_MS) == ESP_OK);
    return count;
}

#if defined(MT_PRODUCT_HAS_MUSIC_APP)
#define CC_CARD_ORDER_MAX 3U

typedef struct cc_card_order_query
{
    const char *app_ids[CC_CARD_ORDER_MAX];
    size_t app_id_count;
    bool found;
    bool ordered;
    uint32_t control_index;
    uint32_t section_index;
    uint32_t actions_index;
    uint32_t card_indices[CC_CARD_ORDER_MAX];
    uint32_t child_count;
} cc_card_order_query_t;

static bool _cc_object_contains(const lv_obj_t *ancestor,
                                const lv_obj_t *object)
{
    for (const lv_obj_t *current = object; current != NULL;
            current = lv_obj_get_parent(current))
    {
        if (current == ancestor)
        {
            return true;
        }
    }
    return false;
}

static lv_obj_t *_cc_direct_child_under(lv_obj_t *ancestor, lv_obj_t *object)
{
    lv_obj_t *child = object;
    while (lv_obj_get_parent(child) != NULL &&
            lv_obj_get_parent(child) != ancestor)
    {
        child = lv_obj_get_parent(child);
    }
    return lv_obj_get_parent(child) == ancestor ? child : NULL;
}

static uint8_t _cc_brightness_percent(uint8_t raw)
{
    const uint8_t floor = 16U;
    if (raw <= floor)
    {
        return 0U;
    }
    const uint32_t span = 255U - floor;
    return (uint8_t)(((uint32_t)(raw - floor) * 100U + span / 2U) / span);
}

static esp_err_t _query_cc_card_order_on_ui(void *arg)
{
    cc_card_order_query_t *query = arg;
    if (query == NULL || query->app_id_count == 0U ||
            query->app_id_count > CC_CARD_ORDER_MAX)
    {
        return ESP_ERR_INVALID_ARG;
    }

    lv_obj_t *hosts[CC_CARD_ORDER_MAX] = {0};
    const size_t object_count = host_lv_system_object_count();
    for (size_t object_index = 0U; object_index < object_count; ++object_index)
    {
        host_lv_system_object_snapshot_t object;
        if (!host_lv_system_object_snapshot(object_index, &object) ||
                object.identity == NULL)
        {
            continue;
        }
        for (size_t card_index = 0U; card_index < query->app_id_count;
                ++card_index)
        {
            if (strcmp(object.identity, query->app_ids[card_index]) == 0)
            {
                hosts[card_index] = (lv_obj_t *)object.object;
            }
        }
    }
    for (size_t index = 0U; index < query->app_id_count; ++index)
    {
        if (hosts[index] == NULL)
        {
            return ESP_OK;
        }
    }

    char brightness_text[8];
    (void)snprintf(brightness_text, sizeof(brightness_text), "%u%%",
                   (unsigned)_cc_brightness_percent(
                       app_manager_screen_get_brightness()));
    host_lv_system_object_snapshot_t brightness_label;
    host_lv_system_object_snapshot_t action_label;
    if (!host_lv_system_label_snapshot(brightness_text, &brightness_label) ||
            !host_lv_system_label_snapshot("熄屏", &action_label))
    {
        return ESP_OK;
    }

    lv_obj_t *system_layer = lv_display_get_layer_sys(lv_display_get_default());
    lv_obj_t *root = _cc_direct_child_under(system_layer, hosts[0]);
    assert(root != NULL && lv_obj_get_style_bg_opa(root, LV_PART_MAIN) == LV_OPA_TRANSP);
    lv_obj_t *sheet = _cc_direct_child_under(root, hosts[0]);
    assert(sheet != NULL && lv_obj_get_style_bg_opa(sheet, LV_PART_MAIN) == LV_OPA_COVER);

    lv_obj_t *content = lv_obj_get_parent(hosts[0]);
    while (content != NULL &&
            !_cc_object_contains(content,
                                 (const lv_obj_t *)brightness_label.object))
    {
        content = lv_obj_get_parent(content);
    }
    if (content == NULL)
    {
        return ESP_OK;
    }

    lv_obj_t *cards = lv_obj_get_parent(hosts[0]);
    lv_obj_t *section = cards != NULL ? lv_obj_get_parent(cards) : NULL;
    lv_obj_t *control = _cc_direct_child_under(
                            content, (lv_obj_t *)brightness_label.object);
    lv_obj_t *actions = _cc_direct_child_under(
                            content, (lv_obj_t *)action_label.object);
    if (cards == NULL || section == NULL || control == NULL ||
            actions == NULL || _cc_direct_child_under(content, cards) != section)
    {
        return ESP_OK;
    }

    uint32_t previous_index = 0U;
    bool ordered = true;
    lv_obj_t *previous_host = NULL;
    for (size_t index = 0U; index < query->app_id_count; ++index)
    {
        if (hosts[index] == previous_host ||
                lv_obj_get_parent(hosts[index]) != cards)
        {
            return ESP_OK;
        }
        const uint32_t host_index = lv_obj_get_index(hosts[index]);
        if (index > 0U && host_index <= previous_index)
        {
            ordered = false;
        }
        query->card_indices[index] = host_index;
        previous_index = host_index;
        previous_host = hosts[index];
    }

    query->found = true;
    query->control_index = lv_obj_get_index(control);
    query->actions_index = lv_obj_get_index(actions);
    query->section_index = lv_obj_get_index(section);
    query->child_count = lv_obj_get_child_count(content);
    query->ordered = ordered &&
                     query->actions_index > query->control_index &&
                     query->section_index < query->control_index &&
                     query->actions_index + 1U == query->child_count;
    return ESP_OK;
}

static void _assert_cc_card_order(const char *const *app_ids, size_t count)
{
    assert(app_ids != NULL);
    assert(count > 0U);
    cc_card_order_query_t query = {.app_id_count = count};
    memcpy(query.app_ids, app_ids, count * sizeof(app_ids[0]));
    assert(app_manager_ui_call(_query_cc_card_order_on_ui, &query,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(query.found);
    assert(query.ordered);
}
#endif

static esp_err_t _cc_set_ops_on_ui(void *arg)
{
    app_manager_control_center_set_ops(arg);
    return ESP_OK;
}

static esp_err_t _cc_volume_get(uint8_t *percent)
{
    return audio_service_get_volume(percent);
}

static esp_err_t _cc_volume_set(uint8_t percent)
{
    return audio_service_set_volume(percent);
}

/* Storage belongs to audio_service, so the bridge only forwards the settle. */
static esp_err_t _cc_volume_set_persisted(uint8_t percent)
{
    return audio_service_set_volume_persisted(percent);
}

static esp_err_t _cc_wifi_get(app_manager_radio_state_t *state,
                              const char **ssid)
{
    if (state == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *state = APP_MANAGER_RADIO_OFF;
    if (ssid != NULL)
    {
        *ssid = NULL;
    }
    return ESP_OK;
}

static esp_err_t _cc_wifi_set(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

static void _step_cc_poll(void)
{
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
}

typedef struct cc_probe
{
    lv_obj_t *button;
    unsigned clicks;
} cc_probe_t;

static cc_probe_t s_cc_probe;

static void _cc_probe_event(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED)
    {
        s_cc_probe.clicks++;
    }
}

/* One wide page action covers both the system pull origin and the corners. */
static esp_err_t _cc_probe_create_on_ui(void *arg)
{
    (void)arg;
    const int32_t width = lv_display_get_horizontal_resolution(
                              lv_display_get_default());
    lv_obj_t *button = lv_button_create(lv_screen_active());
    if (button == NULL)
    {
        return ESP_ERR_NO_MEM;
    }
    lv_obj_set_pos(button, 24, 0);
    lv_obj_set_size(button, width - 48, 112);
    lv_obj_add_event_cb(button, _cc_probe_event, LV_EVENT_CLICKED, NULL);
    s_cc_probe.button = button;
    s_cc_probe.clicks = 0U;
    return ESP_OK;
}

static esp_err_t _cc_probe_delete_on_ui(void *arg)
{
    (void)arg;
    if (s_cc_probe.button != NULL)
    {
        lv_obj_delete(s_cc_probe.button);
        s_cc_probe.button = NULL;
    }
    return ESP_OK;
}

static void MT_TEST_MAYBE_UNUSED _test_control_center_band_and_entering_toggle(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_WEATHER, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));

    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_probe_create_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 8));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 8));
    assert(_touch(TOUCH_ACTION_PRESS, 314, 8));
    assert(_touch(TOUCH_ACTION_RELEASE, 314, 8));
    assert(s_cc_probe.clicks == 2U);

    /* Outside the top centre, below the edge, diagonally or short of the
     * trigger, the page keeps the gesture. */
    const lv_point_t starts[] = {{75, 8}, {292, 8}, {184, 24}, {184, 8}, {184, 8}};
    const lv_point_t ends[] = {{75, 82}, {292, 82}, {184, 92}, {260, 70}, {184, 55}};
    for (size_t index = 0; index < sizeof(starts) / sizeof(starts[0]); ++index)
    {
        assert(_touch(TOUCH_ACTION_PRESS, starts[index].x, starts[index].y));
        assert(_touch(TOUCH_ACTION_MOVE, ends[index].x, ends[index].y));
        assert(_touch(TOUCH_ACTION_RELEASE, ends[index].x, ends[index].y));
        assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
        assert(!app_manager_control_center_is_visible());
    }

    assert(_touch(TOUCH_ACTION_PRESS, 184, 23));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 36));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 71));
    assert(!app_manager_control_center_is_visible());
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 71));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());
    assert(s_cc_probe.clicks == 2U);
    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_probe_delete_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    /* A second show while the first slide-in is still running closes it. */
    cc_show_twice_result_t toggle = {0};
    assert(app_manager_ui_call(_cc_show_twice_on_ui, &toggle,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(toggle.first == ESP_OK);
    assert(toggle.visible_after_first);
    assert(toggle.second == ESP_OK);
    assert(!toggle.visible_after_second);

    /* Card descendants stay clickable even when their container is press
     * locked, so the foreground shield must reject both transition paths. */
    assert(app_manager_ui_call(_cc_show_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    const lv_obj_t *screen_off_label = _cc_system_text_object("熄屏");
    const size_t entering_objects = _cc_system_object_count();
    assert(_cc_system_has_text("熄屏"));
    assert(_try_tap_action("熄屏") == ESP_ERR_NOT_FOUND);
    _complete_animations();
    assert(app_manager_control_center_is_visible());
    assert(_cc_system_text_object("熄屏") == screen_off_label);
    assert(_cc_system_object_count() == entering_objects);
    _tap_action("熄屏");
    assert(app_manager_control_center_is_visible());
    assert(_cc_system_has_text("关闭屏幕"));
    _tap_action("立即熄屏");
    assert(!app_manager_control_center_is_visible());

    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());
    assert(app_manager_ui_call(_cc_show_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_try_tap_action("熄屏") == ESP_ERR_NOT_FOUND);
    _complete_animations();
    assert(!app_manager_control_center_is_visible());

    /* An edge swipe over an open Control Center closes only that surface;
     * it must not submit a page BACK behind the overlay. */
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(!app_manager_control_center_is_visible());
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));

    /* A page-owned modal sheet is below the system surface. With the Control
     * Center visible, the edge gesture must close the Control Center instead
     * of being declined by the page sheet. */
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());
    assert(app_manager_ui_call(_create_screen_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(!app_manager_control_center_is_visible());
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    assert(app_manager_ui_call(_delete_screen_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    /* A Sys-layer modal (the charging barrier) is above the system surface
     * and must own the edge press instead of dismissing the Control Center. */
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());
    assert(app_manager_ui_call(_create_sys_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(app_manager_control_center_is_visible());
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));
    assert(app_manager_ui_call(_delete_sys_modal_probe_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, 80, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, 80, 220));
    assert(!app_manager_control_center_is_visible());
    assert(_wait_for_active(APP_MANAGER_ID_WEATHER));

    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void _assert_no_sliders(void)
{
    size_t count = 0U;
    assert(app_manager_ui_call(_cc_slider_count_on_ui, &count, UI_TIMEOUT_MS) == ESP_OK);
    assert(count == 0U);
}

static void _level_drag(int32_t dx, int32_t dy)
{
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 184 + dx, 280 + dy));
    assert(_touch(TOUCH_ACTION_RELEASE, 184 + dx, 280 + dy));
}

static void _level_back(void)
{
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(!_cc_system_has_text("左右滑动"));
}

static void _test_control_center_volume_row(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    const app_manager_control_center_ops_t ops =
    {
        .get_volume = _cc_volume_get,
        .set_volume = _cc_volume_set,
        .set_volume_persisted = _cc_volume_set_persisted,
        .get_mute = audio_service_get_mute,
        .set_mute = audio_service_set_mute,
    };
    assert(app_manager_ui_call(_cc_set_ops_on_ui, (void *)&ops,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());

    _assert_no_sliders();
    assert(audio_service_set_volume(60U) == ESP_OK);
    assert(audio_service_set_mute(false) == ESP_OK);
    host_nv_clear_volume();
    _step_cc_poll();
    assert(_cc_system_has_text("60%"));
    const unsigned sets = host_audio_set_volume_count();
    /* A horizontal swipe can start and finish inside the same summary row. */
    cc_system_text_query_t summary = {.text = "60%"};
    assert(app_manager_ui_call(_query_cc_system_text_on_ui, &summary, UI_TIMEOUT_MS) == ESP_OK);
    assert(summary.parent != NULL && _touch_object(summary.parent, 204, 116));
    assert(_touch(TOUCH_ACTION_MOVE, 320, 116));
    assert(_touch(TOUCH_ACTION_RELEASE, 320, 116));
    assert(!_cc_system_has_text("左右滑动"));
    assert(_cc_system_has_text("亮度"));
    assert(host_audio_set_volume_count() == sets);
    _tap_action("音量");
    assert(_cc_system_has_text("左右滑动"));
    assert(!_cc_system_has_text("亮度"));

    /* No absolute jump on press, even far from the initial value. */
    assert(_touch(TOUCH_ACTION_PRESS, 60, 280));
    assert(_touch(TOUCH_ACTION_RELEASE, 60, 280));
    _level_drag(4, 1);
    _level_drag(1, 64);
    _level_drag(-30, -30);
    assert(host_audio_set_volume_count() == sets);
    assert(!host_nv_volume_present());

    /* The first movement previews immediately. Subsequent events within one
     * throttle window only change the label. The release commits once. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 202, 280));
    assert(host_audio_volume() == 61U && _cc_system_has_text("61%"));
    assert(_touch(TOUCH_ACTION_MOVE, 226, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 250, 280));
    assert(_cc_system_has_text("65%"));
    assert(host_audio_set_volume_count() == sets + 1U);
    assert(!host_nv_volume_present());
    assert(_touch(TOUCH_ACTION_RELEASE, 250, 280));
    assert(host_audio_volume() == 65U);
    assert(host_audio_set_volume_count() == sets + 2U);
    assert(host_nv_volume() == 65U && host_nv_volume_set_count() == 1U);
    assert(_cc_system_has_text("左右滑动"));

    /* A longer movement moves faster. Returning to the start, resetting the
     * device, or leaving the pad restores the original preview. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 44, 280));
    assert(host_audio_volume() < 40U);
    _step_cc_poll();
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(host_audio_volume() == 64U);
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 280));
    assert(host_audio_volume() == 65U);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(_touch(TOUCH_ACTION_RESET, 0, 0));
    assert(host_audio_volume() == 65U);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 202, 280));
    assert(_touch(TOUCH_ACTION_RELEASE, 202, 120));
    assert(host_audio_volume() == 65U);
    assert(host_nv_volume_set_count() == 1U);

    /* An input reset also observes a new device value between polls. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(audio_service_set_volume(76U) == ESP_OK);
    assert(_touch(TOUCH_ACTION_RESET, 0, 0));
    assert(host_audio_volume() == 76U && _cc_system_has_text("76%"));
    assert(host_nv_volume_set_count() == 1U);

    /* A physical shortcut wins even if the finger has not lifted yet. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(audio_service_set_volume(90U) == ESP_OK);
    assert(_touch(TOUCH_ACTION_RELEASE, 166, 280));
    assert(host_audio_volume() == 90U && _cc_system_has_text("90%"));
    assert(host_nv_volume_set_count() == 1U);
    host_audio_fail_next_volume();
    _level_drag(18, 0);
    assert(_cc_system_has_text("预览失败，请重试"));
    assert(host_audio_volume() == 90U && host_nv_volume_set_count() == 1U);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    host_audio_fail_next_volume();
    assert(_touch(TOUCH_ACTION_RELEASE, 166, 280));
    assert(_cc_system_has_text("提交失败，请重新调节"));
    assert(host_audio_volume() == 90U && host_nv_volume_set_count() == 1U);

    host_audio_fail_after_volume();
    _level_drag(18, 0);
    _step_cc_poll();
    assert(_cc_system_has_text("预览失败，请重试"));
    assert(host_audio_volume() == 90U && _cc_system_has_text("90%"));
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    host_audio_fail_after_volume();
    assert(_touch(TOUCH_ACTION_RELEASE, 130, 280));
    _step_cc_poll();
    assert(_cc_system_has_text("提交失败，请重新调节"));
    assert(host_audio_volume() == 90U && host_nv_volume_set_count() == 1U);

    /* Losing the path while dragging must not adopt the preview on reconnect. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(host_audio_volume() == 89U);
    host_audio_set_available(false);
    _step_cc_poll();
    assert(_touch(TOUCH_ACTION_RELEASE, 166, 120));
    host_audio_set_available(true);
    _step_cc_poll();
    assert(host_audio_volume() == 90U && _cc_system_has_text("90%"));
    assert(host_nv_volume_set_count() == 1U);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    host_audio_set_available(false);
    _step_cc_poll();
    assert(_touch(TOUCH_ACTION_RELEASE, 166, 120));
    assert(_cc_system_has_text("音频不可用"));
    _level_back();
    assert(app_manager_control_center_is_visible());
    assert(_cc_system_has_text("--"));
    assert(_cc_system_has_text("不可用"));
    assert(_try_tap_action("音量") == ESP_ERR_NOT_FOUND);
    assert(_try_tap_action("不可用") == ESP_ERR_NOT_FOUND);
    host_audio_set_available(true);
    _step_cc_poll();
    assert(host_audio_volume() == 90U);
    assert(_cc_system_has_text("90%"));

    _tap_action("静音");
    bool muted = true;
    assert(audio_service_get_mute(&muted) == ESP_OK && !muted);
    host_audio_fail_next_mute();
    _tap_action("开启静音");
    _step_cc_poll();
    assert(_cc_system_has_text("切换失败，请重试"));
    assert(_cc_system_has_text("未静音"));
    _tap_action("开启静音");
    assert(audio_service_get_mute(&muted) == ESP_OK && muted);
    _level_back();
    assert(_cc_system_has_text("已静音"));
    _tap_action("音量");
    _level_drag(-18, 0);
    assert(host_nv_volume() == 89U && host_nv_volume_set_count() == 2U);
    assert(audio_service_get_mute(&muted) == ESP_OK && muted);
    _level_back();
    _tap_action("已静音");
    _tap_action("取消静音");
    assert(audio_service_get_mute(&muted) == ESP_OK && !muted);
    _level_back();

    /* Cancellation preserves the exact raw brightness, including a value
     * between two percentage steps. */
    const uint8_t raw = app_manager_screen_get_brightness();
    const unsigned writes = host_brightness_commits();
    _tap_action("亮度");
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(host_panel_brightness() < raw);
    assert(app_manager_screen_get_brightness() == raw);
    assert(_touch(TOUCH_ACTION_RESET, 0, 0));
    assert(host_panel_brightness() == raw && host_brightness_commits() == writes);
    _level_drag(-18, 0);
    assert(host_brightness_commits() == writes + 1U);
    assert(app_manager_screen_brightness_percent(host_panel_brightness()) + 1U ==
           app_manager_screen_brightness_percent(raw));
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 142, 280));
    assert(app_manager_screen_set_brightness(raw) == ESP_OK);
    assert(_touch(TOUCH_ACTION_RESET, 0, 0));
    assert(host_panel_brightness() == raw && host_brightness_commits() == writes + 2U);
    /* A key can change the panel before NVS publishes the new level. Neither
     * a reset nor a release may turn the old drag into a competing write. */
    for (unsigned pass = 0U; pass < 2U; ++pass)
    {
        const uint8_t level = pass == 0U ? 231U : 128U;
        assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
        assert(_touch(TOUCH_ACTION_MOVE, 142, 280));
        assert(host_panel_brightness() < app_manager_screen_get_brightness());
        host_brightness_begin_external(level);
        assert(_touch(pass == 0U ? TOUCH_ACTION_RESET : TOUCH_ACTION_RELEASE, 142, 280));
        assert(host_panel_brightness() == level);
        assert(host_brightness_commits() == writes + 3U + pass);
        host_brightness_finish_external();
        _step_cc_poll();
        assert(_cc_system_has_text(pass == 0U ? "90%" : "47%"));
    }
    _level_back();
    _tap_action("音量");
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 166, 280));
    assert(host_audio_volume() == 88U);
    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    (void)_touch(TOUCH_ACTION_RELEASE, 166, 280);
    assert(host_audio_volume() == 89U && host_nv_volume_set_count() == 2U);

    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _tap_action("音量");
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 202, 280));
    assert(host_audio_volume() == 90U);
    host_volume_shortcut(80U);
    host_volume_shortcut(90U);
    assert(_touch(TOUCH_ACTION_RELEASE, 202, 120));
    assert(host_audio_volume() == 90U && host_nv_volume() == 90U);
    assert(_cc_system_has_text("数值已更新"));
    _level_back();

    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}

/* A volume bridge missing either half must not build the row at all, and the
 * card has to shrink by exactly one level row plus its gap. */
static void _test_control_center_volume_row_hidden(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    const app_manager_control_center_ops_t ops =
    {
        .get_volume = _cc_volume_get,
    };
    assert(app_manager_ui_call(_cc_set_ops_on_ui, (void *)&ops,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());

    _assert_no_sliders();
    assert(_cc_system_has_text("亮度"));
    assert(!_cc_system_has_text("音量"));

    /* The surface is one full-height scroll page. Missing optional controls
     * change its content height, not the viewport height. */
    int32_t height = 0;
    assert(app_manager_ui_call(_cc_card_height_on_ui, &height, UI_TIMEOUT_MS) == ESP_OK);
    assert(height == 448 - 8 - 52);
    assert(!_cc_system_has_text("静音"));

    /* A write-only bridge must not build the row either: the surface needs both
     * halves, so this layout is identical to the missing-bridge one. */
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    const app_manager_control_center_ops_t write_only =
    {
        .set_volume = _cc_volume_set,
    };
    assert(app_manager_ui_call(_cc_set_ops_on_ui, (void *)&write_only,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    _assert_no_sliders();
    assert(!_cc_system_has_text("音量"));
    int32_t write_only_height = 0;
    assert(app_manager_ui_call(_cc_card_height_on_ui, &write_only_height, UI_TIMEOUT_MS) == ESP_OK);
    assert(write_only_height == height);

    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}

typedef struct cc_page_snapshot
{
    host_lv_system_object_snapshot_t object;
    int32_t scroll_y;
    int32_t scroll_bottom;
    bool found;
} cc_page_snapshot_t;

static esp_err_t _cc_page_snapshot_on_ui(void *arg)
{
    cc_page_snapshot_t *snapshot = arg;
    snapshot->found = host_lv_sys_layer_page_snapshot(
                          &snapshot->object, &snapshot->scroll_y,
                          &snapshot->scroll_bottom);
    return ESP_OK;
}

static cc_page_snapshot_t _cc_page_snapshot(void)
{
    cc_page_snapshot_t snapshot = {0};
    assert(app_manager_ui_call(_cc_page_snapshot_on_ui, &snapshot,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(snapshot.found);
    return snapshot;
}

static void _test_control_center_page_gestures(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    const app_manager_control_center_ops_t ops =
    {
        .get_wifi = _cc_wifi_get,
        .set_wifi = _cc_wifi_set,
        .get_volume = _cc_volume_get,
        .set_volume = _cc_volume_set,
        .set_volume_persisted = _cc_volume_set_persisted,
    };
    assert(app_manager_ui_call(_cc_set_ops_on_ui, (void *)&ops,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_is_visible());

    const cc_page_snapshot_t initial = _cc_page_snapshot();
    assert(initial.object.width == 368 - 2 * 8);
    assert(initial.object.height == 448 - 8 - 52);
    assert(initial.scroll_y == 0);
    assert(initial.scroll_bottom == 0);
    assert((initial.object.flags & LV_OBJ_FLAG_SCROLLABLE) == 0U);
    assert(_touch(TOUCH_ACTION_PRESS, 184, 424));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 424));
    assert(!app_manager_control_center_is_visible());
    _complete_animations();
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

#if defined(MT_PRODUCT_HAS_CLOCK_APP)
    /* A single compact timer fits above the controls. Two rows overflow. */
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    _step_cc_poll();
    assert(_cc_system_has_text("倒计时"));
    assert(_cc_page_snapshot().scroll_bottom == 0);
    assert(!_cc_system_has_text(LV_SYMBOL_DOWN));
    assert(_touch(TOUCH_ACTION_PRESS, 184, 424));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 424));
    _complete_animations();
    assert(!app_manager_control_center_is_visible());

    assert(timer_service_stopwatch_start() == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("秒表"));
    assert(_cc_system_has_text(LV_SYMBOL_DOWN));
    assert(_cc_page_snapshot().scroll_bottom > 0);

    /* A drag over a normal system control must reach the sole page scroller
     * rather than opening a nested scroll surface. */
    assert(_touch_object((lv_obj_t *)initial.object.object, 184, 300));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 240));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 240));
    const cc_page_snapshot_t after_control_drag = _cc_page_snapshot();
    assert(after_control_drag.object.object == initial.object.object);
    assert(after_control_drag.scroll_y > initial.scroll_y);
    assert(app_manager_control_center_is_visible());
    assert(_cc_system_has_text(LV_SYMBOL_UP));
#endif

    /* Reopening resets the long page before the dedicated strip checks. */
    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    _complete_animations();
    assert(!app_manager_control_center_is_visible());
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_page_snapshot().scroll_y == 0);

    /* Short pull on the transparent strip rebounds to the visible surface. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 424));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 414));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 414));
    assert(app_manager_control_center_is_visible());
    _complete_animations();
    assert(app_manager_control_center_is_visible());

    /* A deliberate strip drag owns the sheet directly and closes it. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 424));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 350));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 350));
    assert(!app_manager_control_center_is_visible());
    _complete_animations();

    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
#if defined(MT_PRODUCT_HAS_CLOCK_APP)
    const cc_page_snapshot_t scroll_start = _cc_page_snapshot();
    assert(scroll_start.scroll_bottom > 0);
    assert(_touch_object((lv_obj_t *)scroll_start.object.object, 184, 360));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 60));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 60));
    assert(_cc_page_snapshot().scroll_y > 0);
    assert(app_manager_control_center_is_visible());
#endif
    const cc_page_snapshot_t reached_bottom = _cc_page_snapshot();
    assert(reached_bottom.scroll_bottom == 0);

    /* Once already at the hard bottom, one fresh upward gesture has no page
     * range left and is the explicit dismissal signal. */
    assert(_touch_object((lv_obj_t *)reached_bottom.object.object, 184, 340));
    assert(_touch(TOUCH_ACTION_MOVE, 184, 280));
    assert(_touch(TOUCH_ACTION_RELEASE, 184, 280));
    assert(!app_manager_control_center_is_visible());
    _complete_animations();
#if defined(MT_PRODUCT_HAS_CLOCK_APP)
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(timer_service_countdown_reset() == ESP_OK);
#endif

    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}

#if defined(MT_PRODUCT_HAS_MUSIC_APP) && defined(MT_PRODUCT_HAS_CLOCK_APP)
/* Force the first provider in a rebuilt card set to fail. The second provider
 * must still mount. The failed slot is retried without rebuilding the healthy
 * card, so the Clock tree remains address-stable while Music recovers. */
static void _test_control_center_failed_card_mount(void)
{
    host_music_reset();
    host_music_seed_success();
    host_music_set_player_state(MUSIC_PLAYBACK_PLAYING,
                                MUSIC_SERVICE_FAILURE_NONE);
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("测试曲目 1"));

    /* Adding the Clock provider changes the active set and triggers a rebuild.
     * The Music host is allocated first, then its provider card creation fails. */
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    const unsigned one_successful_creation = 1U;
    assert(app_manager_ui_call(_cc_fail_object_after_on_ui,
                               (void *)&one_successful_creation,
                               UI_TIMEOUT_MS) == ESP_OK);
    _step_cc_poll();
    assert(!_cc_system_has_text("测试曲目 1"));
    assert(_cc_system_has_text("倒计时"));
    const lv_obj_t *countdown_title = _cc_system_text_object("倒计时");
    const size_t stable_objects = _cc_system_object_count();

    /* The next poll reaches the retry deadline. Music remounts in its original
     * slot while the already-mounted Clock tree is retained. */
    _step_cc_poll();
    assert(_cc_system_has_text("测试曲目 1"));
    assert(_cc_system_text_object("倒计时") == countdown_title);
    assert(_cc_system_object_count() > stable_objects);

    /* Once the failed slot has recovered, later polls refresh both cards in
     * place rather than rebuilding either host. */
    const lv_obj_t *music_title = _cc_system_text_object("测试曲目 1");
    const size_t recovered_objects = _cc_system_object_count();
    _step_cc_poll();
    assert(_cc_system_text_object("测试曲目 1") == music_title);
    assert(_cc_system_text_object("倒计时") == countdown_title);
    assert(_cc_system_object_count() == recovered_objects);
    static const char *const card_ids[] =
    {
        APP_MANAGER_ID_MUSIC,
        APP_MANAGER_ID_CLOCK,
    };
    _assert_cc_card_order(card_ids,
                          sizeof(card_ids) / sizeof(card_ids[0]));

    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(timer_service_countdown_reset() == ESP_OK);
    host_music_reset();
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_CLOCK_APP)
/* Each summary opens one timer without changing either timer. */
static void _test_control_center_clock_card(void)
{
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(timer_service_focus_reset() == ESP_OK);
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    assert(timer_service_stopwatch_start() == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("倒计时"));
    assert(_cc_system_has_text("秒表"));

    timer_service_snapshot_t snapshot;
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.countdown_state == TIMER_SERVICE_RUNNING);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_RUNNING);

    /* Simulate a transient timer-service outage after mount. The card must
     * stay mounted and show its unavailable state; after recovery both timer
     * rows must return without rebuilding the host. */
    assert(timer_service_deinit() == ESP_OK);
    _step_cc_poll();
    assert(_cc_system_has_text("计时服务不可用"));
    const timer_service_config_t timer_config =
    {
        .monotonic_time_us = esp_timer_get_time,
    };
    assert(timer_service_init(&timer_config) == ESP_OK);
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    assert(timer_service_stopwatch_start() == ESP_OK);
    _step_cc_poll();
    assert(_cc_system_has_text("倒计时"));
    assert(_cc_system_has_text("秒表"));

    /* The stopwatch row opens its own page while the countdown keeps running. */
    _tap_action("秒表");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "stopwatch"));
    _complete_animations();

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    _assert_cc_summary("倒计时");
    _tap_action("倒计时");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "countdown"));
    _complete_animations();
    _tap_action(LV_SYMBOL_PAUSE);
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.countdown_state == TIMER_SERVICE_PAUSED);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_RUNNING);

    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _tap_action("秒表");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "stopwatch"));
    _complete_animations();
    _tap_action(LV_SYMBOL_PAUSE);
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.countdown_state == TIMER_SERVICE_PAUSED);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_PAUSED);

    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_CLOCK_APP)
static void _test_control_center_clock_focus_card(void)
{
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(timer_service_focus_reset() == ESP_OK);
    assert(timer_service_stopwatch_start() == ESP_OK);
    assert(timer_service_focus_start(25U * 60000U, 5U * 60000U) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("秒表"));
    assert(_cc_system_has_text("专注"));
    assert(_cc_system_has_text("进行中 · 第 1 轮"));

    timer_service_snapshot_t snapshot;
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_RUNNING);
    assert(snapshot.focus_state == TIMER_SERVICE_RUNNING);

    _assert_cc_summary("专注");
    _tap_action("秒表");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "stopwatch"));
    _complete_animations();
    _tap_action(LV_SYMBOL_PAUSE);
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_PAUSED);
    assert(snapshot.focus_state == TIMER_SERVICE_RUNNING);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    _tap_action("专注");
    assert(_wait_for_page_active(APP_MANAGER_ID_CLOCK, "focus"));
    _complete_animations();
    _tap_action(LV_SYMBOL_PAUSE);
    assert(timer_service_get_snapshot(&snapshot) == ESP_OK);
    assert(snapshot.stopwatch_state == TIMER_SERVICE_PAUSED);
    assert(snapshot.focus_state == TIMER_SERVICE_PAUSED);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("已暂停 · 第 1 轮"));

    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(timer_service_focus_reset() == ESP_OK);
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_RECORDER_APP)
static void _test_control_center_recorder_card(void)
{
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(timer_service_stopwatch_reset() == ESP_OK);
    assert(timer_service_focus_reset() == ESP_OK);
    host_recorder_reset();
    host_recorder_seed_recording(42U * 1000U);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    /* The card is mounted before the entrance transition, but its button is
     * unreachable until the foreground shield stands down. */
    assert(app_manager_ui_call(_cc_show_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_try_tap_action("语音备忘录") == ESP_ERR_NOT_FOUND);
    _complete_animations();
    assert(app_manager_control_center_is_visible());
    assert(_cc_system_has_text("语音备忘录"));
    assert(_cc_system_has_text("录音中"));

    /* The mounted card must retain its host and render an unavailable state
     * across a transient snapshot-read failure, then recover in place. */
    host_recorder_set_available(false);
    _step_cc_poll();
    assert(_cc_system_has_text("语音备忘录"));
    assert(_cc_system_has_text("录音服务不可用"));
    host_recorder_set_available(true);
    _step_cc_poll();
    assert(_cc_system_has_text("录音中"));

    const unsigned pause_count = host_recorder_pause_count();
    _assert_cc_summary("语音备忘录");
    _tap_action("语音备忘录");
    assert(_wait_for_page_active(APP_MANAGER_ID_RECORDER, "root"));
    _complete_animations();
    assert(!app_manager_control_center_is_visible());
    assert(host_recorder_pause_count() == pause_count);
    host_recorder_fail_next_command(ESP_ERR_INVALID_STATE);
    _tap_action(LV_SYMBOL_PAUSE);
    assert(host_recorder_pause_count() == pause_count + 1U);
    assert(_ui_has_text(MT_PRODUCT_INTERNAL_STORAGE ? "内置存储或音频不可用" : "存储卡或音频不可用"));
    assert(!_ui_has_text("处理中"));
    _tap_action(LV_SYMBOL_PAUSE);
    assert(host_recorder_pause_count() == pause_count + 2U);
    assert(_ui_has_text("处理中"));
    assert(_try_tap_action(LV_SYMBOL_PAUSE) == ESP_ERR_NOT_FOUND);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("正在处理"));
    host_recorder_complete_operation(RECORDER_SERVICE_PAUSED, 43U * 1000U);
    _step_cc_poll();
    assert(_cc_system_has_text("已暂停"));
    _assert_cc_summary("语音备忘录");

    assert(app_manager_ui_call(_cc_show_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_try_tap_action("语音备忘录") == ESP_ERR_NOT_FOUND);
    _complete_animations();
    assert(!app_manager_control_center_is_visible());
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_cc_system_has_text("已暂停"));
    _tap_action("语音备忘录");
    _complete_animations();
    _step_cc_poll();
    const unsigned resume_count = host_recorder_resume_count();
    _tap_action(LV_SYMBOL_PLAY);
    assert(host_recorder_resume_count() == resume_count + 1U);
    assert(_ui_has_text("处理中"));
    host_recorder_complete_operation(RECORDER_SERVICE_RECORDING, 44U * 1000U);
    _step_cc_poll();
    assert(_ui_has_text("录音中"));
    assert(_ui_has_text("停止并保存"));
    const unsigned stop_count = host_recorder_stop_count();
    _tap_action(LV_SYMBOL_STOP);
    assert(host_recorder_stop_count() == stop_count + 1U);
    assert(_ui_has_text("处理中"));
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    host_recorder_complete_operation(RECORDER_SERVICE_IDLE, 0U);
    _step_cc_poll();
    assert(!_cc_system_has_text("语音备忘录"));
    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    host_recorder_reset();
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_MUSIC_APP) && defined(MT_PRODUCT_HAS_CLOCK_APP) && \
    defined(MT_PRODUCT_HAS_RECORDER_APP)
static void _test_control_center_card_provider_order(void)
{
    host_music_reset();
    host_music_seed_success();
    host_music_set_player_state(MUSIC_PLAYBACK_PLAYING,
                                MUSIC_SERVICE_FAILURE_NONE);
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    host_recorder_reset();
    host_recorder_seed_recording(42U * 1000U);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    static const char *const card_ids[] =
    {
        APP_MANAGER_ID_MUSIC,
        APP_MANAGER_ID_CLOCK,
        APP_MANAGER_ID_RECORDER,
    };
    _assert_cc_card_order(card_ids,
                          sizeof(card_ids) / sizeof(card_ids[0]));

    /* All three summaries precede the settings. Opening the third one does
     * not need an initial scroll or a nested action. */
    const char *recorder_title = "语音备忘录";
    assert(_cc_page_snapshot().scroll_y == 0);
    assert(_cc_page_snapshot().scroll_bottom > 0);
    _assert_cc_summary("测试曲目 1");
    _tap_action(recorder_title);
    assert(_wait_for_page_active(APP_MANAGER_ID_RECORDER, "root"));
    assert(!app_manager_control_center_is_visible());
    assert(_ui_has_text("播放库"));

    host_music_reset();
    host_recorder_reset();
    assert(timer_service_countdown_reset() == ESP_OK);
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_MUSIC_APP)
static void _finish_music_card_with_full_mailbox(void *arg)
{
    (void)arg;
    assert(app_manager_is_transitioning());
    esp_err_t result;
    do
    {
        result = app_manager_ui_post(_noop_callback, NULL);
    }
    while (result == ESP_OK);
    assert(result == ESP_ERR_NO_MEM);
    app_manager_navigation_finish_transition();
    assert(!app_manager_is_transitioning());
    assert(!app_manager_is_page_present(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_START));
}

static esp_err_t _open_music_card_with_pressure_on_ui(void *arg)
{
    (void)arg;
    _tap_action("测试曲目 1");
    return app_manager_ui_post(_finish_music_card_with_full_mailbox, NULL);
}

static esp_err_t _open_music_card_then_start_on_ui(void *arg)
{
    (void)arg;
    _tap_action("测试曲目 1");
    const app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_MUSIC,
        .page_id = MUSIC_PAGE_START,
        .transition = { .effect = APP_MANAGER_TRANSITION_NONE },
    };
    return app_manager_navigate_async(&request, NULL, NULL);
}

static void _assert_music_player_back_to_home(void)
{
    assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_PLAYER));
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    app_manager_page_stack_t stack;
    assert(app_manager_get_page_stack(APP_MANAGER_ID_MUSIC, &stack) == ESP_OK);
    assert(stack.page_count == 1U);
    assert(strcmp(stack.page_ids[0], MUSIC_PAGE_PLAYER) == 0);
    _complete_animations();
    assert(_touch(TOUCH_ACTION_PRESS, 0, 220));
    assert(_touch(TOUCH_ACTION_MOVE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_touch(TOUCH_ACTION_RELEASE, GESTURE_TRIGGER_DISTANCE, 220));
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_get_page_stack(APP_MANAGER_ID_MUSIC, &stack) ==
           ESP_ERR_NOT_FOUND);
}

static void _assert_music_card_from_login(bool open_qr)
{
    assert(music_service_logout() == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_MUSIC,
                     MUSIC_PAGE_LOGIN_METHOD) == ESP_OK);
    if (open_qr)
    {
        _tap_action("QQ 扫码登录");
        assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_LOGIN));
        assert(_wait_for_music_lease(HOST_MUSIC_RESOURCE_QR, 1U));
        _click_back();
        assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC,
                                     MUSIC_PAGE_LOGIN_METHOD));
        _tap_action("QQ 扫码登录");
        assert(_wait_for_page_active(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_LOGIN));
        assert(_wait_for_music_lease(HOST_MUSIC_RESOURCE_QR, 1U));
    }
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) == ESP_OK);
    assert(app_manager_is_page_present(APP_MANAGER_ID_MUSIC,
                                       MUSIC_PAGE_LOGIN_METHOD));
    assert(app_manager_is_page_present(APP_MANAGER_ID_MUSIC,
                                       MUSIC_PAGE_LOGIN) == open_qr);
    _assert_music_no_leases();
    host_music_reset();
    host_music_seed_success();
    host_music_set_player_state(MUSIC_PLAYBACK_PLAYING,
                                MUSIC_SERVICE_FAILURE_NONE);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    _tap_action("测试曲目 1");
    _assert_music_player_back_to_home();
}

static void _test_control_center_app_card(void)
{
    host_music_reset();
    host_music_seed_success();
    host_music_set_player_state(MUSIC_PLAYBACK_PLAYING,
                                MUSIC_SERVICE_FAILURE_NONE);
    assert(timer_service_countdown_start(10U * 60000U) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(_ui_visible_text_count("测试曲目 1") == 0U);
    const size_t countdown_texts = _ui_visible_text_count("倒计时");
    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    /* The Music and Clock cards are service-owned, so they appear without the
     * corresponding App Page being mounted. The countdown time advances while
     * the surface opens, so assert its state rather than an exact second. */
    assert(_ui_has_text("测试曲目 1"));
    assert(_ui_has_text("正在播放 · 测试歌手"));
    assert(_ui_has_text("0:42"));
    assert(_ui_visible_text_count("倒计时") > countdown_texts);
    assert(_ui_has_text("进行中"));
    static const char *const card_ids[] =
    {
        APP_MANAGER_ID_MUSIC,
        APP_MANAGER_ID_CLOCK,
    };
    _assert_cc_card_order(card_ids,
                          sizeof(card_ids) / sizeof(card_ids[0]));
    int32_t height = 0;
    assert(app_manager_ui_call(_cc_card_height_on_ui, &height, UI_TIMEOUT_MS) == ESP_OK);
    assert(height == 448 - 8 - 52);

    /* A mounted card must survive a transient snapshot-read failure and show
     * its unavailable state instead of being unmounted. It must then recover
     * in place once the service answers again. */
    host_music_set_status_read_error(true);
    _step_cc_poll();
    assert(_ui_has_text("测试曲目 1"));
    assert(_ui_has_text("音乐服务不可用"));
    host_music_set_status_read_error(false);
    _step_cc_poll();
    assert(_ui_has_text("测试曲目 1"));
    assert(_ui_has_text("正在播放 · 测试歌手"));
    assert(_ui_has_text("0:42"));

    app_manager_page_stack_t stack;
    assert(app_manager_get_page_stack(APP_MANAGER_ID_MUSIC, &stack) ==
           ESP_ERR_NOT_FOUND);
    _tap_action("测试曲目 1");
    _assert_music_player_back_to_home();

    assert(music_service_set_network_ready(false) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MUSIC, NULL) == ESP_OK);
    assert(app_page_is_actived(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_START));
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) == ESP_OK);
    assert(app_manager_is_page_present(APP_MANAGER_ID_MUSIC, MUSIC_PAGE_START));
    host_music_reset();
    host_music_seed_success();
    host_music_set_player_state(MUSIC_PLAYBACK_PLAYING, MUSIC_SERVICE_FAILURE_NONE);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_open_music_card_with_pressure_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    _assert_music_player_back_to_home();

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MUSIC, NULL) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_open_music_card_then_start_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    _assert_music_player_back_to_home();

    _assert_music_card_from_login(false);
    _assert_music_card_from_login(true);

    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("测试曲目 1"));

    /* A service-owned card disappears on the next poll when its source is no
     * longer active, without waiting for the surface to close. */
    host_music_set_player_state(MUSIC_PLAYBACK_IDLE,
                                MUSIC_SERVICE_FAILURE_NONE);
    _step_cc_poll();
    assert(!_ui_has_text("测试曲目 1"));
    assert(_ui_visible_text_count("倒计时") > countdown_texts);

    /* Closing the surface destroys the remaining card trees. */
    assert(app_manager_ui_call(_control_center_hide_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(!_ui_has_text("测试曲目 1"));

    assert(timer_service_countdown_reset() == ESP_OK);
    host_music_reset();
    assert(app_manager_control_center_is_enabled());
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}
#endif

static void _test_standby_capability_ui(void)
{
    /* Screen-off-only product: no standby section in Settings. */
    host_pm_set_standby_supported(false);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("显示与电源");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "display"));
    assert(_ui_has_text("自动熄屏"));
    assert(!_ui_has_text("熄屏后待机"));
    assert(!_ui_has_text("抬腕亮屏") && !_ui_has_text("翻转熄屏"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));

    /* A standby-capable product still exposes the full section. */
    host_pm_set_standby_supported(true);
    host_motion_set_supported(true);
    _click_action("显示与电源");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "display"));
    assert(_ui_has_text("熄屏后待机"));
    assert(_ui_has_text("抬腕亮屏") && _ui_has_text("翻转熄屏"));
    bool raise, flip;
    _click_action("翻转熄屏");
    assert(app_manager_motion_get(&raise, &flip) == ESP_OK && raise && flip);
    _click_action("抬腕亮屏");
    assert(app_manager_motion_get(&raise, &flip) == ESP_OK && !raise && flip);
    _click_back();
    host_motion_set_supported(false);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    /* Control center: only screen-off exists without standby capability. */
    host_pm_set_standby_supported(false);
    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("熄屏"));
    assert(!_ui_has_text("待机"));
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);

    host_pm_set_standby_supported(true);
    assert(app_manager_control_center_set_enabled(true) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_cc_show_settled_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("熄屏"));
    assert(_ui_has_text("待机"));
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_control_center_set_enabled(false) == ESP_OK);
}

static void test_settings_battery(void)
{
    char root[] = "/tmp/mt-battery-XXXXXX";
    assert(mkdtemp(root) != NULL);
    assert(app_storage_init(root) == ESP_OK);
    assert(battery_service_init() == ESP_OK);
    const power_service_snapshot_t sample =
    {
        .valid = true,
        .info = {.battery_voltage_mv = 3800, .battery_percent = 18, .is_discharging = true},
    };
    host_power_set_snapshot(&sample);
    battery_service_observe(&sample);
    battery_service_observe(&sample);
    assert(battery_service_saving());
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    _click_action("电池");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery"));
    assert(_ui_has_text("18%") && _ui_has_text("自动开启"));
    assert(host_power_battery_active());
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(!host_power_battery_active());
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_power_battery_active());
    _click_action("省电模式");
    assert(!battery_service_saving() && _ui_has_text("本次暂停"));
    _click_action("详情");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery-data"));
    assert(host_power_battery_active() && _ui_has_text("3.800 V"));
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery"));
    _click_action("电池用量");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery-usage"));
    assert(!host_power_battery_active() && _ui_has_text("应用前台时长"));
    _click_action("7 天");
    assert(_ui_has_text("近 7 天合计"));
    battery_usage_t usage;
    assert(battery_service_usage(BATTERY_TODAY, &usage) == ESP_OK);
    assert(usage.app_count == 1 && strcmp(usage.apps[0].id, APP_MANAGER_ID_SETTINGS) == 0);
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery"));
    _click_action("省电与提醒");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "battery-options"));
    assert(!host_power_battery_active());
    _click_action("开启电量");
    _click_action("15%");
    _click_action("记录应用时长");
    assert(_ui_has_text("关闭并清除"));
    _click_action("取消");
    _click_action("清除用量记录");
    _click_action("取消");
    assert(battery_service_usage(BATTERY_TODAY, &usage) == ESP_OK && usage.selected.samples == 2);
    _click_action("清除用量记录");
    _click_action("清除记录");
    assert(battery_service_usage(BATTERY_TODAY, &usage) == ESP_OK && !usage.selected.samples);
    battery_status_t status;
    assert(battery_service_status(&status) == ESP_OK && status.prefs.track_apps &&
           status.prefs.threshold == 15 && !status.save_failed && !status.save_pending);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!host_power_battery_active());
    assert(battery_service_deinit() == ESP_OK);
    assert(battery_service_init() == ESP_OK);
    assert(battery_service_status(&status) == ESP_OK && status.prefs.threshold == 15);
    assert(battery_service_usage(BATTERY_TODAY, &usage) == ESP_OK && !usage.selected.samples);
    assert(battery_service_deinit() == ESP_OK);
    assert(battery_service_reset_preferences() == ESP_OK);
    host_power_set_snapshot(NULL);
    assert(app_storage_remove("battery", "usage") == ESP_OK);
    assert(app_storage_deinit() == ESP_OK);
    char directory[64];
    snprintf(directory, sizeof(directory), "%s/battery", root);
    assert(rmdir(directory) == 0);
    assert(rmdir(root) == 0);
}

static void _test_settings_haptics(void)
{
    host_haptics_set_supported(true);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("声音与触感");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "sound"));
    assert(_ui_has_text("触感反馈") && _ui_has_text("触感强度"));
    bool enabled;
    uint8_t strength;
    assert(app_manager_haptics_get(&enabled, &strength) == ESP_OK && enabled && strength == 2U);
    const unsigned count = host_haptics_count();
    _click_action("强");
    assert(host_haptics_count() == count + 1U);
    _click_action("触感反馈");
    assert(app_manager_haptics_get(&enabled, &strength) == ESP_OK && !enabled && strength == 3U);
    app_manager_haptics_play(APP_MANAGER_HAPTIC_ALERT);
    assert(host_haptics_count() == count + 1U);
    _click_action("触感反馈");
    assert(app_manager_haptics_get(&enabled, &strength) == ESP_OK && enabled && strength == 3U);
    assert(host_haptics_count() == count + 2U);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    host_haptics_set_supported(false);
}

/* Standalone settings detail returns to its source without opening the overview. */
static void _test_settings_sound_page_volume(void)
{
    const app_manager_control_center_ops_t ops =
    {
        .get_volume = _cc_volume_get,
        .set_volume = _cc_volume_set,
        .set_volume_persisted = _cc_volume_set_persisted,
    };
    assert(app_manager_ui_call(_cc_set_ops_on_ui, (void *)&ops, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_control_center_init_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(audio_service_set_volume(60U) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("声音");
    assert(_wait_for_text("扬声器静音"));
    _complete_animations();
    _assert_no_sliders();
    host_nv_clear_volume();
    _tap_action("音量");
    assert(_wait_for_text("左右滑动"));
    assert(!app_manager_control_center_is_visible());
    assert(!host_nv_volume_present());
    _level_drag(-18, 0);
    assert(host_audio_volume() == 59U && host_nv_volume() == 59U);
    _level_drag(-18, 0);
    assert(host_audio_volume() == 58U && host_nv_volume_set_count() == 2U);
    /* The standalone editor also recovers a preview after the entire
     * system surface closes. The idle timer stops once recovery finishes. */
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 202, 280));
    assert(host_audio_volume() == 59U);
    host_audio_set_available(false);
    assert(_touch(TOUCH_ACTION_RELEASE, 202, 120));
    _level_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "sound"));
    const size_t recovering = _lv_resource_counts().timers;
    _step_cc_poll();
    assert(_lv_resource_counts().timers == recovering);
    host_audio_set_available(true);
    _step_cc_poll();
    assert(_lv_resource_counts().timers + 1U == recovering);
    assert(host_audio_volume() == 58U && host_nv_volume_set_count() == 2U);
    _step_cc_poll();
    assert(_ui_has_text("58%"));

    bool muted = true;
    _click_action("扬声器静音");
    assert(audio_service_get_mute(&muted) == ESP_OK && !muted);
    _click_action("开启静音");
    assert(audio_service_get_mute(&muted) == ESP_OK && muted);
    _step_cc_poll();
    assert(_ui_has_text("已静音"));
    _click_action("音量");
    assert(_wait_for_text("左右滑动"));
    _level_drag(18, 0);
    assert(audio_service_get_mute(&muted) == ESP_OK && muted);
    assert(host_audio_volume() == 59U && host_nv_volume_set_count() == 3U);
    _level_back();
    _click_back();
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(_ui_has_text("静音"));
    _click_action("声音");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "sound"));
    assert(_ui_has_text("已静音"));
    _click_action("扬声器静音");
    _click_action("取消静音");
    assert(audio_service_get_mute(&muted) == ESP_OK && !muted);
    assert(host_audio_volume() == 59U);

    /* A newer saved shortcut wins even if it matches the lost preview. */
    _tap_action("音量");
    assert(_wait_for_text("左右滑动"));
    assert(_touch(TOUCH_ACTION_PRESS, 184, 280));
    assert(_touch(TOUCH_ACTION_MOVE, 202, 280));
    assert(host_audio_volume() == 60U);
    host_audio_set_available(false);
    _step_cc_poll();
    assert(_touch(TOUCH_ACTION_RELEASE, 202, 120));
    _level_back();
    host_audio_set_available(true);
    host_volume_shortcut(50U);
    host_volume_shortcut(60U);
    _step_cc_poll();
    assert(host_audio_volume() == 60U && host_nv_volume() == 60U);
    assert(host_nv_volume_set_count() == 5U);

    host_audio_set_available(false);
    _step_cc_poll();
    assert(_ui_has_text("音频不可用"));
    assert(_try_tap_action("音量") == ESP_ERR_NOT_FOUND);
    host_audio_set_available(true);
    _complete_animations();
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_control_center_deinit_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
}

typedef struct textarea_input
{
    size_t index;
    const char *text;
} textarea_input_t;

static esp_err_t _set_textarea_on_ui(void *arg)
{
    const textarea_input_t *input = arg;
    return host_lv_set_visible_textarea_text(input->index, input->text) ?
           ESP_OK : ESP_ERR_NOT_FOUND;
}

static void _set_textarea(size_t index, const char *text)
{
    textarea_input_t input = {.index = index, .text = text};
    assert(app_manager_ui_call(_set_textarea_on_ui, &input, UI_TIMEOUT_MS) == ESP_OK);
}

static esp_err_t _toggle_wifi_on_ui(void *argument)
{
    return host_lv_toggle_visible_switch(*(bool *)argument) ? ESP_OK : ESP_FAIL;
}

static void _test_wifi_snapshot_recovery(void)
{
    host_connectivity_manager_reset();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("Wi-Fi");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "wifi"));
    _complete_animations();
    bool checked = false;
    assert(app_manager_ui_call(_toggle_wifi_on_ui, &checked, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text_with_timers("操作超时，请检查当前状态"));
    host_connectivity_manager_reset();
    assert(app_manager_ui_call(_toggle_wifi_on_ui, &checked, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    connectivity_manager_status_snapshot_t status =
    {
        .operation_id = host_connectivity_manager_current_operation(),
        .available = true, .operation_complete = true, .state = CONNECTIVITY_MANAGER_STATE_IDLE,
    };
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    ++status.operation_id;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text("已关闭"));
    checked = true;
    assert(app_manager_ui_call(_toggle_wifi_on_ui, &checked, UI_TIMEOUT_MS) == ESP_OK);
    status.operation_id = host_connectivity_manager_current_operation();
    status.wifi_enabled = true;
    status.saved_profile = true;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("未连接"));
    _click_action(LV_SYMBOL_REFRESH);
    connectivity_manager_scan_snapshot_t scan =
    {
        .operation_id = host_connectivity_manager_current_operation(), .running = true,
    };
    assert(scan.operation_id != 0U);
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    assert(_wait_for_text_with_timers("扫描超时，请重试"));
    assert(host_connectivity_manager_current_operation() == 0U);
    _click_action(LV_SYMBOL_REFRESH);
    scan.operation_id = host_connectivity_manager_current_operation();
    assert(scan.operation_id != 0U);
    scan.running = false;
    scan.record_count = 1U;
    memcpy(scan.records[0].ssid, "Home", sizeof("Home"));
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    assert(_wait_for_text("Home"));
    _click_action(LV_SYMBOL_REFRESH);
    scan.operation_id = host_connectivity_manager_current_operation();
    scan.record_count = 0U;
    scan.last_error = ESP_FAIL;
    assert(host_connectivity_manager_publish_scan(&scan) == ESP_OK);
    assert(_wait_for_text("扫描失败，显示上次结果"));
    assert(_ui_has_text("Home"));
    status.state = CONNECTIVITY_MANAGER_STATE_RETRY_WAIT;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_AUTHENTICATION;
    status.recovery_waiting = true;
    status.retry_delay_ms = 15000U;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("15 秒后重试"));
    assert(_ui_has_text("认证失败，请检查密码"));
    status.recovery_closing = true;
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("15 秒后自动关闭"));
    status.recovery_waiting = false;
    status.recovery_closing = false;
    status.state = CONNECTIVITY_MANAGER_STATE_IP_READY;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_NONE;
    status.profile_persisted = true;
    status.ipv4_address = UINT32_C(0x0100000a);
    memcpy(status.connected_ssid, "Home", sizeof("Home"));
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接"));
    assert(!_ui_has_text("认证失败，请检查密码"));
    assert(_ui_has_text("IP 地址  10.0.0.1"));
    status.profile_persisted = false;
    memcpy(status.ssid, "Office", sizeof("Office"));
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接，但未保存此网络"));
    status.saved_profile = false;
    status.ssid[0] = '\0';
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("已连接，但未保存此网络"));
    assert(_ui_has_text("IP 地址  10.0.0.1"));
    connectivity_manager_profile_snapshot_t profiles =
    {
        .count = 2U,
        .profiles = {{.ssid = "Home", .ssid_length = 4U}, {.ssid = "Office", .ssid_length = 6U}},
    };
    assert(host_connectivity_manager_publish_profiles(&profiles) == ESP_OK);
    assert(_wait_for_text("Office"));
    _click_action("Office");
    assert(_wait_for_text("连接"));
    _click_action("连接");
    assert(_wait_for_text("正在连接…"));
    status.operation_id = host_connectivity_manager_current_operation();
    status.saved_profile = true;
    status.profile_persisted = true;
    status.last_error = ESP_FAIL;
    status.failure = CONNECTIVITY_MANAGER_FAILURE_STORAGE;
    memcpy(status.ssid, "Home", sizeof("Home"));
    memcpy(status.connected_ssid, "Office", sizeof("Office"));
    assert(host_connectivity_manager_publish_status(&status) == ESP_OK);
    assert(_wait_for_text("已连接，但默认网络未更新"));
    assert(!_ui_has_text("已连接，但未保存此网络"));
    assert(_ui_has_text("已连接"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static void _test_wifi_forget_identity(void)
{
    host_connectivity_manager_reset();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    _click_action("Wi-Fi");
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "wifi"));
    connectivity_manager_profile_snapshot_t profiles =
    {
        .count = 2U,
        .profiles = {{.ssid = "Home", .ssid_length = 4U}, {.ssid = "Office", .ssid_length = 6U}},
    };
    assert(host_connectivity_manager_publish_profiles(&profiles) == ESP_OK);
    assert(_wait_for_text("Office"));
    _click_action("Office");
    assert(_wait_for_text("忘记此网络"));
    _click_action("忘记此网络");
    assert(_wait_for_text("删除已保存的网络“Office”？"));
    profiles.count = 1U;
    assert(host_connectivity_manager_publish_profiles(&profiles) == ESP_OK);
    _click_action("删除");
    assert(_wait_for_text("网络列表已变化，请重新选择"));
    assert(host_connectivity_manager_call_count(HOST_CONNECTIVITY_MANAGER_CALL_FORGET) == 0U);
    assert(host_connectivity_manager_call_count(HOST_CONNECTIVITY_MANAGER_CALL_FORGET_NETWORK) == 0U);
    _click_action("Home");
    assert(_wait_for_text("忘记此网络"));
    _click_action("忘记此网络");
    assert(_wait_for_text("删除已保存的网络“Home”？"));
    _click_action("删除");
    assert(_wait_for_text("正在删除…"));
    assert(host_connectivity_manager_call_count(HOST_CONNECTIVITY_MANAGER_CALL_FORGET_NETWORK) == 1U);
    const connectivity_manager_status_snapshot_t failed =
    {
        .operation_id = host_connectivity_manager_current_operation(),
        .operation_complete = true, .available = true, .wifi_enabled = true,
        .state = CONNECTIVITY_MANAGER_STATE_IDLE, .last_error = ESP_FAIL,
        .failure = CONNECTIVITY_MANAGER_FAILURE_STORAGE,
    };
    assert(host_connectivity_manager_publish_status(&failed) == ESP_OK);
    assert(_wait_for_text("删除失败，请重试"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

static esp_err_t _check_replaced_credentials(void *argument)
{
    (void)argument;
    return host_lv_visible_textarea_matches(0U, "Office") &&
           host_lv_visible_textarea_matches(1U, "") ? ESP_OK : ESP_FAIL;
}

static void _test_wifi_credentials_replacement(bool late_success)
{
    _set_textarea(0U, "Home");
    _set_textarea(1U, "password1");
    _click_action("连接");
    const connectivity_manager_operation_id_t old = host_connectivity_manager_current_operation();
    assert(old != 0U);
    host_connectivity_manager_block_cancel(true);
    const unsigned cancels = host_connectivity_manager_call_count(HOST_CONNECTIVITY_MANAGER_CALL_CANCEL);
    app_wifi_credentials_target_t target;
    assert(app_wifi_credentials_target_from_scan("Office", CONNECTIVITY_MANAGER_SECURITY_PERSONAL, &target));
    app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
        .app_id = APP_MANAGER_ID_SETTINGS,
        .page_id = "wifi-credentials",
        .has_arguments = true,
        .arguments =
        {
            .version = APP_MANAGER_TYPED_BLOB_VERSION,
            .type = APP_WIFI_CREDENTIALS_ARG_TYPE,
            .size = sizeof(target),
        },
    };
    memcpy(request.arguments.payload, &target, sizeof(target));
    assert(app_manager_navigate(&request, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_manager_ui_call(_check_replaced_credentials, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_connectivity_manager_current_operation() == old);
    assert(host_connectivity_manager_call_count(HOST_CONNECTIVITY_MANAGER_CALL_CANCEL) > cancels);
    if (late_success)
    {
        const connectivity_manager_status_snapshot_t terminal =
        {
            .operation_id = old, .operation_complete = true, .available = true,
            .state = CONNECTIVITY_MANAGER_STATE_IP_READY, .ipv4_address = 15U,
            .profile_persisted = true, .wifi_enabled = true, .connected_ssid = "Home",
        };
        assert(host_connectivity_manager_publish_status(&terminal) == ESP_OK);
        assert(app_manager_ui_call(_ui_barrier, NULL, UI_TIMEOUT_MS) == ESP_OK);
    }
    host_connectivity_manager_block_cancel(false);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_connectivity_manager_current_operation() == 0U);
    assert(app_page_is_actived(APP_MANAGER_ID_SETTINGS, "wifi-credentials"));
    assert(app_manager_ui_call(_check_replaced_credentials, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("连接"));
}

static esp_err_t _check_locked_credentials(void *arg)
{
    (void)arg;
    assert(host_lv_visible_textarea_matches(0U, "HomeNet"));
    assert(host_lv_visible_textarea_matches(1U, "password1"));
    assert(!host_lv_set_visible_textarea_text(0U, "Other"));
    assert(!host_lv_set_visible_textarea_text(1U, "password2"));
    assert(!host_lv_click_action(LV_SYMBOL_EYE_OPEN));
    assert(!host_lv_click_action("开放"));
    assert(!host_lv_click_action("加密"));
    return ESP_OK;
}

static void _test_app_wifi_credentials_page(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_SETTINGS));
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_SETTINGS,
                     "wifi-credentials") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "wifi-credentials"));
    _complete_animations();

    assert(_ui_has_text("连接网络"));
    assert(!_ui_has_text("完成"));

    /* Open networks hide the password row and expose the policy hint. */
    _click_action("开放");
    assert(_wait_for_text("开放网络，无需密码"));

    /* The page submits a valid open-network target through the manager. */
    _set_textarea(0U, "OpenNet");
    _click_action("连接");
    assert(_wait_for_text("连接中…"));

    assert(_try_tap_action("加密") == ESP_ERR_NOT_FOUND);
    host_connectivity_manager_block_cancel(true);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_ERR_NO_MEM);
    assert(_ui_has_text("正在取消…"));
    assert(_try_tap_action("加密") == ESP_ERR_NOT_FOUND);
    host_connectivity_manager_block_cancel(false);
    assert(_wait_for_text_with_timers("连接"));
    assert(host_connectivity_manager_current_operation() == 0U);
    _click_action("加密");
    assert(_ui_has_text("密码"));

    /* An empty SSID is rejected through the transient toast, and the page
     * still owns its stable layout without a status row. */
    _click_action("开放");
    assert(_wait_for_text("开放网络，无需密码"));
    _set_textarea(0U, "");
    _click_action("连接");
    assert(_wait_for_text("请输入网络名称"));

    /* A terminal success scrubs the password and returns to the Wi-Fi page. */
    _set_textarea(0U, "OpenNet");
    _click_action("连接");
    assert(_wait_for_text("连接中…"));
    const connectivity_manager_operation_id_t success_operation =
        host_connectivity_manager_current_operation();
    assert(success_operation != 0U);
    connectivity_manager_status_snapshot_t success_status =
    {
        .operation_id = success_operation,
        .state = CONNECTIVITY_MANAGER_STATE_IP_READY,
        .ipv4_address = UINT32_C(0x0100000a),
        .profile_persisted = true,
        .failure = CONNECTIVITY_MANAGER_FAILURE_NONE,
        .last_error = ESP_OK,
        .available = true,
        .radio_available = true,
        .wifi_enabled = true,
        .operation_complete = true,
    };
    assert(host_connectivity_manager_publish_status(&success_status) ==
           ESP_OK);
    assert(app_manager_ui_call(_step_lv_timers_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    for (unsigned attempt = 0U; attempt < 20U &&
            !app_page_is_actived(APP_MANAGER_ID_SETTINGS, "root"); ++attempt)
    {
        _complete_animations();
        _sleep_one_ms();
    }
    assert(app_page_is_actived(APP_MANAGER_ID_SETTINGS, "root"));

    /* Authentication failure restores the password field and keyboard. */
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_SETTINGS,
                     "wifi-credentials") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS,
                                 "wifi-credentials"));
    _complete_animations();
    _set_textarea(0U, "HomeNet");
    _set_textarea(1U, "password1");
    _click_action(LV_SYMBOL_EYE_OPEN);
    assert(_ui_has_text(LV_SYMBOL_EYE_CLOSE));
    _click_action("连接");
    assert(_wait_for_text("连接中…"));
    assert(_ui_has_text(LV_SYMBOL_EYE_OPEN));
    assert(app_manager_ui_call(_check_locked_credentials, NULL, UI_TIMEOUT_MS) == ESP_OK);
    host_connectivity_manager_block_cancel(true);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_ERR_NO_MEM);
    assert(app_manager_ui_call(_check_locked_credentials, NULL, UI_TIMEOUT_MS) == ESP_OK);
    host_connectivity_manager_block_cancel(false);
    assert(_wait_for_text_with_timers("连接"));
    _click_action("连接");
    assert(_wait_for_text("连接中…"));
    const connectivity_manager_operation_id_t failed_operation =
        host_connectivity_manager_current_operation();
    assert(failed_operation != 0U);
    connectivity_manager_status_snapshot_t failed_status =
    {
        .operation_id = failed_operation,
        .state = CONNECTIVITY_MANAGER_STATE_OFFLINE,
        .failure = CONNECTIVITY_MANAGER_FAILURE_AUTHENTICATION,
        .last_error = -1,
        .available = true,
        .radio_available = true,
        .wifi_enabled = true,
        .operation_complete = true,
    };
    assert(host_connectivity_manager_publish_status(&failed_status) ==
           ESP_OK);
    assert(_wait_for_text_with_timers("认证失败，请检查密码"));
    assert(_ui_has_text("密码"));

    _click_action("连接");
    assert(_wait_for_text("连接中…"));
    failed_status.operation_id = host_connectivity_manager_current_operation();
    failed_status.operation_canceled = true;
    failed_status.last_error = ESP_ERR_NOT_FINISHED;
    failed_status.failure = CONNECTIVITY_MANAGER_FAILURE_NONE;
    failed_status.state = CONNECTIVITY_MANAGER_STATE_IDLE;
    assert(host_connectivity_manager_publish_status(&failed_status) == ESP_OK);
    ++failed_status.operation_id;
    failed_status.operation_canceled = false;
    failed_status.last_error = ESP_OK;
    failed_status.wifi_enabled = false;
    assert(host_connectivity_manager_publish_status(&failed_status) == ESP_OK);
    assert(_wait_for_text("连接已取消"));

    /* A missing terminal event leaves the page flow pending until its own
     * timeout expires; it must report timeout and cancel the manager op. */
    _click_action("连接");
    assert(_wait_for_text("连接中…"));
    const connectivity_manager_operation_id_t timeout_operation =
        host_connectivity_manager_current_operation();
    assert(timeout_operation != 0U);
    assert(_wait_for_text_with_timers("连接超时"));
    assert(host_connectivity_manager_call_count(
               HOST_CONNECTIVITY_MANAGER_CALL_CANCEL) > 0U);

    _test_wifi_credentials_replacement(false);
    _test_wifi_credentials_replacement(true);

    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_SETTINGS, "root"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_SETTINGS, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
}

#if defined(MT_PRODUCT_HAS_ALBUM_APP)
static void _test_album_display_hold(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_ALBUM, "main") == ESP_OK);
    assert(_wait_for_page_active(APP_MANAGER_ID_ALBUM, "main"));
    assert(host_pm_display_hold_ms() == APP_MANAGER_PM_HOLD_UNTIL_RELEASE);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_pm_display_hold_ms() == 0U);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_pm_display_hold_ms() == APP_MANAGER_PM_HOLD_UNTIL_RELEASE);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_COMPASS_APP)
static void _test_compass_lifecycle(void)
{
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!host_magnetometer_active());
    assert(compass_app_persistence_reset() == ESP_OK);
    host_chore_reject_next();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_COMPASS));
    assert(_wait_for_text_with_timers("读取失败"));
    _click_action("重试读取");
    assert(_wait_for_text_with_timers("首次使用"));
    assert(host_magnetometer_active());
    _click_action("开始校准");
    assert(_wait_for_text_with_timers("有效样本 1 / 30"));
    assert(host_pm_display_hold_ms() == 60000U);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(host_pm_display_hold_ms() == 0U);
    assert(!host_magnetometer_active());
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(_wait_for_text_with_timers("首次使用"));
    assert(host_magnetometer_active());
    assert(host_pm_display_hold_ms() == 0U);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!host_magnetometer_active());

    const compass_profile_t profile =
    {
        .sensor = {{.strength_ut = 50.0F}, {.strength_ut = 50.0F}},
    };
    assert(compass_app_persistence_save(&profile) == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_COMPASS));
    assert(_wait_for_text_with_timers("磁北  ·  50 µT"));
    assert(_ui_has_text("北"));
    host_magnetometer_set_age_ms(1000U);
    assert(_wait_for_text_with_timers("读数已过期"));
    assert(!_ui_has_text("北"));
    host_magnetometer_set_age_ms(0U);
    assert(_wait_for_text_with_timers("磁北  ·  50 µT"));
    _click_action("校准");
    assert(host_pm_display_hold_ms() != 0U);
    _click_action("取消");
    assert(_wait_for_text_with_timers("磁北  ·  50 µT"));
    assert(host_pm_display_hold_ms() == 0U);
    _click_action("校准");
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!host_magnetometer_active());
    assert(host_pm_display_hold_ms() == 0U);
    compass_profile_t restored;
    assert(compass_app_persistence_load(&restored) == ESP_OK);
    assert(memcmp(&restored, &profile, sizeof(profile)) == 0);

    /* A late worker must release its own copy without touching the reused page. */
    host_chore_defer_next();
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_COMPASS));
    assert(_wait_for_text_with_timers("正在读取"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(!host_magnetometer_active());
    assert(compass_app_persistence_reset() == ESP_OK);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_COMPASS));
    assert(_wait_for_text_with_timers("首次使用"));
    assert(compass_app_persistence_save(&profile) == ESP_OK);
    assert(host_chore_complete_deferred());
    assert(!host_chore_complete_deferred());
    assert(_wait_for_text_with_timers("首次使用"));
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_COMPASS, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(compass_app_persistence_reset() == ESP_OK);
}
#endif

#if defined(MT_PRODUCT_HAS_CAMERA_APP)
static void _step_camera_preview(const char *mode, uint32_t frames, uint32_t period)
{
    assert(sim_camera_fake_set_mode(mode) == 0);
    host_lv_timer_step();
    sim_camera_fake_stats_t stats;
    sim_camera_fake_get_stats(&stats);
    assert(stats.active && stats.session_frames == frames);
    assert(stats.borrowed == (frames != 0U));
    assert(host_lv_active_timer_with_period(period));
}

static esp_err_t _check_camera_timing_on_ui(void *arg)
{
    (void)arg;
    const uint32_t next = SIM_MOSAICO ? 32U : 15U;
    const uint32_t retry = SIM_MOSAICO ? 4U : 15U;
    _step_camera_preview("starting", 0U, 15U);
    _step_camera_preview("normal", 1U, next);
    /* A late frame keeps the previous loan until a replacement arrives. */
    _step_camera_preview("starting", 1U, retry);
    _step_camera_preview("normal", 2U, next);
    return ESP_OK;
}

static void _test_camera_display_hold(void)
{
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_pm_display_hold_ms() == 0U);
    assert(sim_camera_fake_set_mode("starting") == 0);
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_CAMERA, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_CAMERA));
    assert(host_pm_display_hold_ms() == APP_MANAGER_PM_HOLD_UNTIL_RELEASE);

#if defined(MT_PRODUCT_HAS_ALBUM_APP)
    _test_album_display_hold();
    assert(_wait_for_page_active(APP_MANAGER_ID_CAMERA, "preview"));
#endif

    assert(app_manager_ui_call(_check_camera_timing_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(_ui_has_text("补光 关") == (SIM_MOSAICO != 0));
    assert(_ui_has_text("镜像 关") == (SIM_MOSAICO != 0));
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(host_pm_display_hold_ms() == 0U);
    sim_camera_fake_stats_t stats;
    sim_camera_fake_get_stats(&stats);
    assert(!stats.active && !stats.borrowed);
    assert(sim_camera_fake_set_mode("starting") == 0);
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(host_pm_display_hold_ms() == APP_MANAGER_PM_HOLD_UNTIL_RELEASE);
    assert(app_manager_ui_call(_check_camera_timing_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);

    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_CAMERA, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_pm_display_hold_ms() == 0U);
    sim_camera_fake_get_stats(&stats);
    assert(!stats.active && !stats.borrowed);
}
#endif

static void _test_remote_wallpaper(void)
{
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    bool active;
    char name[HOME_WALLPAPER_BYTES];
    assert(home_wallpaper_get(&active, name) == ESP_OK && !active);
    /* The host photo service rejects loads. A failed decode must keep Today. */
    assert(home_wallpaper_set("bad.jpg", 1, 1, 368, 448) == ESP_ERR_INVALID_STATE);
    assert(home_wallpaper_get(&active, name) == ESP_OK && !active);
    assert(_navigate(APP_MANAGER_NAV_OP_OPEN_PAGE, APP_MANAGER_ID_HOME, "styles") == ESP_OK);
    assert(home_wallpaper_set("", 0, 0, 368, 448) == ESP_ERR_INVALID_STATE);
    assert(_navigate(APP_MANAGER_NAV_OP_BACK, NULL, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));

    assert(home_wallpaper_set("", 0, 0, 368, 448) == ESP_OK);
    assert(home_wallpaper_get(&active, name) == ESP_OK && active && !name[0]);
    const lv_resource_counts_t photo = _lv_resource_counts();
    assert(photo.timers == 1U);
    _assert_event_slot_headroom(2U);
    assert(home_wallpaper_set("", 0, 0, 368, 448) == ESP_OK);
    assert(app_manager_ui_call(_screen_pause_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(home_wallpaper_set("", 0, 0, 368, 448) == ESP_OK);
    assert(!app_manager_is_actived(APP_MANAGER_ID_HOME));
    assert(app_manager_ui_call(_screen_resume_on_ui, NULL, UI_TIMEOUT_MS) == ESP_OK);
    assert(app_page_is_actived(APP_MANAGER_ID_HOME, "root"));
    const lv_resource_counts_t resumed = _lv_resource_counts();
    assert(resumed.objects == photo.objects && resumed.screens == photo.screens);
    assert(resumed.timers == photo.timers);
    _assert_event_slot_headroom(2U);

    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_MENU, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_MENU));
    assert(home_wallpaper_set("", 0, 0, 368, 448) == ESP_OK);
    assert(app_page_is_actived(APP_MANAGER_ID_MENU, "root"));
    _assert_event_slot_headroom(0U);
    assert(_navigate(APP_MANAGER_NAV_OP_EXIT, APP_MANAGER_ID_MENU, NULL) == ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(_lv_resource_counts().timers == photo.timers);
    _assert_event_slot_headroom(2U);
}

int main(void)
{
    _test_safe_padding();
    _initialize_stack();
#if defined(MT_FULL_PRODUCT_TEST)
    _test_first_run_setup();
    _test_real_app_navigation();
    _test_weather_page_screen_lifecycles();
    _test_home_resume_before_first_draw();
    _test_latest_power_backpressure();
    _test_charging_overlay_lifecycle();
    _test_latest_wifi_backpressure_and_reopen();
    _test_optional_services_unavailable();
    _test_music_page_screen_lifecycles();
    _assert_real_page_start_contract();
    _test_clock_redesign_interactions();
    _test_other_real_app_screen_lifecycles();
    _test_flybirds_failed_pause_keeps_ticking();
    _test_screen_pause_finishes_transition();
    _test_fifo_navigation_finishes_snapshot_transition();
    _test_home_screen_lifecycle();
    _test_setup_screen_lifecycle();
    _test_setup_scan();
    _test_system_edge_back_gesture();
    _test_system_task_switcher();
    _test_pull_refresh_hold();
    _test_control_center_band_and_entering_toggle();
#else
    assert(_navigate(APP_MANAGER_NAV_OP_RUN, APP_MANAGER_ID_HOME, NULL) ==
           ESP_OK);
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    _test_home_resume_before_first_draw();
    _test_latest_power_backpressure();
    _test_charging_overlay_lifecycle();
    _test_screen_pause_finishes_transition();
    _test_fifo_navigation_finishes_snapshot_transition();
    _test_home_screen_lifecycle();
    _test_pull_refresh_hold();
#endif
#if defined(MT_PRODUCT_HAS_ALBUM_APP)
    _test_album_display_hold();
    assert(_wait_for_active(APP_MANAGER_ID_HOME));
    assert(host_pm_display_hold_ms() == 0U);
#endif
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    _test_camera_display_hold();
#endif
#if defined(MT_PRODUCT_HAS_COMPASS_APP)
    _test_compass_lifecycle();
#endif
    _test_control_center_page_gestures();
    _test_bluetooth_service_unavailable();
    _test_control_center_volume_row();
    _test_control_center_volume_row_hidden();
#if defined(MT_PRODUCT_HAS_CLOCK_APP)
    _test_control_center_clock_card();
    _test_control_center_clock_focus_card();
#endif
#if defined(MT_PRODUCT_HAS_RECORDER_APP)
    _test_control_center_recorder_card();
#endif
#if defined(MT_PRODUCT_HAS_MUSIC_APP) && defined(MT_PRODUCT_HAS_CLOCK_APP)
    _test_control_center_failed_card_mount();
#endif
#if defined(MT_PRODUCT_HAS_MUSIC_APP) && defined(MT_PRODUCT_HAS_CLOCK_APP) && \
    defined(MT_PRODUCT_HAS_RECORDER_APP)
    _test_control_center_card_provider_order();
#endif
#if defined(MT_PRODUCT_HAS_MUSIC_APP)
    _test_control_center_app_card();
#endif
    _test_standby_capability_ui();
    test_settings_battery();
    _test_settings_haptics();
    _test_settings_sound_page_volume();
    _test_wifi_snapshot_recovery();
    _test_wifi_forget_identity();
    _test_app_wifi_credentials_page();
    _test_remote_wallpaper();

    assert(app_manager_back_gesture_shutdown_begin() == ESP_OK);
    assert(app_manager_navigation_deinit() == ESP_OK);
    assert(app_manager_lifecycle_shutdown_begin_and_wait() == ESP_OK);
    assert(app_manager_ui_call(_runtime_deinit_on_ui, NULL,
                               UI_TIMEOUT_MS) == ESP_OK);
    assert(timer_service_deinit() == ESP_OK);
    assert(onboarding_service_deinit() == ESP_OK);
    assert(!app_manager_back_gesture_is_enabled());
    assert(_lv_resource_counts().screens == 0U);
    assert(_system_gesture_snapshot().object_count == 0U);
    assert(_wait_for_dynamic_task_count(0U));
    app_manager_builtin_registry_reset();

    host_task_shutdown();
    assert(app_manager_mailbox_deinit() == ESP_OK);
    app_theme_deinit();
    puts("production cross-layer integration tests passed");
    return 0;
}
