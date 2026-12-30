/** @file Simulator runtime assembly.
 *
 * Mirrors main/app_runtime.c:788-952 with sim-owned wiring (the real
 * app_runtime is not compiled: PM/Wi-Fi assembly is too IDF-coupled):
 * BSP port -> event_bus -> faked services -> app_manager_config ->
 * app_manager_init -> UI dispatch registration -> initial navigation ->
 * display_commit_initial -> startup_commit.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_manager.h"
#include "app_manager_config.h"
#include "app_product_config.h"
#include "app_runtime_feedback.h"
#include "audio_service.h"
#include "connectivity_manager.h"
#include "network_runtime.h"
#include "network_service.h"
#include "chore_service.h"
#include "factory_reset_service.h"
#include "host_device_link_service.h"
#include "app_theme.h"
#include "app_storage.h"
#include "esp_timer.h"
#include "sim_res_meta.h"
#include "app_resources_generated.h"
#include "event_bus.h"
#include "imu_service.h"
#include "music_service.h"
#include "nv_storage.h"
#include "power_service.h"
#include "battery_service.h"
#include "app_runtime_battery.h"
#include "file_service.h"
#include "recorder_service.h"
#include "sd_storage_service.h"
#include "sim_sd_host.h"
#include "time_service.h"
#include "lvgl.h"
#include "mt_log.h"
#include "mt_product_profile.h"
#include "onboarding_service.h"
#include "weather_service.h"
#include "timer_service.h"

#include "sim_backends.h"
#include "sim_fakes_battery.h"
#if SIM_MOSAICO
    #include "sim_fakes_compass.h"
#endif
#include "sim_bsp.h"
#include "sim_runtime.h"

static const uint16_t s_font_sizes[] = APP_THEME_FONT_SIZES;

#if SIM_STANDBY_SUPPORTED
static esp_err_t _standby_request(void)
{
    return ESP_OK;
}

static esp_err_t _standby_cancel(void)
{
    return ESP_OK;
}

static const app_manager_standby_ops_t s_standby_ops =
{
    .request_standby = _standby_request,
    .cancel_standby = _standby_cancel,
    .is_standby_allowed = NULL,
};
#else
static const app_manager_standby_ops_t s_standby_ops = {0};
#endif

static void _sim_display_changed(app_manager_pm_state_t state, bool wrist_wake)
{
    if (state != APP_MANAGER_PM_SCREEN_OFF && state != APP_MANAGER_PM_ACTIVE &&
            state != APP_MANAGER_PM_DIM)
    {
        return;
    }
    const power_mode_t mode = state == APP_MANAGER_PM_DIM ? POWER_MODE_DIM :
                              state == APP_MANAGER_PM_SCREEN_OFF ? POWER_MODE_SCREEN_OFF : POWER_MODE_ACTIVE;
    battery_service_display(mode);
    power_service_set_display_mode(mode);
#if SIM_MOSAICO
    if (mode == POWER_MODE_SCREEN_OFF && imu_service_suspend(1000) == ESP_OK)
    {
        (void)imu_service_set_wrist_wake(wrist_wake);
    }
    else if (mode == POWER_MODE_ACTIVE)
    {
        (void)imu_service_resume(1000);
    }
#else
    (void)wrist_wake;
#endif
}

static void _sim_power_observe(const power_service_snapshot_t *snapshot)
{
    battery_service_observe(snapshot);
    app_runtime_battery_forward(snapshot);
}

static char s_cc_time[8];
static char s_cc_date[32];
static char s_cc_ssid[CONNECTIVITY_MANAGER_SSID_MAX_BYTES + 1U];
static event_bus_sub_handle_t s_time_subscription =
    EVENT_BUS_SUB_HANDLE_INVALID;

static esp_err_t _cc_get_wifi(app_manager_radio_state_t *state,
                              const char **ssid)
{
    if (state == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    connectivity_manager_status_snapshot_t status;
    if (connectivity_manager_get_status(&status) != ESP_OK || !status.available)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (status.manual_hold || !status.wifi_enabled ||
            status.state == CONNECTIVITY_MANAGER_STATE_OFFLINE)
    {
        *state = APP_MANAGER_RADIO_OFF;
    }
    else if (status.state == CONNECTIVITY_MANAGER_STATE_IP_READY)
    {
        *state = APP_MANAGER_RADIO_CONNECTED;
    }
    else
    {
        *state = APP_MANAGER_RADIO_ON_IDLE;
    }
    if (ssid != NULL)
    {
        *ssid = NULL;
        if (*state == APP_MANAGER_RADIO_CONNECTED)
        {
            (void)snprintf(s_cc_ssid, sizeof(s_cc_ssid), "%s", status.ssid);
            *ssid = s_cc_ssid;
        }
    }
    return ESP_OK;
}

static esp_err_t _cc_set_wifi(bool enabled)
{
    connectivity_manager_operation_id_t operation = 0U;
    if (!enabled)
    {
        return connectivity_manager_request_wifi_disable(&operation);
    }
    return connectivity_manager_request_wifi_power_on(&operation);
}

static esp_err_t _cc_get_bluetooth(app_manager_radio_state_t *state)
{
    if (state == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    device_link_service_status_t status;
    if (device_link_service_get_status(&status) != ESP_OK || !status.available)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!status.enabled)
    {
        *state = APP_MANAGER_RADIO_OFF;
    }
    else if (status.recovery_pending)
    {
        *state = APP_MANAGER_RADIO_RECOVERING;
    }
    else if (status.authenticated)
    {
        *state = APP_MANAGER_RADIO_CONNECTED;
    }
    else if (status.client_connected)
    {
        *state = APP_MANAGER_RADIO_VERIFYING;
    }
    else
    {
        *state = APP_MANAGER_RADIO_ON_IDLE;
    }
    return ESP_OK;
}

static esp_err_t _cc_set_bluetooth(bool enabled)
{
    return device_link_service_set_enabled(enabled, 0U);
}

static bool _cc_bluetooth_transitioning(void)
{
    device_link_service_status_t status;

    return device_link_service_get_status(&status) == ESP_OK &&
           status.available && status.transitioning;
}

static esp_err_t _cc_get_clock(const char **time_text, const char **date_text)
{
    static const char *const weekdays[] =
    {
        "周日", "周一", "周二", "周三", "周四", "周五", "周六"
    };
    struct tm now;
    if (time_service_get_local(&now) != ESP_OK ||
            time_service_get_quality() == TIME_SERVICE_QUALITY_INVALID)
    {
        return ESP_ERR_INVALID_STATE;
    }
    (void)snprintf(s_cc_time, sizeof(s_cc_time), "%02d:%02d",
                   now.tm_hour, now.tm_min);
    int weekday = now.tm_wday;
    if (weekday < 0 || weekday > 6)
    {
        weekday = 0;
    }
    (void)snprintf(s_cc_date, sizeof(s_cc_date), "%d月%d日 %s",
                   now.tm_mon + 1, now.tm_mday, weekdays[weekday]);
    if (time_text != NULL)
    {
        *time_text = s_cc_time;
    }
    if (date_text != NULL)
    {
        *date_text = s_cc_date;
    }
    return ESP_OK;
}

static esp_err_t _cc_get_volume(uint8_t *percent)
{
    if (percent == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return audio_service_get_volume(percent);
}

static esp_err_t _cc_set_volume(uint8_t percent)
{
    if (percent > 100U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return audio_service_set_volume(percent);
}

/* Storage belongs to audio_service, so the bridge only forwards the settle. */
static esp_err_t _cc_set_volume_persisted(uint8_t percent)
{
    return audio_service_set_volume_persisted(percent);
}

