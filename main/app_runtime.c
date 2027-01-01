#define DBG_TAG "app_runtime"
#include "mt_log.h"

#include "app_runtime.h"
#include "app_runtime_pm.h"
#include "app_runtime_power.h"
#include "app_runtime_feedback.h"
#include "app_runtime_control.h"
#include "app_product_config.h"

#include "app_manager.h"
#include "app_manager_config.h"
#include "apps_persistence.h"
#include "app_resources_generated.h"
#include "app_storage.h"
#include "audio_service.h"
#include "bsp_hal.h"
#include "chore_service.h"
#include "connectivity_manager.h"
#include "event_bus.h"
#include "fs_storage/fs_storage.h"
#include "imu_service.h"
#include "network_runtime.h"
#include "app_network.h"
#include "network_service.h"
#include "p4_radio_runtime.h"
#include "nv_storage.h"
#include "power_service.h"
#include "battery_service.h"
#include "app_runtime_battery.h"
#include "ble_runtime.h"
#include "ble_revoke_journal.h"
#include "device_link_file.h"
#include "device_link_service.h"
#include "factory_reset_service.h"
#include "file_service.h"
#include "home_wallpaper.h"
#include "sd_storage_service.h"
#include "system_pm.h"
#include "time_service.h"
#include "timer_service.h"
#include "recorder_service.h"
#include "onboarding_service.h"
#include "esp_timer.h"
#include "weather_service.h"
#include "music_service.h"
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    #include "camera_service.h"
#endif

#include "esp_heap_caps.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef enum
{
    APP_RUNTIME_STOPPED = 0,
    APP_RUNTIME_STARTING,
    APP_RUNTIME_READY,
    APP_RUNTIME_STOPPING,
    APP_RUNTIME_CLEANUP_PENDING,
} app_runtime_state_t;

typedef struct app_runtime_ownership
{
    bool nv_attempted;
    bool factory_reset_attempted;
    bool fs_attempted;
    bool app_storage_attempted;
    bool bsp_attempted;
    bool display_lease_acquired;
    bool time_attempted;
    bool weather_attempted;
    bool music_attempted;
    bool chore_attempted;
    bool battery_started;
    bool system_pm_attempted;
    bool system_pm_cancelable;
    bool app_manager_attempted;
    bool ui_dispatch_registered;
    bool wake_requester_registered;
    bool power_attempted;
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    bool camera_attempted;
#endif
    bool imu_attempted;
    bool audio_attempted;
    bool timer_attempted;
    bool recorder_attempted;
    bool file_attempted;
    bool file_handler_registered;
    bool onboarding_attempted;
    bool sd_attempted;
    bool network_started;
    bool connectivity_owned;
    event_bus_sub_handle_t connectivity_subscription;
    event_bus_sub_handle_t power_subscription;
    event_bus_sub_handle_t time_subscription;
    bool device_link_attempted;
    app_manager_ui_dispatch_fn ui_dispatch;
} app_runtime_ownership_t;

typedef struct app_runtime_start_context
{
    const app_product_config_t *product;
    bsp_capabilities_t capabilities;
    const bsp_screen_ops_t *screen;
    const bsp_display_port_t *display;
} app_runtime_start_context_t;

static atomic_int s_runtime_state = APP_RUNTIME_STOPPED;
static app_runtime_ownership_t s_ownership;
static const bsp_rtc_ops_t *s_runtime_rtc;
static const bsp_imu_ops_t *s_runtime_imu;
static const bsp_media_ops_t *s_runtime_media;
static bsp_display_lease_t s_display_lease;
static bool s_factory_reset_pending;

/* Reserve mailbox slots for page commands and synchronous UI calls. */
#define APP_RUNTIME_UI_DISPATCH_RESERVE 4U

static uint32_t _app_runtime_ui_dispatch_depth(void)
{
    uint32_t depth = CONFIG_APP_MANAGER_MAILBOX_CAPACITY;
    depth = depth > APP_RUNTIME_UI_DISPATCH_RESERVE ?
            depth - APP_RUNTIME_UI_DISPATCH_RESERVE : 1U;
    return depth < EVENT_BUS_MAX_PENDING_UI_BATCHES ?
           depth : EVENT_BUS_MAX_PENDING_UI_BATCHES;
}

static void _app_runtime_restart(void *context)
{
    (void)context;
    /* The reset journal is durable. Let the chore callback return before the
     * power worker waits for chores, recordings and media to quiesce. */
    const app_manager_power_ops_t power = app_runtime_power_get_ops();
    const esp_err_t result = power.request(APP_MANAGER_POWER_RESTART, 5000U);
    if (result != ESP_OK)
    {
        LOG_W("factory reset pending until next boot: %s", esp_err_to_name(result));
    }
}

static void _app_runtime_record_first_error(esp_err_t *first_error,
        esp_err_t result)
{
    if (*first_error == ESP_OK && result != ESP_OK)
    {
        *first_error = result;
    }
}

static void _app_runtime_connectivity_event(
    event_bus_msg_id_t msg_id, uint32_t sub_type,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)user_data;
    if (msg_id != CONNECTIVITY_MANAGER_MSG ||
            sub_type !=
            CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT ||
            payload == NULL ||
            payload_size != sizeof(connectivity_manager_status_snapshot_t))
    {
        return;
    }
    connectivity_manager_status_snapshot_t snapshot;
    memcpy(&snapshot, payload, sizeof(snapshot));
    app_network_wifi(snapshot.generation, snapshot.ipv4_address);
}

static void _app_runtime_time_event(
    event_bus_msg_id_t msg_id, uint32_t sub_type,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)user_data;
    if (msg_id != TIME_SERVICE_MSG ||
            sub_type != TIME_SERVICE_MSG_SUB_TYPE_QUALITY ||
            payload == NULL || payload_size != sizeof(time_service_quality_t))
    {
        return;
    }
    time_service_quality_t quality;
    memcpy(&quality, payload, sizeof(quality));
    app_network_clock_changed();
    battery_service_time_changed();
    if (s_ownership.weather_attempted)
    {
        const esp_err_t weather_result = weather_service_notify_time_changed();
        if (weather_result != ESP_OK &&
                weather_result != ESP_ERR_INVALID_STATE)
        {
            LOG_W("weather time update failed: %s",
                  esp_err_to_name(weather_result));
        }
    }
    if (!s_ownership.music_attempted)
    {
        return;
    }
    const esp_err_t result = music_service_set_time_ready(
                                 quality != TIME_SERVICE_QUALITY_INVALID);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
    {
        LOG_W("music time update failed: %s", esp_err_to_name(result));
    }
}

static void _app_runtime_power_event(
    event_bus_msg_id_t msg_id, uint32_t sub_type,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)user_data;
    if (msg_id != POWER_SERVICE_MSG ||
            sub_type != POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE ||
            payload == NULL || payload_size != sizeof(power_service_snapshot_t))
    {
        return;
    }

    power_service_snapshot_t snapshot;
    memcpy(&snapshot, payload, sizeof(snapshot));
    app_runtime_battery_forward(&snapshot);
}