static esp_err_t _input_register(void (*cb)(app_manager_key_t,
        app_manager_key_event_t,
        void *),
                                 void *user_data)
{
    return sim_bsp_input_register(cb, user_data);
}

static esp_err_t _input_unregister(void)
{
    sim_bsp_input_unregister();
    return ESP_OK;
}

#if SIM_MOSAICO
static esp_err_t _sim_motor_pulse(uint8_t duty, uint16_t duration_ms)
{
    if (duration_ms)
    {
        fprintf(stderr, "sim: haptic duty=%u duration_ms=%u\n", duty, duration_ms);
    }
    return ESP_OK;
}

static uint8_t _sim_diagnostics(bool active, bool motor, bool led,
                                float field_ut[2][3], bool valid[2])
{
    if (led)
    {
        fprintf(stderr, "sim: status LED pulse\n");
    }
    if (motor)
    {
        fprintf(stderr, "sim: motor pulse\n");
    }
    if (active)
    {
        return sim_compass_read(field_ut, valid);
    }
    return 0;
}
#endif

static uint32_t s_power_tick;
static uint32_t s_power_timeout;
static bool s_power_saving;

static bool _sim_can_power_off(void)
{
    return true;
}

static bool _sim_is_recording(void)
{
    recorder_service_snapshot_t snapshot;
    return recorder_service_get_snapshot(&snapshot) == ESP_OK &&
           (snapshot.state == RECORDER_SERVICE_RECORDING || snapshot.state == RECORDER_SERVICE_PAUSED);
}

static esp_err_t _sim_power_request(app_manager_power_action_t action, uint32_t timeout_ms)
{
    s_power_timeout = timeout_ms;
    s_power_tick = lv_tick_get();
    s_power_saving = _sim_is_recording();
    fprintf(stderr, "sim power: %s\n", action == APP_MANAGER_POWER_OFF ? "off" : "restart");
    return s_power_saving ? recorder_service_stop() : ESP_OK;
}

static app_manager_power_status_t _sim_power_status(void)
{
    if (s_power_saving)
    {
        recorder_service_snapshot_t snapshot;
        if (recorder_service_get_snapshot(&snapshot) != ESP_OK || snapshot.state == RECORDER_SERVICE_ERROR ||
                lv_tick_elaps(s_power_tick) >= s_power_timeout)
        {
            return APP_MANAGER_POWER_SAVE_FAILED;
        }
        if (snapshot.operation_pending || snapshot.state != RECORDER_SERVICE_IDLE ||
                recorder_service_is_busy())
        {
            return APP_MANAGER_POWER_SAVING;
        }
        if (snapshot.last_error != ESP_OK)
        {
            return APP_MANAGER_POWER_SAVE_FAILED;
        }
        s_power_saving = false;
    }
    return lv_tick_elaps(s_power_tick) < 700U ? APP_MANAGER_POWER_EXECUTING : APP_MANAGER_POWER_SIMULATED;
}

/* Reserve mailbox slots for page commands and synchronous UI calls. */
#define SIM_UI_DISPATCH_RESERVE 4U

static void _sim_time_quality_event(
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
    battery_service_time_changed();
    (void)music_service_set_time_ready(
        quality != TIME_SERVICE_QUALITY_INVALID);
}

static uint32_t _sim_ui_dispatch_depth(void)
{
    uint32_t depth = CONFIG_APP_MANAGER_MAILBOX_CAPACITY;
    depth = depth > SIM_UI_DISPATCH_RESERVE ?
            depth - SIM_UI_DISPATCH_RESERVE : 1U;
    return depth < EVENT_BUS_MAX_PENDING_UI_BATCHES ?
           depth : EVENT_BUS_MAX_PENDING_UI_BATCHES;
}