static esp_err_t _app_runtime_rtc_alarm_configure(
    const time_service_alarm_config_t *config)
{
    if (config == NULL || s_runtime_rtc == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const bsp_rtc_alarm_config_t board_config =
    {
        .match_second = config->match_second,
        .second = config->second,
        .match_minute = config->match_minute,
        .minute = config->minute,
        .match_hour = config->match_hour,
        .hour = config->hour,
        .match_day = config->match_day,
        .day = config->day,
        .match_weekday = config->match_weekday,
        .weekday = config->weekday,
    };
    return s_runtime_rtc->alarm_configure(&board_config);
}

static esp_err_t _app_runtime_rtc_alarm_disable(void)
{
    return s_runtime_rtc == NULL ? ESP_ERR_INVALID_STATE :
           s_runtime_rtc->alarm_disable();
}

static esp_err_t _app_runtime_rtc_alarm_get_status(
    time_service_alarm_status_t *status)
{
    if (status == NULL || s_runtime_rtc == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    bsp_rtc_alarm_status_t board_status;
    esp_err_t result = s_runtime_rtc->alarm_get_status(&board_status);
    if (result == ESP_OK)
    {
        *status = (time_service_alarm_status_t)
        {
            .enabled = board_status.enabled,
            .pending = board_status.pending,
            .interrupt_active = false,
        };
    }
    return result;
}

static esp_err_t _app_runtime_rtc_alarm_clear(void)
{
    return s_runtime_rtc == NULL ? ESP_ERR_INVALID_STATE :
           s_runtime_rtc->alarm_clear();
}

static esp_err_t _app_runtime_rtc_alarm_poll_interrupt(bool *active)
{
    if (active == NULL || s_runtime_rtc == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return s_runtime_rtc->alarm_poll_interrupt(active);
}

static bool _app_runtime_imu_is_available(void)
{
    return s_runtime_imu != NULL && s_runtime_imu->is_available();
}

static esp_err_t _app_runtime_imu_configure(uint32_t sample_rate_hz)
{
    return s_runtime_imu == NULL ? ESP_ERR_INVALID_STATE :
           s_runtime_imu->configure(sample_rate_hz);
}

static esp_err_t _app_runtime_imu_read(imu_service_sample_t *sample)
{
    if (sample == NULL || s_runtime_imu == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    bsp_imu_sample_t board_sample = {0};
    esp_err_t result = s_runtime_imu->read(&board_sample);
    if (result != ESP_OK)
    {
        return result;
    }

    sample->acceleration_mps2.x = board_sample.accel_mps2[0];
    sample->acceleration_mps2.y = board_sample.accel_mps2[1];
    sample->acceleration_mps2.z = board_sample.accel_mps2[2];
    sample->angular_velocity_dps.x = board_sample.gyro_dps[0];
    sample->angular_velocity_dps.y = board_sample.gyro_dps[1];
    sample->angular_velocity_dps.z = board_sample.gyro_dps[2];
    sample->temperature_c = board_sample.temperature_c;
    sample->sensor_timestamp = board_sample.sensor_timestamp;
    sample->status_int = board_sample.status_int;
    sample->status0 = board_sample.status0;
    sample->status1 = board_sample.status1;
    sample->data_ready = board_sample.data_ready;
    sample->interrupt_active = board_sample.interrupt_active;
    sample->interrupt_level_valid = board_sample.interrupt_level_valid;
    return ESP_OK;
}

static esp_err_t _app_runtime_imu_set_enabled(bool enabled)
{
    return s_runtime_imu == NULL ? ESP_ERR_INVALID_STATE :
           s_runtime_imu->set_enabled(enabled);
}

static esp_err_t _app_runtime_imu_poll_interrupt(bool *active)
{
    if (active == NULL || s_runtime_imu == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return s_runtime_imu->get_interrupt_level(active);
}

static esp_err_t _app_runtime_media_mount(
    void *context, const sd_storage_service_config_t *config,
    sd_storage_service_mount_mode_t mode,
    void **out_handle)
{
    const bsp_media_ops_t *ops = context;
    if (ops == NULL || config == NULL || out_handle == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    const bsp_media_config_t board_config =
    {
        .mount_point = config->mount_path,
        .format_if_mount_failed =
        mode == SD_STORAGE_SERVICE_MOUNT_RECOVER_FORMAT,
        .max_files = config->max_files,
        .allocation_unit_size = config->allocation_unit_size,
    };
    *out_handle = (void *)ops;
    return ops->mount(&board_config);
}

static esp_err_t _app_runtime_media_unmount(void *context, void *handle)
{
    const bsp_media_ops_t *ops = context;
    if (ops == NULL || handle != ops)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return ops->unmount();
}

static bool _app_runtime_media_is_mounted(void *context, void *handle)
{
    const bsp_media_ops_t *ops = context;
    return ops != NULL && handle == ops && ops->is_mounted();
}

static esp_err_t _app_runtime_media_format(void *context, void *handle,
        const sd_storage_service_config_t *config)
{
    const bsp_media_ops_t *ops = context;
    if (ops == NULL || handle != ops || config == NULL || ops->format == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const bsp_media_config_t board_config =
    {
        .mount_point = config->mount_path,
        .format_if_mount_failed = false,
        .max_files = config->max_files,
        .allocation_unit_size = config->allocation_unit_size,
    };
    return ops->format(&board_config);
}

static esp_err_t _app_runtime_media_get_space(void *context, void *handle,
        uint64_t *total_bytes, uint64_t *free_bytes)
{
    const bsp_media_ops_t *ops = context;
    if (ops == NULL || handle != ops || ops->get_space == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return ops->get_space(total_bytes, free_bytes);
}

static bool _app_runtime_has_owned_resources(void)
{
    bool owned =                  s_ownership.nv_attempted ||
                                  s_ownership.factory_reset_attempted ||
                                  s_ownership.fs_attempted ||
                                  s_ownership.app_storage_attempted ||
                                  s_ownership.bsp_attempted || s_ownership.display_lease_acquired ||
                                  s_ownership.time_attempted ||
                                  s_ownership.weather_attempted ||
                                  s_ownership.music_attempted ||
                                  s_ownership.chore_attempted ||
                                  s_ownership.battery_started ||
                                  s_ownership.system_pm_attempted ||
                                  s_ownership.app_manager_attempted ||
                                  s_ownership.ui_dispatch_registered ||
                                  s_ownership.wake_requester_registered ||
                                  s_ownership.power_attempted ||
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
                                  s_ownership.camera_attempted ||
#endif
                                  s_ownership.imu_attempted ||
                                  s_ownership.audio_attempted || s_ownership.sd_attempted ||
                                  s_ownership.timer_attempted || s_ownership.recorder_attempted ||
                                  s_ownership.file_attempted ||
                                  s_ownership.onboarding_attempted ||
                                  s_ownership.network_started ||
                                  s_ownership.connectivity_owned ||
                                  s_ownership.connectivity_subscription !=
                                  EVENT_BUS_SUB_HANDLE_INVALID ||
                                  s_ownership.power_subscription !=
                                  EVENT_BUS_SUB_HANDLE_INVALID ||
                                  s_ownership.device_link_attempted;
    return owned;
}

static bool _app_runtime_required_apps_present(void)
{
    bool found[sizeof(s_mt_product_required_app_ids) /
               sizeof(s_mt_product_required_app_ids[0])] = {false};
    bool all_found = true;
    const app_manager_app_desc_t *app = app_manager_builtin_list_open();
    while (app != NULL)
    {
        for (size_t i = 0;
                i < sizeof(found) / sizeof(found[0]); ++i)
        {
            if (app->id != NULL &&
                    strcmp(app->id, s_mt_product_required_app_ids[i]) == 0)
            {
                found[i] = app->root_page_id != NULL;
            }
        }
        app = app_manager_builtin_list_get_next(app);
    }
    for (size_t i = 0; i < sizeof(found) / sizeof(found[0]); ++i)
    {
        if (!found[i])
        {
            all_found = false;
            break;
        }
    }
    return all_found;
}

static esp_err_t _app_runtime_unregister_wake_requester(void)
{
    esp_err_t result = event_bus_unregister_wake_requester(
                           app_manager_pm_notify_user_activity);
    if (result == ESP_OK || result == ESP_ERR_NOT_FOUND)
    {
        s_ownership.wake_requester_registered = false;
        result = ESP_OK;
    }
    return result;
}

static esp_err_t _app_runtime_unregister_ui_dispatch(void)
{
    esp_err_t result = event_bus_unregister_ui_dispatch(
                           s_ownership.ui_dispatch);
    if (result == ESP_OK || result == ESP_ERR_NOT_FOUND)
    {
        s_ownership.ui_dispatch_registered = false;
        s_ownership.ui_dispatch = NULL;
        result = ESP_OK;
    }
    return result;
}

static esp_err_t _app_runtime_stop_active_services(void)
{
    esp_err_t result = ESP_OK;
    /* A completed request can still be dispatching its wake callback. Join
     * the PM worker before releasing the timer, power or sensor services. */
    if (s_ownership.system_pm_cancelable)
    {
        result = system_pm_cancel_standby();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.system_pm_cancelable = false;
    }
    if (s_ownership.system_pm_attempted)
    {
        result = system_pm_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.system_pm_attempted = false;
    }
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    if (s_ownership.camera_attempted)
    {
        result = camera_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.camera_attempted = false;
        app_runtime_pm_set_camera_participant(false);
    }
#endif
    app_network_quiesce();
    if (s_ownership.time_subscription != EVENT_BUS_SUB_HANDLE_INVALID)
    {
        result = event_bus_unsubscribe_sync(s_ownership.time_subscription,
                                            1000U);
        if (result != ESP_OK && result != ESP_ERR_NOT_FOUND)
        {
            return result;
        }
        s_ownership.time_subscription = EVENT_BUS_SUB_HANDLE_INVALID;
    }
    /* The App Manager has closed its pairing pages. Stop the shared host
     * and its AVRCP worker before releasing the music and audio services. */
    if (s_ownership.device_link_attempted)
    {
        result = device_link_service_deinit(
                     DEVICE_LINK_SERVICE_WAIT_FOREVER);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.device_link_attempted = false;
        app_runtime_pm_set_device_link_participant(false);
    }
    if (s_ownership.music_attempted)
    {
        result = music_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.music_attempted = false;
    }
    if (s_ownership.weather_attempted)
    {
        result = weather_service_set_network_ready(false, 0U);
        if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
        {
            return result;
        }
        result = weather_service_deinit(WEATHER_SERVICE_WAIT_FOREVER);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.weather_attempted = false;
        app_runtime_pm_set_weather_participant(false);
    }
    if (s_ownership.timer_attempted)
    {
        result = timer_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.timer_attempted = false;
    }
    if (s_ownership.recorder_attempted)
    {
        result = recorder_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.recorder_attempted = false;
    }
    if (s_ownership.connectivity_owned)
    {
        result = connectivity_manager_deinit(
                     CONNECTIVITY_MANAGER_WAIT_FOREVER);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.connectivity_owned = false;
        app_runtime_pm_set_connectivity_participant(false);
    }
    if (s_ownership.connectivity_subscription !=
            EVENT_BUS_SUB_HANDLE_INVALID)
    {
        result = time_service_set_network_ready(false);
        if (result != ESP_OK && result != ESP_ERR_INVALID_STATE)
        {
            return result;
        }
        result = event_bus_unsubscribe_sync(
                     s_ownership.connectivity_subscription, 1000U);
        if (result != ESP_OK && result != ESP_ERR_NOT_FOUND)
        {
            return result;
        }
        s_ownership.connectivity_subscription =
            EVENT_BUS_SUB_HANDLE_INVALID;
    }
    if (s_ownership.file_handler_registered)
    {
        result = device_link_file_register(NULL);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.file_handler_registered = false;
    }
    if (s_ownership.network_started)
    {
        app_network_stop();
        s_ownership.network_started = false;
    }
    if (s_ownership.file_attempted)
    {
        result = file_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.file_attempted = false;
        app_runtime_pm_set_file_participant(false);
    }
    if (s_ownership.sd_attempted)
    {
        result = sd_storage_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.sd_attempted = false;
        s_runtime_media = NULL;
    }
    if (s_ownership.audio_attempted)
    {
        result = audio_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.audio_attempted = false;
        app_runtime_pm_set_audio_participant(false);
    }
    if (s_ownership.imu_attempted)
    {
        result = imu_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.imu_attempted = false;
        s_runtime_imu = NULL;
        app_runtime_pm_set_imu_participant(false);
    }
    if (s_ownership.power_attempted)
    {
        result = power_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.power_attempted = false;
        app_runtime_pm_clear_power();
    }
#if MT_PRODUCT_HOSTED_RADIO
    result = p4_radio_runtime_deinit();
    if (result != ESP_OK)
    {
        return result;
    }
#endif
    return result;
}

static esp_err_t _app_runtime_stop_app_services(void)
{
    esp_err_t result = ESP_OK;
    /* Stop power snapshots before App Manager tears down the charging surface;
     * an in-flight publisher callback must not enqueue UI work into a
     * deinitializing manager. */
    if (s_ownership.power_subscription != EVENT_BUS_SUB_HANDLE_INVALID)
    {
        result = event_bus_unsubscribe_sync(s_ownership.power_subscription,
                                            1000U);
        if (result != ESP_OK && result != ESP_ERR_NOT_FOUND)
        {
            return result;
        }
        s_ownership.power_subscription = EVENT_BUS_SUB_HANDLE_INVALID;
    }
    if (s_ownership.wake_requester_registered)
    {
        result = _app_runtime_unregister_wake_requester();
        if (result != ESP_OK)
        {
            return result;
        }
    }
    if (s_ownership.app_manager_attempted)
    {
        result = app_manager_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.app_manager_attempted = false;
        /* The mailbox queue is gone, so no pending batch can be delivered. */
        result = event_bus_abandon_pending_ui();
        if (result != ESP_OK)
        {
            return result;
        }
    }
    if (s_ownership.ui_dispatch_registered)
    {
        result = _app_runtime_unregister_ui_dispatch();
        if (result != ESP_OK)
        {
            return result;
        }
    }
    return result;
}

static esp_err_t _app_runtime_stop_platform_services(void)
{
    esp_err_t result = ESP_OK;
    if (s_ownership.battery_started)
    {
        result = battery_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.battery_started = false;
        app_runtime_pm_set_battery_participant(false);
    }
    if (s_ownership.chore_attempted)
    {
        result = chore_service_deinit(CHORE_SERVICE_WAIT_FOREVER);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.chore_attempted = false;
    }
    if (s_ownership.time_attempted)
    {
        result = time_service_deinit();
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.time_attempted = false;
        s_runtime_rtc = NULL;
        app_runtime_pm_set_time_participant(false);
    }
    return result;
}

static esp_err_t _app_runtime_stop_foundations(void)
{
    esp_err_t first_error = ESP_OK;
    if (s_ownership.display_lease_acquired && s_ownership.bsp_attempted)
    {
        /* Atomic release + teardown so no new acquire can interleave. */
        esp_err_t result = bsp_display_release_and_deinit(&s_display_lease);
        _app_runtime_record_first_error(&first_error, result);
        if (result != ESP_ERR_INVALID_STATE)
        {
            /* OK / FAILED / UNINITIALIZED all consume the lease. */
            s_ownership.display_lease_acquired = false;
            app_runtime_pm_detach_bsp();
        }
        if (result == ESP_OK)
        {
            s_ownership.bsp_attempted = false;
        }
    }
    else
    {
        if (s_ownership.display_lease_acquired)
        {
            esp_err_t result = bsp_display_release(&s_display_lease);
            _app_runtime_record_first_error(&first_error, result);
            if (result == ESP_OK)
            {
                s_ownership.display_lease_acquired = false;
            }
        }
        if (s_ownership.bsp_attempted)
        {
            esp_err_t result = bsp_deinit();
            _app_runtime_record_first_error(&first_error, result);
            if (result == ESP_OK)
            {
                s_ownership.bsp_attempted = false;
            }
            app_runtime_pm_detach_bsp();
        }
    }
    if (s_ownership.app_storage_attempted)
    {
        esp_err_t result = app_storage_deinit();
        _app_runtime_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            s_ownership.app_storage_attempted = false;
        }
    }
    if (s_ownership.fs_attempted)
    {
        esp_err_t result = fs_storage_deinit();
        _app_runtime_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            s_ownership.fs_attempted = false;
        }
    }
    if (s_ownership.onboarding_attempted)
    {
        esp_err_t result = onboarding_service_deinit();
        _app_runtime_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            s_ownership.onboarding_attempted = false;
        }
    }
    if (s_ownership.factory_reset_attempted)
    {
        esp_err_t result = factory_reset_service_deinit();

        _app_runtime_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            s_ownership.factory_reset_attempted = false;
        }
    }
    if (s_ownership.nv_attempted &&
            !s_ownership.factory_reset_attempted)
    {
        esp_err_t result = nv_storage_deinit();
        _app_runtime_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            s_ownership.nv_attempted = false;
        }
    }

    return first_error;
}

static esp_err_t _app_runtime_unwind(void)
{
    atomic_store(&s_runtime_state, APP_RUNTIME_STOPPING);
    app_runtime_power_close();
    app_runtime_pm_close_admission();

    esp_err_t result = ESP_OK;
    /* Tear down pages and their UI dispatch before services they may read. */
    result = _app_runtime_stop_app_services();
    if (result != ESP_OK)
    {
        goto blocked;
    }
    result = _app_runtime_stop_active_services();
    if (result != ESP_OK)
    {
        goto blocked;
    }
    result = _app_runtime_stop_platform_services();
    if (result != ESP_OK)
    {
        goto blocked;
    }
    result = _app_runtime_stop_foundations();
    if (!_app_runtime_has_owned_resources())
    {
        memset(&s_ownership, 0, sizeof(s_ownership));
        app_runtime_pm_reset();
        atomic_store(&s_runtime_state, APP_RUNTIME_STOPPED);
        return result;
    }
    if (result == ESP_OK)
    {
        result = ESP_ERR_INVALID_STATE;
    }

blocked:
    atomic_store(&s_runtime_state, APP_RUNTIME_CLEANUP_PENDING);
    return result;
}

static esp_err_t _app_runtime_start_foundations(void)
{
    esp_err_t result = mt_log_init();
    if (result != ESP_OK)
    {
        return result;
    }
    LOG_I("microtech connectivity runtime startup");

    s_ownership.nv_attempted = true;
    result = nv_storage_init();
    if (result != ESP_OK)
    {
        return result;
    }

    const factory_reset_service_config_t reset_config =
    {
        .restart = _app_runtime_restart,
        .restart_context = NULL,
    };

    s_ownership.factory_reset_attempted = true;
    result = factory_reset_service_init(&reset_config);
    if (result != ESP_OK)
    {
        return result;
    }
    result = factory_reset_service_recovery_pending(
                 &s_factory_reset_pending);
    if (result != ESP_OK)
    {
        return result;
    }
    /* Resolve persisted revocation even when the radio is disabled this boot. */
    bool revoke = false;
    if (!s_factory_reset_pending)
    {
        result = ble_revoke_journal_pending(&revoke);
        if (result == ESP_ERR_INVALID_RESPONSE)
        {
            result = ble_revoke_journal_begin();
            revoke = true;
        }
        if (result != ESP_OK)
        {
            return result;
        }
    }
    if (s_factory_reset_pending || revoke)
    {
        result = weather_service_set_phone_location(false, 0, 0);
        if (result != ESP_OK)
        {
            return result;
        }
    }
    ble_runtime_set_weather_location_handler(weather_service_set_phone_location);
    if (s_factory_reset_pending)
    {
        result = connectivity_manager_clear_persisted_profile();
        if (result != ESP_OK)
        {
            return result;
        }
    }
    result = onboarding_service_init();
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.onboarding_attempted = true;
    if (s_factory_reset_pending)
    {
        result = onboarding_service_reset();
        if (result != ESP_OK)
        {
            return result;
        }
        result = battery_service_reset_preferences();
        if (result != ESP_OK)
        {
            return result;
        }
        result = app_manager_factory_reset_persisted_state();
        if (result != ESP_OK)
        {
            return result;
        }
        result = apps_factory_reset_persisted_state();
        if (result != ESP_OK)
        {
            return result;
        }
        /* audio_service owns its own persisted setting, like every other
         * module that stores one: the reset is aggregated here by owner. */
        result = audio_service_reset_persisted_state();
        if (result != ESP_OK)
        {
            return result;
        }
        result = music_service_reset_persisted_state();
        if (result != ESP_OK)
        {
            LOG_E("factory reset music credential erase failed: %s",
                  esp_err_to_name(result));
            return result;
        }
    }

    s_ownership.fs_attempted = true;
    result = fs_storage_init();
    if (result != ESP_OK)
    {
        return result;
    }
    if (s_factory_reset_pending)
    {
        result = fs_storage_wipe_data();
        if (result != ESP_OK)
        {
            LOG_E("factory reset data wipe failed: %s",
                  esp_err_to_name(result));
            return result;
        }
    }
    result = app_storage_init("/data/apps");
    if (result != ESP_OK)
    {
        LOG_E("application storage init failed: %s",
              esp_err_to_name(result));
        return result;
    }
    s_ownership.app_storage_attempted = true;

    result = event_bus_init();
    return result;
}

static esp_err_t _app_runtime_start_platform(
    app_runtime_start_context_t *context)
{
    esp_err_t result = ESP_OK;
    s_ownership.bsp_attempted = true;
    result = bsp_init();
    if (result != ESP_OK)
    {
        return result;
    }

    context->capabilities = bsp_get_capabilities();
    LOG_I("BSP ready, capabilities=0x%08x", (unsigned)context->capabilities);
    const bsp_capabilities_t required_capabilities =
        BSP_CAPABILITY_DISPLAY | BSP_CAPABILITY_TOUCH | BSP_CAPABILITY_INPUT;
    if ((context->capabilities & required_capabilities) != required_capabilities)
    {
        result = ESP_ERR_INVALID_STATE;
        return result;
    }

    s_ownership.time_attempted = true;
    if ((context->capabilities & BSP_CAPABILITY_RTC) != 0)
    {
        const bsp_rtc_ops_t *rtc = bsp_hal_get_rtc();
        if (rtc == NULL)
        {
            result = ESP_ERR_INVALID_STATE;
            return result;
        }
        s_runtime_rtc = rtc;
        const time_service_rtc_ops_t rtc_ops =
        {
            .is_available = rtc->is_available,
            .read = rtc->read,
            .write = rtc->write,
            .alarm_configure = _app_runtime_rtc_alarm_configure,
            .alarm_disable = _app_runtime_rtc_alarm_disable,
            .alarm_get_status = _app_runtime_rtc_alarm_get_status,
            .alarm_clear = _app_runtime_rtc_alarm_clear,
            .alarm_poll_interrupt = _app_runtime_rtc_alarm_poll_interrupt,
        };
        result = time_service_register_rtc_ops(&rtc_ops);
        if (result != ESP_OK)
        {
            s_runtime_rtc = NULL;
            return result;
        }
    }
    else
    {
        LOG_W("RTC unavailable; time quality starts INVALID");
    }
    time_service_config_t time_config = context->product->time;
#if CONFIG_IDF_TARGET_ESP32S31
    time_config.restore_retained_clock = app_runtime_pm_retained_clock();
#endif
    result = time_service_init(&time_config);
    if (result != ESP_OK)
    {
        return result;
    }
    app_runtime_pm_set_time_participant(true);
    s_ownership.time_subscription = EVENT_BUS_SUB_HANDLE_INVALID;
    result = event_bus_subscribe(TIME_SERVICE_MSG,
                                 TIME_SERVICE_MSG_SUB_TYPE_QUALITY,
                                 _app_runtime_time_event, NULL,
                                 EVENT_BUS_DISPATCH_PUBLISHER,
                                 &s_ownership.time_subscription);
    if (result != ESP_OK)
    {
        return result;
    }

    const timer_service_config_t timer_config =
    {
        .monotonic_time_us = esp_timer_get_time,
        .completion_cb = context->capabilities & BSP_CAPABILITY_MOTOR ?
        app_runtime_timer_completed : NULL,
    };
    result = timer_service_init(&timer_config);
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.timer_attempted = true;

    s_ownership.chore_attempted = true;
    result = chore_service_init(&context->product->chore);
    if (result != ESP_OK)
    {
        return result;
    }

    result = battery_service_init();
    if (result == ESP_OK)
    {
        s_ownership.battery_started = true;
        app_runtime_pm_set_battery_participant(true);
    }
    else
    {
        LOG_W("battery history unavailable: %d", (int)result);
    }

    context->screen = bsp_hal_get_screen();
    context->display = bsp_display_get_port();
    if (context->screen == NULL || context->display == NULL)
    {
        result = ESP_ERR_INVALID_STATE;
        return result;
    }

    result = bsp_display_acquire("app_runtime", &s_display_lease);
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.display_lease_acquired = true;

    system_pm_config_t system_pm_config;
    result = app_runtime_pm_build_system_config(
                 &system_pm_config, context->product->system_pm_supported);
    if (result == ESP_ERR_NOT_SUPPORTED)
    {
        /* This board has no RTC-capable key GPIO, so a CPU light-sleep wake
         * source cannot exist. The app-manager screen-off still works; the
         * CPU stays awake until the hardware gains a wake line. */
        LOG_W("CPU light sleep unavailable: no RTC wake source");
        return ESP_OK;
    }
    if (result != ESP_OK)
    {
        return result;
    }
    system_pm_config.task_priority =
        context->product->system_pm_task_priority;
    s_ownership.system_pm_attempted = true;
    result = system_pm_init(&system_pm_config);
    if (result == ESP_OK)
    {
        s_ownership.system_pm_cancelable = true;
    }
    return result;
}

/* Release the display configuration frame before the SD/FatFs mount. */
static esp_err_t _app_runtime_start_app_manager(
    const app_runtime_start_context_t *context)
{
    static const uint16_t font_sizes[] = APP_THEME_FONT_SIZES;
    app_manager_standby_ops_t standby_ops = {0};
    if (context->product->system_pm_supported)
    {
        standby_ops = app_runtime_pm_get_standby_ops();
    }
    const app_manager_config_t app_config =
    {
        .disp_port = context->display,
        .font_sizes = font_sizes,
        .font_count = sizeof(font_sizes) / sizeof(font_sizes[0]),
        .res_fs_letter = 'F',
        .resource_file_count = APP_RESOURCES_FILE_COUNT,
        .resource_checksum = APP_RESOURCES_CHECKSUM,
        .image_resources = APP_RESOURCES_IMAGE_TABLE,
        .image_resource_count = APP_RESOURCES_IMAGE_COUNT,
        .device_info = context->product->device_info,
        .screen_ops = {
            .suspend = context->screen->suspend,
            .resume_prepare = context->screen->resume_prepare,
            .resume_commit = context->screen->resume_commit,
            .is_suspended = context->screen->is_suspended,
            .is_suspend_committed = context->screen->is_suspend_committed,
            .set_brightness = context->screen->set_brightness,
            .set_brightness_temp = context->screen->set_brightness_temp,
        },
        .input_ops = app_runtime_pm_get_input_ops(),
        .standby_ops = standby_ops,
        .pm_callbacks = app_runtime_pm_get_callbacks(),
        .battery_ops = app_runtime_battery_ops(),
        .standby_supported = context->product->system_pm_supported,
        .control_center_ops = app_runtime_control_get_ops(),
        .key_action_ops = app_runtime_control_get_key_action_ops(),
        .haptic_output = context->capabilities & BSP_CAPABILITY_MOTOR ?
        app_runtime_haptic_output : NULL,
        .power_ops = app_runtime_power_get_ops(),
        .max_resident_apps = context->product->app_max_resident_apps,
        .resident_policy = context->product->app_resident_policy,
        .app_forward_transition = {
            .effect = APP_MANAGER_TRANSITION_FADE,
            .duration_ms = APP_MANAGER_TRANSITION_DEFAULT_DURATION_MS,
        },
        .app_back_transition = {
            .effect = APP_MANAGER_TRANSITION_FADE,
            .duration_ms = APP_MANAGER_TRANSITION_DEFAULT_DURATION_MS,
        },
        .page_forward_transition = {
            .effect = APP_MANAGER_TRANSITION_PUSH_LEFT,
            .duration_ms = APP_MANAGER_TRANSITION_DEFAULT_DURATION_MS,
        },
        .page_back_transition = {
            .effect = APP_MANAGER_TRANSITION_PUSH_RIGHT,
            .duration_ms = APP_MANAGER_TRANSITION_DEFAULT_DURATION_MS,
        },
        .control_task_priority =
        context->product->app_control_task_priority,
    };

    esp_err_t result = ESP_OK;
    s_ownership.app_manager_attempted = true;
    result = app_manager_init(&app_config);
    if (result != ESP_OK)
    {
        return result;
    }

    result = app_manager_get_ui_dispatch_fn(&s_ownership.ui_dispatch);
    if (result != ESP_OK)
    {
        return result;
    }
    result = event_bus_register_ui_dispatch(
                 s_ownership.ui_dispatch,
                 _app_runtime_ui_dispatch_depth());
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.ui_dispatch_registered = true;

    result = event_bus_register_wake_requester(
                 app_manager_pm_notify_user_activity);
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.wake_requester_registered = true;
    return ESP_OK;
}

static esp_err_t _app_runtime_start_app_services(
    const app_runtime_start_context_t *context)
{
    esp_err_t result = _app_runtime_start_app_manager(context);
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.power_attempted = true;
    result = app_runtime_pm_prepare_power(context->capabilities);
    if (result != ESP_OK)
    {
        return result;
    }
    power_service_config_t power = context->product->power;
    power.observe = battery_service_observe;
    result = power_service_init(&power);
    if (result != ESP_OK)
    {
        return result;
    }
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    if ((context->capabilities & BSP_CAPABILITY_CAMERA) != 0)
    {
        const bsp_camera_ops_t *camera = bsp_hal_get_camera();
        if (camera != NULL)
        {
            const esp_err_t camera_result = camera_service_init(camera);
            if (camera_result != ESP_OK)
            {
                LOG_W("camera service unavailable: %s",
                      esp_err_to_name(camera_result));
            }
            else
            {
                s_ownership.camera_attempted = true;
                app_runtime_pm_set_camera_participant(true);
            }
        }
    }
#endif
    if ((context->capabilities & BSP_CAPABILITY_IMU) != 0)
    {
        s_runtime_imu = bsp_hal_get_imu();
        if (s_runtime_imu == NULL)
        {
            return ESP_ERR_INVALID_STATE;
        }
        const imu_service_imu_ops_t imu_ops =
        {
            .is_available = _app_runtime_imu_is_available,
            .configure = _app_runtime_imu_configure,
            .read = _app_runtime_imu_read,
            .set_enabled = _app_runtime_imu_set_enabled,
            .poll_interrupt = _app_runtime_imu_poll_interrupt,
            .set_wrist_wake = s_runtime_imu->set_wrist_wake,
            .take_wrist_wake = s_runtime_imu->take_wrist_wake,
            .vibrating = power_service_haptic_busy,
        };
        result = imu_service_register_imu_ops(&imu_ops);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.imu_attempted = true;
        result = imu_service_init(&context->product->imu);
        if (result != ESP_OK)
        {
            const esp_err_t cleanup_result = imu_service_deinit();
            s_ownership.imu_attempted = cleanup_result != ESP_OK;
            if (cleanup_result == ESP_OK)
            {
                s_runtime_imu = NULL;
            }
            if (cleanup_result != ESP_OK)
            {
                return cleanup_result;
            }
            LOG_W("IMU service unavailable: %s", esp_err_to_name(result));
        }
        else
        {
            app_runtime_pm_set_imu_participant(true);
        }
    }

    if ((context->capabilities & BSP_CAPABILITY_AUDIO) != 0)
    {
        s_ownership.audio_attempted = true;
        result = audio_service_init(&context->product->audio);
        if (result != ESP_OK)
        {
            const esp_err_t cleanup_result = audio_service_deinit();
            s_ownership.audio_attempted = cleanup_result != ESP_OK;
            if (cleanup_result != ESP_OK)
            {
                return cleanup_result;
            }
            LOG_W("audio service unavailable: %s", esp_err_to_name(result));
        }
        else
        {
            app_runtime_pm_set_audio_participant(true);
            const esp_err_t volume_result = audio_service_restore_volume();
            if (volume_result != ESP_OK)
            {
                /* The product default stays in place: a bad stored level must
                 * not turn into a silent or muted boot. */
                LOG_W("stored volume unavailable: %s",
                      esp_err_to_name(volume_result));
            }
        }
    }

    if ((context->capabilities & (BSP_CAPABILITY_SD | BSP_CAPABILITY_NAND)) != 0)
    {
        s_runtime_media = bsp_hal_get_media();
        if (s_runtime_media == NULL)
        {
            return ESP_ERR_INVALID_STATE;
        }
        const sd_storage_service_mount_ops_t sd_ops =
        {
            .context = (void *)s_runtime_media,
            .mount = _app_runtime_media_mount,
            .unmount = _app_runtime_media_unmount,
            .is_mounted = _app_runtime_media_is_mounted,
            .format = _app_runtime_media_format,
            .get_space = _app_runtime_media_get_space,
        };
        result = sd_storage_service_register_mount_ops(&sd_ops);
        if (result != ESP_OK)
        {
            return result;
        }
        /* The adapter stays registered even when this mount fails, so a retry
         * from Settings does not need a reboot. */
        s_ownership.sd_attempted = true;
        result = sd_storage_service_init(&context->product->sd);
        if (result != ESP_OK)
        {
            LOG_W("media %s unavailable: %s", context->product->sd.mount_path,
                  esp_err_to_name(result));
        }
    }
    if (s_ownership.audio_attempted)
    {
        /* Recording exists whenever audio does. Without a card it simply
         * cannot start; its directory is created after the next mount. */
        const recorder_service_config_t recorder_config =
        {
            .directory = "MicroTech/Recordings",
            .max_duration_seconds = 30U * 60U,
            .minimum_free_bytes = 8U * 1024U * 1024U,
            /* Allow four 16 KiB allocation units for WAV and directory metadata. */
            .capture_reserve_bytes = context->product->device_info.internal_storage ?
            64U * 1024U : 0U,
            /* The capture path runs the microphone mono at a fixed analog
             * gain, so a take sits far below the playback level of
             * synthesised audio. 6 dB lands a normal speaking voice near
             * -14 dBFS peak: enough to match the rest of the device without
             * eating the headroom a loud talker needs. */
            .input_gain_db = 6U,
            /* Measured on a take recorded at 24 dB of total gain: the codec
             * enable transient sits at full scale for the first 40 ms and is
             * still 2.7 kcounts at 250 ms. One second is the first interval
             * that is clean, and a second of silence at the head of a memo is
             * cheaper than a start click in it. */
            .warmup_ms = 1000U,
        };
        result = recorder_service_init(&recorder_config);
        if (result != ESP_OK)
        {
            return result;
        }
        s_ownership.recorder_attempted = true;
    }
    if (s_ownership.audio_attempted)
    {
        result = music_service_init(&context->product->music);
        if (result != ESP_OK)
        {
            LOG_W("music service unavailable: %s", esp_err_to_name(result));
        }
        else
        {
            s_ownership.music_attempted = true;
        }
    }
    if (s_ownership.sd_attempted && s_ownership.file_attempted)
    {
        file_service_snapshot_t files;
        if (file_service_get_snapshot(&files) == ESP_OK)
        {
            const file_service_storage_action_t action =
                files.volume == FILE_SERVICE_VOLUME_UNAVAILABLE ?
                FILE_SERVICE_STORAGE_MOUNT : FILE_SERVICE_STORAGE_REFRESH_SPACE;
            (void)file_service_request_storage(action, files.generation, NULL);
        }
    }
    return ESP_OK;
}

static bool _app_runtime_sharing(void)
{
    return network_service_get_status().phone_available;
}

static bool _app_runtime_recovery_idle(void)
{
    if (!app_runtime_is_running() || app_manager_screen_is_suspended() ||
            music_service_is_playing() || file_service_is_busy())
    {
        return false;
    }
    const char *active = app_manager_get_active_app_id();
    return active && strcmp(active, APP_MANAGER_ID_SETUP) != 0 &&
           strcmp(active, APP_MANAGER_ID_SETTINGS) != 0 &&
           strcmp(active, APP_MANAGER_ID_FILES) != 0 &&
           (strcmp(active, APP_MANAGER_ID_WEATHER) != 0 ||
            !app_page_is_actived(APP_MANAGER_ID_WEATHER, APP_MANAGER_ID_SETTINGS_WIFI));
}

static esp_err_t _app_runtime_start_connectivity(
    const app_product_config_t *product)
{
    if (!product->radio_enabled)
    {
        LOG_I("radio disabled: connectivity not started");
        return ESP_OK;
    }
    s_ownership.weather_attempted = true;
    esp_err_t result = weather_service_init(&product->weather);
    if (result != ESP_OK)
    {
        return result;
    }
    app_runtime_pm_set_weather_participant(true);

#if MT_PRODUCT_HOSTED_RADIO
    if (!p4_radio_runtime_is_ready())
    {
        return ESP_OK;
    }
#endif
    result = network_runtime_init();
    if (result != ESP_OK || !network_runtime_is_ready())
    {
        LOG_W("network foundation unavailable; continuing offline: %s",
              esp_err_to_name(result));
        result = ESP_OK;
    }
    else
    {
        connectivity_manager_config_t config = product->connectivity;
        config.sharing_available = _app_runtime_sharing;
        config.recovery_idle = _app_runtime_recovery_idle;
        result = connectivity_manager_init(&config);
        if (result != ESP_OK)
        {
            LOG_W("connectivity manager unavailable; continuing offline: %s",
                  esp_err_to_name(result));
            result = ESP_OK;
        }
        else
        {
            s_ownership.connectivity_owned = true;
            app_runtime_pm_set_connectivity_participant(true);
            result = event_bus_subscribe(
                         CONNECTIVITY_MANAGER_MSG,
                         CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
                         _app_runtime_connectivity_event, NULL,
                         EVENT_BUS_DISPATCH_PUBLISHER,
                         &s_ownership.connectivity_subscription);
            if (result != ESP_OK)
            {
                return result;
            }
            connectivity_manager_status_snapshot_t status;
            result = connectivity_manager_get_status(&status);
            if (result != ESP_OK)
            {
                return result;
            }
            app_network_wifi(status.generation, status.ipv4_address);
        }
    }

    const char *origin = product->weather.server_base_url;
    return app_network_activate(s_ownership.music_attempted,
                                origin && strncmp(origin, "https://", 8U) == 0);
}

/* Factory recovery requires Device Link before BSP startup. Prepare the
 * worker now and defer the first SD operation until its adapter is ready. */
static void _app_runtime_prepare_files(const app_product_config_t *product)
{
    if (product->sd.mount_path == NULL)
    {
        return;
    }
    const file_service_config_t config =
    {
        .mount_path = product->sd.mount_path,
        .max_files = product->sd.max_files,
        .allocation_unit_size = product->sd.allocation_unit_size,
        .defer_mount = true,
    };
    const esp_err_t result = file_service_init(&config);
    if (result != ESP_OK)
    {
        LOG_W("file service unavailable: %s", esp_err_to_name(result));
        return;
    }
    s_ownership.file_attempted = true;
    app_runtime_pm_set_file_participant(true);
}

static esp_err_t _app_runtime_wallpaper_info(device_link_wallpaper_info_t *info)
{
    _Static_assert(sizeof(info->filename) == HOME_WALLPAPER_BYTES, "Wallpaper name size mismatch");
    if (!app_runtime_is_running())
    {
        return ESP_ERR_INVALID_STATE;
    }
    const bsp_display_metrics_t metrics = bsp_display_get_metrics();
    info->width = metrics.width;
    info->height = metrics.height;
    return home_wallpaper_get(&info->active, info->filename);
}

static esp_err_t _app_runtime_wallpaper_apply(const char *filename, uint32_t generation,
        uint32_t revision)
{
    if (!app_runtime_is_running())
    {
        return ESP_ERR_INVALID_STATE;
    }
    const bsp_display_metrics_t metrics = bsp_display_get_metrics();
    if (metrics.width == 0 || metrics.height == 0)
    {
        return ESP_ERR_INVALID_STATE;
    }
    return home_wallpaper_set(filename, generation, revision, metrics.width, metrics.height);
}

static esp_err_t _app_runtime_start_device_link(
    const app_product_config_t *product)
{
    if (!product->radio_enabled)
    {
        /* Without a radio there is no BLE-gated peer-store recovery. Complete
         * the durable factory-reset journal after the local reset domains
         * have already converged, otherwise every boot would repeat the
         * reset. */
        if (s_factory_reset_pending)
        {
            const esp_err_t result =
                factory_reset_service_complete_recovery();
            if (result != ESP_OK)
            {
                return result;
            }
            s_factory_reset_pending = false;
        }
        LOG_I("radio disabled: Device Link not started");
        return ESP_OK;
    }
    device_link_service_config_t device_link = product->device_link;

#if MT_PRODUCT_HOSTED_RADIO
    esp_err_t radio_result = p4_radio_runtime_init();
    if (radio_result != ESP_OK)
    {
        if (!product->radio_optional || s_factory_reset_pending)
        {
            LOG_E("hosted radio init failed: %s",
                  esp_err_to_name(radio_result));
            return radio_result;
        }
        LOG_W("hosted radio unavailable: %s",
              esp_err_to_name(radio_result));
        return ESP_OK;
    }
#endif
    if (s_ownership.file_attempted)
    {
        const device_link_file_config_t files =
        {
#if CONFIG_BT_NIMBLE_L2CAP_COC_MAX_NUM < 2 && CONFIG_BT_BLE_L2CAP_COC_MAX_CHAN < 2
            .activity = app_network_file_activity,
#endif
            .wallpaper_info = _app_runtime_wallpaper_info,
            .wallpaper_apply = _app_runtime_wallpaper_apply,
        };
        const esp_err_t registration = device_link_file_register(&files);
        if (registration != ESP_OK)
        {
            return registration;
        }
        s_ownership.file_handler_registered = true;
    }
    esp_err_t result = app_network_start();
    if (result != ESP_OK)
    {
        return result;
    }
    s_ownership.network_started = true;
    device_link.runtime_port = ble_runtime_port_get();
    device_link.startup_mode = s_factory_reset_pending ?
                               DEVICE_LINK_SERVICE_STARTUP_FACTORY_RESET_GATED :
                               DEVICE_LINK_SERVICE_STARTUP_NORMAL;
    s_ownership.device_link_attempted = true;
    result = device_link_service_init(&device_link);

    if (result != ESP_OK)
    {
        if (s_factory_reset_pending)
        {
            /* A factory reset whose BLE-gated peer-store recovery cannot run
             * must stay fail-closed: keep the durable marker and fail this
             * boot so the next boot retries the complete recovery. */
            return result;
        }
        if (!product->radio_optional)
        {
            return result;
        }
        /* A board whose radio is explicitly optional (the ESP32-P4 board
         * when its hosted C6 link cannot be brought up) must still boot:
         * Device Link is not a display prerequisite. */
        const esp_err_t cleanup = device_link_service_deinit(DEVICE_LINK_SERVICE_WAIT_FOREVER);
        if (cleanup != ESP_OK)
        {
            return cleanup;
        }
        s_ownership.device_link_attempted = false;
        LOG_W("Device Link unavailable: %s", esp_err_to_name(result));
        return ESP_OK;
    }
    app_runtime_pm_set_device_link_participant(true);
    if (!s_factory_reset_pending)
    {
        return ESP_OK;
    }
    result = factory_reset_service_complete_recovery();
    if (result != ESP_OK)
    {
        return result;
    }
    result = device_link_service_release_startup_gate();
    if (result != ESP_OK)
    {
        /* Gated init installed every fallible advertising prerequisite while
         * the marker was durable. A failure here is a lifecycle invariant,
         * not a recoverable storage boundary. */
        return result;
    }
    s_factory_reset_pending = false;
    return ESP_OK;
}

static esp_err_t _app_runtime_start_deferred_wifi(void)
{
    connectivity_manager_status_snapshot_t status;
    if (connectivity_manager_get_status(&status) != ESP_OK ||
            !status.available || !status.wifi_enabled ||
            !status.saved_profile || status.manual_hold ||
            status.state != CONNECTIVITY_MANAGER_STATE_IDLE)
    {
        return ESP_OK;
    }

    /* The policy worker intentionally leaves the radio uninitialized during
     * boot. Start the persisted-on Wi-Fi cycle only after the first LVGL frame
     * and startup commit, so Wi-Fi DMA allocations cannot starve the panel. */
    connectivity_manager_operation_id_t operation_id = 0U;
    const esp_err_t result = connectivity_manager_request_wifi_power_on(
                                 &operation_id);
    if (result != ESP_OK)
    {
        LOG_W("deferred Wi-Fi start failed: %s", esp_err_to_name(result));
    }
    return ESP_OK;
}

static esp_err_t _app_runtime_start_charging_bridge(void)
{
    event_bus_sub_handle_t handle = EVENT_BUS_SUB_HANDLE_INVALID;
    const esp_err_t subscribe_result = event_bus_subscribe(
                                           POWER_SERVICE_MSG,
                                           POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE,
                                           _app_runtime_power_event, NULL,
                                           EVENT_BUS_DISPATCH_PUBLISHER, &handle);
    if (subscribe_result != ESP_OK)
    {
        LOG_W("charging bridge unavailable: %s",
              esp_err_to_name(subscribe_result));
        return ESP_OK;
    }
    s_ownership.power_subscription = handle;

    /* The power worker takes its first sample asynchronously. Read the cache
     * once after subscribing so a device already charging at boot is visible
     * even if that sample completed before the subscription. */
    power_service_snapshot_t snapshot;
    if (power_service_get_snapshot(&snapshot) == ESP_OK && snapshot.valid)
    {
        app_runtime_battery_forward(&snapshot);
    }
    return ESP_OK;
}

static esp_err_t _app_runtime_start_initial_app(
    const app_product_config_t *product)
{
    esp_err_t result = ESP_OK;
    const int app_count = app_manager_builtin_discover();
    LOG_I("builtin apps discovered: %d", app_count);
    if (!_app_runtime_required_apps_present())
    {
        result = ESP_ERR_NOT_FOUND;
        return result;
    }

    onboarding_service_state_t onboarding = ONBOARDING_SERVICE_PENDING;
    result = onboarding_service_get_state(&onboarding);
    if (result != ESP_OK)
    {
        return result;
    }
    const bool setup_available =
        app_manager_builtin_has_app(APP_MANAGER_ID_SETUP);
    if (onboarding == ONBOARDING_SERVICE_PENDING &&
            (!product->radio_enabled || !setup_available))
    {
        /* A build that ships without a radio or without the Setup App must
         * still reach Home. The persisted DEFERRED is left for the user to
         * reopen through Settings -> Setup once a suitable build runs. */
        result = onboarding_service_defer();
        if (result == ESP_OK)
        {
            onboarding = ONBOARDING_SERVICE_DEFERRED;
        }
        else
        {
            LOG_W("onboarding defer failed: %s", esp_err_to_name(result));
        }
    }
    const bool first_run = product->radio_enabled && setup_available &&
                           onboarding == ONBOARDING_SERVICE_PENDING;
    const app_manager_nav_request_t request =
    {
        .operation = first_run ? APP_MANAGER_NAV_OP_START_EXCLUSIVE : APP_MANAGER_NAV_OP_RUN,
        .app_id = first_run ? APP_MANAGER_ID_SETUP : APP_MANAGER_ID_HOME,
        .transition = {
            .effect = APP_MANAGER_TRANSITION_NONE,
        },
    };
    result = app_manager_navigate(&request, UINT32_MAX);
    if (result != ESP_OK)
    {
        return result;
    }

    /* The BSP keeps SH8601 hidden after cold init. Build and fence the first
     * LVGL frame before committing display-on and the physical touch IRQ. */
    result = app_manager_display_commit_initial();
#if CONFIG_IDF_TARGET_ESP32S31
    if (result == ESP_OK)
    {
        LOG_I("initial display committed at %lld ms", (long long)(esp_timer_get_time() / 1000));
    }
#endif
    return result;
}

static esp_err_t _app_runtime_start_failed(esp_err_t primary_error)
{
    const esp_err_t cleanup_result = _app_runtime_unwind();
    if (cleanup_result != ESP_OK)
    {
        LOG_E("runtime cleanup pending: primary=%s cleanup=%s",
              esp_err_to_name(primary_error), esp_err_to_name(cleanup_result));
    }
    return primary_error;
}

esp_err_t app_runtime_start(void)
{
    esp_err_t result = ESP_OK;
    const app_runtime_state_t state =
        (app_runtime_state_t)atomic_load(&s_runtime_state);
    if (state == APP_RUNTIME_READY)
    {
        return result;
    }
    if (state == APP_RUNTIME_STARTING || state == APP_RUNTIME_STOPPING)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (state == APP_RUNTIME_CLEANUP_PENDING)
    {
        result = app_runtime_stop();
        if (result != ESP_OK)
        {
            return result;
        }
    }

    atomic_store(&s_runtime_state, APP_RUNTIME_STARTING);
    app_runtime_pm_close_admission();
    memset(&s_ownership, 0, sizeof(s_ownership));
    s_runtime_rtc = NULL;
    s_runtime_imu = NULL;
    s_runtime_media = NULL;
    s_factory_reset_pending = false;
    app_runtime_pm_reset();

    app_runtime_start_context_t context =
    {
        .product = app_product_config_get(),
    };
    result = _app_runtime_start_foundations();
    if (result != ESP_OK)
    {
        goto failed;
    }

    _app_runtime_prepare_files(context.product);
    result = _app_runtime_start_device_link(context.product);
    if (result != ESP_OK)
    {
        goto failed;
    }

    result = _app_runtime_start_platform(&context);
    if (result != ESP_OK)
    {
        goto failed;
    }

    result = _app_runtime_start_app_services(&context);
    if (result != ESP_OK)
    {
        goto failed;
    }

    result = _app_runtime_start_connectivity(context.product);
    if (result != ESP_OK)
    {
        goto failed;
    }

    result = _app_runtime_start_initial_app(context.product);
    if (result != ESP_OK)
    {
        goto failed;
    }

    result = app_manager_startup_commit();
    if (result != ESP_OK)
    {
        goto failed;
    }
    result = _app_runtime_start_charging_bridge();
    if (result != ESP_OK)
    {
        goto failed;
    }

    /* The display and startup commit are complete; now it is safe to spend
     * internal DMA-capable memory on the Wi-Fi driver. */
    if (s_ownership.connectivity_owned)
    {
        (void)_app_runtime_start_deferred_wifi();
    }

#if MT_PRODUCT_HOSTED_RADIO
    /* The hosted link, the NimBLE host and the SDIO queues all draw from
     * internal RAM; one boot-time line keeps the remaining headroom visible. */
    LOG_I("startup heap: internal=%u psram=%u",
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
          (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
#endif

    atomic_store(&s_runtime_state, APP_RUNTIME_READY);
    app_runtime_pm_open_admission();
    app_runtime_power_open(s_ownership.recorder_attempted, s_ownership.music_attempted,
                           s_ownership.sd_attempted);
    return result;

failed:
    return _app_runtime_start_failed(result);
}

esp_err_t app_runtime_stop(void)
{
    esp_err_t result = ESP_OK;
    const app_runtime_state_t state =
        (app_runtime_state_t)atomic_load(&s_runtime_state);
    if (state == APP_RUNTIME_STOPPED && !_app_runtime_has_owned_resources())
    {
        return result;
    }
    if (state == APP_RUNTIME_STARTING || state == APP_RUNTIME_STOPPING)
    {
        return ESP_ERR_INVALID_STATE;
    }
    result = _app_runtime_unwind();
    return result;
}

bool app_runtime_is_running(void)
{
    return atomic_load(&s_runtime_state) == APP_RUNTIME_READY;
}