esp_err_t sim_runtime_boot(bool setup_complete, bool direct_navigation)
{
    app_manager_ui_dispatch_fn dispatch = NULL;
    esp_err_t result;

    if (sim_bsp_init() != ESP_OK)
    {
        fprintf(stderr, "sim_bsp_init failed\n");
        return ESP_FAIL;
    }
    if ((sim_bsp_capabilities() &
            (BSP_CAPABILITY_DISPLAY | BSP_CAPABILITY_TOUCH |
             BSP_CAPABILITY_INPUT)) !=
            (BSP_CAPABILITY_DISPLAY | BSP_CAPABILITY_TOUCH |
             BSP_CAPABILITY_INPUT))
    {
        return ESP_ERR_INVALID_STATE;
    }

    result = event_bus_init();
    if (result != ESP_OK)
    {
        return result;
    }
    result = nv_storage_init();
    if (result != ESP_OK)
    {
        return result;
    }
    /* Adopt the stored speaker level the way the firmware does after
     * audio_service_init(), so a restart in the simulator reproduces it. */
    (void)audio_service_restore_volume();
    const factory_reset_service_config_t reset_config =
    {
        .restart = sim_backends_restart,
        .restart_context = NULL,
    };
    result = factory_reset_service_init(&reset_config);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: factory_reset_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    result = onboarding_service_init();
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: onboarding_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    static const char *s_sim_cache_dir;
    static app_product_config_t product_copy;
    const app_product_config_t *product = app_product_config_get();

    /* Device uses /data for the weather cache; the host session gets a
     * sim-owned directory instead (simulated storage root). */
    if (s_sim_cache_dir == NULL)
    {
        s_sim_cache_dir = getenv("SIM_DATA_DIR") != NULL ?
                          getenv("SIM_DATA_DIR") : "sim_data";
    }
    char sim_storage_root[240];
    const int sim_storage_len = snprintf(sim_storage_root,
                                         sizeof(sim_storage_root), "%s/apps",
                                         s_sim_cache_dir);
    if (sim_storage_len < 0 ||
            (size_t)sim_storage_len >= sizeof(sim_storage_root))
    {
        fprintf(stderr, "sim boot: app storage root path is too long\n");
        return ESP_ERR_INVALID_SIZE;
    }
    result = app_storage_init(sim_storage_root);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: app_storage_init failed %s\n",
                esp_err_to_name(result));
        return result;
    }
    product_copy = *product;
    product_copy.weather.cache_directory = s_sim_cache_dir;
    product = &product_copy;
    result = time_service_init(&product->time);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: time_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    result = event_bus_subscribe(TIME_SERVICE_MSG,
                                 TIME_SERVICE_MSG_SUB_TYPE_QUALITY,
                                 _sim_time_quality_event, NULL,
                                 EVENT_BUS_DISPATCH_PUBLISHER,
                                 &s_time_subscription);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: time event subscription failed %s\n",
                esp_err_to_name(result));
        return result;
    }
    const timer_service_config_t timer_config =
    {
        .monotonic_time_us = esp_timer_get_time,
#if SIM_MOSAICO
        .completion_cb = app_runtime_timer_completed,
#endif
    };
    result = timer_service_init(&timer_config);
    if (result != ESP_OK)
    {
        return result;
    }
    result = chore_service_init(&product->chore);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: chore_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    /* The real SD service owns the volume; its host adapter maps the mount
     * point onto the --sd-dir directory. */
    esp_err_t sd_result = sd_storage_service_register_mount_ops(
                              sim_sd_mount_ops());
    if (sd_result == ESP_OK)
    {
        const sd_storage_service_config_t sd_config =
        {
            .mount_path = host_sd_directory() != NULL ?
            host_sd_directory() : "/tmp/mt_sim_sdcard",
            .max_files = 5,
            .allocation_unit_size = 16U * 1024U,
        };
        sd_result = sd_storage_service_init(&sd_config);
    }
    if (sd_result != ESP_OK)
    {
        fprintf(stderr, "sim boot: sd mount failed %s\n",
                esp_err_to_name(sd_result));
    }
    const recorder_service_config_t recorder_config =
    {
        .directory = "MicroTech/Recordings",
        .max_duration_seconds = 30U * 60U,
        .minimum_free_bytes = 8U * 1024U * 1024U,
        /* Allow four 16 KiB allocation units for WAV and directory metadata. */
        .capture_reserve_bytes = MT_PRODUCT_INTERNAL_STORAGE ?
        64U * 1024U : 0U,
        /* Match the device product policy so the simulator exercises the same
         * capture level as the board. */
        .input_gain_db = 6U,
        .warmup_ms = 1000U,
    };
    result = recorder_service_init(&recorder_config);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: recorder_service_init failed %s\n", esp_err_to_name(result));
    }
    if (host_sd_directory() != NULL)
    {
        const file_service_config_t file_config =
        {
            .mount_path = host_sd_directory(),
            .root_relative_path = NULL,
            .max_files = 5,
            .allocation_unit_size = 16U * 1024U,
        };
        const esp_err_t file_result = file_service_init(&file_config);
        if (file_result != ESP_OK)
        {
            fprintf(stderr, "sim boot: file_service_init failed %s\n",
                    esp_err_to_name(file_result));
        }
    }
    const char *history = getenv("SIM_BATTERY_HISTORY");
    if (history && (!strcmp(history, "demo") || !strcmp(history, "offline")))
    {
        result = sim_battery_seed_history(!strcmp(history, "offline"));
        if (result != ESP_OK)
        {
            fprintf(stderr, "sim boot: battery fixture failed %s\n", esp_err_to_name(result));
            return result;
        }
    }
    result = battery_service_init();
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: battery_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    product_copy.power.observe = _sim_power_observe;
    power_service_power_ops_t power_ops = sim_power_ops;
#if SIM_MOSAICO
    const char *revision = getenv("SIM_MOSAICO_REVISION");
    power_ops.has_status_led = revision && strcmp(revision, "1.0") == 0;
    power_ops.diagnostics = _sim_diagnostics;
    power_ops.motor_pulse = _sim_motor_pulse;
#endif
    result = power_service_register_power_ops(&power_ops);
    if (result == ESP_OK)
    {
        result = power_service_init(&product->power);
    }
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: power_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }
    /* No BSP_CAPABILITY_IMU on the sim board, but level_app reads the
     * service snapshot: init the real service over the fake ops. */
    result = imu_service_register_imu_ops(&sim_imu_ops);
    if (result == ESP_OK)
    {
        result = imu_service_init(&product->imu);
    }
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: imu_service_init failed %s\n", esp_err_to_name(result));
        return result;
    }

    const bsp_screen_ops_t *screen = sim_bsp_screen_ops();
    const app_manager_config_t app_config =
    {
        .disp_port = sim_bsp_display_port(),
#if SIM_MOSAICO
        .haptic_output = app_runtime_haptic_output,
#endif
        .battery_ops = app_runtime_battery_ops(),
        .pm_callbacks = {
            .state_changed = _sim_display_changed,
            .saving = battery_service_saving,
#if SIM_MOSAICO
            .take_motion = imu_service_take_motion,
#endif
        },
        .font_sizes = s_font_sizes,
        .font_count = sizeof(s_font_sizes) / sizeof(s_font_sizes[0]),
        .res_fs_letter = 'F',
        .resource_file_count = APP_RESOURCES_FILE_COUNT,
        .resource_checksum = APP_RESOURCES_CHECKSUM,
        .image_resources = APP_RESOURCES_IMAGE_TABLE,
        .image_resource_count = APP_RESOURCES_IMAGE_COUNT,
        .device_info = {
            .panel = MT_PRODUCT_DEVICE_PANEL,
            .platform = MT_PRODUCT_DEVICE_PLATFORM,
            .internal_storage = MT_PRODUCT_INTERNAL_STORAGE,
            .ai_key = MT_PRODUCT_AI_KEY,
        },
        .screen_ops = {
            .suspend = screen->suspend,
            .resume_prepare = screen->resume_prepare,
            .resume_commit = screen->resume_commit,
            .is_suspended = screen->is_suspended,
            .is_suspend_committed = screen->is_suspend_committed,
            .set_brightness = screen->set_brightness,
            .set_brightness_temp = screen->set_brightness_temp,
        },
        .input_ops = {
            .register_handler = _input_register,
            .unregister_handler = _input_unregister,
        },
        .standby_ops = s_standby_ops,
        .standby_supported = SIM_STANDBY_SUPPORTED,
        .control_center_ops = {
            .get_wifi = _cc_get_wifi,
            .set_wifi = _cc_set_wifi,
            .get_bluetooth = _cc_get_bluetooth,
            .set_bluetooth = _cc_set_bluetooth,
            .get_bluetooth_transitioning = _cc_bluetooth_transitioning,
            .get_clock = _cc_get_clock,
            .get_volume = _cc_get_volume,
            .set_volume = _cc_set_volume,
            .set_volume_persisted = _cc_set_volume_persisted,
            .get_mute = audio_service_get_mute,
            .set_mute = audio_service_set_mute,
        },
        .power_ops = {
            .can_power_off = _sim_can_power_off,
            .is_recording = _sim_is_recording,
            .request = _sim_power_request,
            .status = _sim_power_status,
        },
        .key_action_ops = {
            .get_volume = _cc_get_volume,
            .set_volume_persisted = _cc_set_volume_persisted,
            .get_mute = audio_service_get_mute,
            .set_mute = audio_service_set_mute,
        },
        .max_resident_apps = product->app_max_resident_apps,
        .resident_policy = product->app_resident_policy,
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
        .control_task_priority = product->app_control_task_priority,
    };

    result = app_manager_init(&app_config);
    if (result != ESP_OK)
    {
        fprintf(stderr, "app_manager_init failed: %s\n",
                esp_err_to_name(result));
        return result;
    }

    /* Mailbox is ready only after app_manager_init; the device registers
     * the UI dispatcher afterwards for exactly this reason. */
    result = app_manager_get_ui_dispatch_fn(&dispatch);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: app_manager_get_ui_dispatch_fn failed %s\n", esp_err_to_name(result));
        return result;
    }
    result = event_bus_register_ui_dispatch(dispatch,
                                            _sim_ui_dispatch_depth());
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: event_bus_register_ui_dispatch failed %s\n", esp_err_to_name(result));
        return result;
    }

#ifdef SIM_MUSIC_REAL
    result = music_service_init(&product->music);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: music_service_init failed %s\n",
                esp_err_to_name(result));
        return result;
    }
#endif

    if (product->radio_enabled)
    {
        host_device_link_service_reset();
        result = weather_service_init(&product->weather);
        if (result != ESP_OK)
        {
            fprintf(stderr, "sim boot: weather_service_init failed %s\n",
                    esp_err_to_name(result));
            return result;
        }
        result = network_runtime_init();
        if (result == ESP_OK && network_runtime_is_ready())
        {
            result = connectivity_manager_init(&product->connectivity);
        }
        if (result != ESP_OK)
        {
            fprintf(stderr, "sim boot: connectivity_manager_init failed %s\n",
                    esp_err_to_name(result));
            return result;
        }
#ifdef SIM_MUSIC_REAL
        network_service_set_wifi(1U);
        (void)time_service_set_network_ready(true);
        (void)time_service_request_sync();
#endif
    }
    result = music_service_set_network_ready(network_runtime_is_ready());
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: music_service_set_network_ready failed %s\n",
                esp_err_to_name(result));
        return result;
    }

    int discovered = app_manager_builtin_discover();
    if (discovered <= 0)
    {
        fprintf(stderr, "builtin app registry empty (%d)\n", discovered);
        return ESP_ERR_NOT_FOUND;
    }

    onboarding_service_state_t onboarding = ONBOARDING_SERVICE_PENDING;
    result = onboarding_service_get_state(&onboarding);
    if (result != ESP_OK)
    {
        return result;
    }
    const bool setup_available =
        app_manager_builtin_has_app(APP_MANAGER_ID_SETUP);
    if (setup_complete && product->radio_enabled && setup_available &&
            onboarding == ONBOARDING_SERVICE_PENDING)
    {
        result = onboarding_service_complete();
        if (result != ESP_OK)
        {
            return result;
        }
        onboarding = ONBOARDING_SERVICE_COMPLETED;
    }
    if (onboarding == ONBOARDING_SERVICE_PENDING &&
            (!product->radio_enabled || !setup_available))
    {
        result = onboarding_service_defer();
        if (result == ESP_OK)
        {
            onboarding = ONBOARDING_SERVICE_DEFERRED;
        }
        else
        {
            fprintf(stderr, "sim boot: onboarding defer failed %s\n",
                    esp_err_to_name(result));
        }
    }
    const bool first_run = !direct_navigation && product->radio_enabled && setup_available &&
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
    result = app_manager_display_commit_initial();
    if (result != ESP_OK)
    {
        return result;
    }
    result = app_manager_startup_commit();
    if (result != ESP_OK)
    {
        return result;
    }

    /* Simulator policy: keep the panel awake (the firmware "never" tier).
     * PM otherwise runs on wall-clock and would suspend mid-scenario:
     * the paused worker stops draining the mailbox and synchronous UI
     * calls would block forever. Scenarios opt back in via sim.pm. */
    result = app_manager_pm_set_timeout_ms(-1);
    if (result != ESP_OK)
    {
        fprintf(stderr, "sim boot: pm timeout disable failed %s\n",
                esp_err_to_name(result));
        return result;
    }
    if (app_manager_pm_is_standby_supported())
    {
        result = app_manager_pm_set_standby_delay_ms(-1);
        if (result != ESP_OK)
        {
            fprintf(stderr, "sim boot: pm standby disable failed %s\n",
                    esp_err_to_name(result));
            return result;
        }
    }

    printf("sim runtime up: builtin apps=%d\n", discovered);
    return ESP_OK;
}
