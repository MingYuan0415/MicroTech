#define DBG_TAG "app_runtime_pm"
#include "mt_log.h"

#include "app_runtime_pm.h"

#include "app_manager.h"
#include "esp_timer.h"
#include "audio_service.h"
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    #include "camera_service.h"
#endif
#include "chore_service.h"
#include "connectivity_manager.h"
#include "imu_service.h"
#include "power_service.h"
#include "battery_service.h"
#include "device_link_service.h"
#include "file_service.h"
#include "recorder_service.h"
#include "time_service.h"
#include "timer_service.h"
#include "weather_service.h"
#include "music_service.h"
#if CONFIG_IDF_TARGET_ESP32S31
    #include "app_product_config.h"
    #include "app_standby_policy.h"
    #include "bsp_mosaico_sleep.h"
    #include "bsp_usb_console.h"
    #include "esp_attr.h"
    #include "esp_sleep.h"
    #include "esp_system.h"
    #include "network_service.h"
    #include "sd_storage_service.h"
    #include <time.h>
#endif

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#define APP_RUNTIME_SLEEP_TIMEOUT_MS 1000U

typedef struct app_runtime_sleep_context
{
    const bsp_input_ops_t *input;
    uint64_t wrist_mask;
    uint64_t key_mask;
    bool timer_wake;
    bool camera_participant;
    bool connectivity_participant;
    bool device_link_participant;
    bool imu_participant;
    bool audio_participant;
    bool time_participant;
    bool battery_participant;
    bool weather_participant;
    bool file_participant;
    bool chore_resume_required;
    bool camera_resume_required;
    bool connectivity_resume_required;
    bool device_link_resume_required;
    bool imu_resume_required;
    bool audio_resume_required;
    bool time_resume_required;
    bool weather_resume_required;
    bool power_resume_required;
    bool input_resume_required;
    bool console_resume_required;
    bool file_resume_required;
#if CONFIG_IDF_TARGET_ESP32S31
    int64_t deep_deadline_us;
    uint8_t deep_failures;
    bool deep_pending;
    bool manual_standby;
    bool connected_idle;
    bool wifi_paused;
    uint64_t deep_inputs;
    sd_storage_service_usage_t storage;
#endif
} app_runtime_sleep_context_t;

static atomic_bool s_standby_admitted = false;
static atomic_uint s_standby_request_users = 0U;
static bool s_system_pm_available;
static app_runtime_sleep_context_t s_sleep_context;
static const bsp_power_ops_t *s_bsp_power;
static const bsp_input_ops_t *s_bsp_input;
static app_manager_input_cb_t s_app_input_callback;
static void *s_app_input_context;

static bool _board_busy(void)
{
#if CONFIG_IDF_TARGET_ESP32S31
    /* An enumerated host may leave DTR low. Only an explicit request can
     * detach that host, and an open console still blocks both paths. */
    if (!s_sleep_context.manual_standby && bsp_usb_bus_active())
    {
        return true;
    }
#endif
    return (s_bsp_power && s_bsp_power->console_active && s_bsp_power->console_active()) ||
           power_service_haptic_busy();
}

static void _set_console_sleep(bool sleep)
{
    if (s_sleep_context.console_resume_required != sleep && s_bsp_power && s_bsp_power->set_console_sleep)
    {
        s_bsp_power->set_console_sleep(sleep);
        s_sleep_context.console_resume_required = sleep;
    }
}

#if CONFIG_IDF_TARGET_ESP32S31
static RTC_DATA_ATTR time_t s_sleep_epoch;
static RTC_DATA_ATTR bool s_clock_valid;

bool app_runtime_pm_retained_clock(void)
{
    if (esp_reset_reason() != ESP_RST_DEEPSLEEP)
    {
        return false;
    }
    LOG_I("deep wake causes=0x%lx pins=0x%llx elapsed_s=%lld clock_valid=%u",
          (unsigned long)esp_sleep_get_wakeup_causes(),
          (unsigned long long)esp_sleep_get_ext1_wakeup_status(),
          (long long)(time(NULL) - s_sleep_epoch), (unsigned)s_clock_valid);
    return s_clock_valid;
}

static void _defer_deep_sleep(app_runtime_sleep_context_t *sleep)
{
    /* Background wakes preserve the next attempt. Only turning the screen
     * back on resets the delay and the failure count. */
    static const uint16_t retry_seconds[] = {30, 120, 600};
    const unsigned seconds = retry_seconds[sleep->deep_failures];
    if (sleep->deep_failures + 1U < sizeof(retry_seconds) / sizeof(retry_seconds[0]))
    {
        ++sleep->deep_failures;
    }
    sleep->deep_deadline_us = esp_timer_get_time() + seconds * INT64_C(1000000);
    LOG_W("deep sleep deferred for %u s", seconds);
}

static bool _deep_due(void)
{
    timer_service_snapshot_t timers;
    return app_manager_pm_can_deep_sleep() &&
           timer_service_get_snapshot(&timers) == ESP_OK &&
           app_standby_deep_allowed(s_sleep_context.deep_deadline_us, esp_timer_get_time(), &timers);
}

static uint64_t _wake_inputs(void)
{
    uint64_t pins = s_sleep_context.key_mask;
    imu_service_motion_t motion;
    if (s_sleep_context.wrist_mask && imu_service_get_motion(&motion) == ESP_OK && motion.wrist_armed)
    {
        pins |= s_sleep_context.wrist_mask;
    }
    return pins;
}

static bool _connected_idle_active(void)
{
    return s_sleep_context.connected_idle || s_sleep_context.wifi_paused ||
           s_sleep_context.console_resume_required;
}

static const char *_idle_blocker(bool *phone_transfer)
{
    if (!s_system_pm_available || !atomic_load(&s_standby_admitted) ||
            !s_sleep_context.device_link_participant)
    {
        return "startup";
    }
    if (!system_pm_idle_available())
    {
        return "automatic disabled";
    }
    if (bsp_usb_bus_active())
    {
        return "usb";
    }
    if (!device_link_service_can_idle())
    {
        device_link_service_status_t status;
        if (_connected_idle_active() && device_link_service_get_status(&status) == ESP_OK)
        {
            *phone_transfer = status.authenticated &&
                              (status.activity_flags & (BLE_RUNTIME_ACTIVITY_FILE | BLE_RUNTIME_ACTIVITY_NETWORK));
        }
        return "link";
    }
    if (power_service_haptic_busy() || recorder_service_is_busy() || music_service_is_playing() ||
            (s_sleep_context.file_participant && file_service_is_busy()))
    {
        return "busy";
    }
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    camera_service_status_t camera;
    if (s_sleep_context.camera_participant &&
            (camera_service_get_status(&camera) != ESP_OK || camera.state == CAMERA_SERVICE_STARTING ||
             camera.state == CAMERA_SERVICE_STREAMING))
    {
        return "camera";
    }
#endif
    return NULL;
}

static bool _wifi_temporary(const connectivity_manager_status_snapshot_t *status)
{
    return status->ipv4_address && !status->profile_persisted;
}

static void _release_wifi(void)
{
    if (s_sleep_context.wifi_paused)
    {
        network_service_wifi_idle(false, 0);
        connectivity_manager_set_idle(false);
        s_sleep_context.wifi_paused = false;
    }
}

static const char *_pause_wifi(void)
{
    if (!s_sleep_context.connectivity_participant)
    {
        return NULL;
    }
    connectivity_manager_status_snapshot_t status;
    if (connectivity_manager_get_status(&status) != ESP_OK || _wifi_temporary(&status))
    {
        return "wifi";
    }
    if (!status.wifi_enabled)
    {
        _release_wifi();
        return NULL;
    }
    if (!network_service_wifi_idle(true, esp_timer_get_time() / 1000))
    {
        return "network";
    }
    if (!s_sleep_context.wifi_paused)
    {
        connectivity_manager_set_idle(true);
        s_sleep_context.wifi_paused = true;
    }
    return NULL;
}

static void _record_idle(const system_pm_idle_stats_t *window)
{
    battery_service_sleep(window->sleep_us);
    power_service_record_idle(window->sleep_us);
    power_gauge_snapshot_t gauge;
    LOG_I("connected idle window_ms=%lld sleep_ms=%lld cycles=%lu",
          (long long)(window->elapsed_us / 1000), (long long)(window->sleep_us / 1000),
          (unsigned long)window->cycles);
    if (power_service_get_gauge(&gauge) == ESP_OK &&
            power_gauge_valid(&gauge, POWER_GAUGE_REMAINING_MAH) &&
            power_gauge_valid(&gauge, POWER_GAUGE_AVERAGE_MA))
    {
        LOG_I("BQ27220 remaining_mAh=%ld average_mA=%ld",
              (long)gauge.values[POWER_GAUGE_REMAINING_MAH], (long)gauge.values[POWER_GAUGE_AVERAGE_MA]);
    }
}

static esp_err_t _app_runtime_pm_idle(app_manager_idle_request_t request)
{
    static const char *previous;
    const bool was_idle = s_sleep_context.connected_idle;
    const bool due = request != APP_MANAGER_IDLE_EXIT;
    s_sleep_context.manual_standby = request == APP_MANAGER_IDLE_MANUAL;
    bool phone_transfer = false;
    const char *blocker = due ? _idle_blocker(&phone_transfer) : NULL;
    /* BLE file and phone network traffic need the CPU. Leave Wi-Fi and
     * CDC parked unless a Wi-Fi request needs association. */
    if (due && (!blocker || phone_transfer))
    {
        const char *wifi = _pause_wifi();
        if (wifi)
        {
            blocker = wifi;
            phone_transfer = false;
        }
    }
    bool idle = due && !blocker;
    if (idle && !was_idle)
    {
        /* A cable plugged in during tickless sleep can start enumeration
         * mid-cycle. Expose the controller again after the window ends. */
        _set_console_sleep(true);
        idle = system_pm_idle_begin(_wake_inputs()) == ESP_OK;
        if (idle)
        {
            power_service_begin_idle();
        }
        else
        {
            blocker = "wake pins";
        }
    }
    if (!idle)
    {
        system_pm_idle_stats_t window = {0};
        if (was_idle)
        {
            const esp_err_t result = system_pm_idle_end(&window);
            if (result != ESP_OK)
            {
                return result;
            }
        }
        if (!phone_transfer)
        {
            _release_wifi();
            _set_console_sleep(false);
        }
        if (was_idle)
        {
            _record_idle(&window);
        }
    }
    if (due && (previous != blocker || idle != was_idle))
    {
        device_link_service_status_t status = {0};
        device_link_service_get_status(&status);
        LOG_I("connected idle=%s bound=%u acl=%u auth=%u activity=0x%x",
              blocker ? blocker : "allowed", status.bound, status.client_connected,
              status.authenticated, status.activity_flags);
    }
    previous = blocker;
    s_sleep_context.connected_idle = idle;
    return ESP_OK;
}
#endif

static bool _app_runtime_pm_is_standby_allowed(void)
{
#if CONFIG_IDF_TARGET_ESP32S31
    if (_connected_idle_active())
    {
        return false;
    }
    if (s_sleep_context.connectivity_participant && !s_sleep_context.manual_standby)
    {
        connectivity_manager_status_snapshot_t status;
        if (connectivity_manager_get_status(&status) != ESP_OK || _wifi_temporary(&status))
        {
            return false;
        }
    }
#endif
    if (!s_system_pm_available || _board_busy())
    {
        return false;
    }
    if (s_sleep_context.device_link_participant &&
            device_link_service_is_busy())
    {
        return false;
    }
    if (recorder_service_is_busy())
    {
        return false;
    }
    if (music_service_is_playing())
    {
        return false;
    }
    /* Pending deletes, a maintenance operation, or a running format block
     * standby; a mounted card with idle sessions does not. */
    if (s_sleep_context.file_participant && file_service_is_busy())
    {
        return false;
    }
    return true;
}

static esp_err_t _app_runtime_pm_complete_sleep(uint32_t timeout_ms,
        void *context);

static void _app_runtime_pm_record_first_error(esp_err_t *first_error,
        esp_err_t result)
{
    if (*first_error == ESP_OK && result != ESP_OK)
    {
        *first_error = result;
    }
}

static bool _app_runtime_pm_commit_guard(uint32_t generation, void *context)
{
    (void)context;
#if CONFIG_IDF_TARGET_ESP32S31
    if (s_sleep_context.deep_pending && !_deep_due())
    {
        return false;
    }
#endif
    /* Last gate before light sleep. The tick-time admission check and this
     * commit are separated by the whole prepare sequence, so a recording or
     * playback admitted in that window would otherwise be put to sleep under
     * an in-flight SD transfer: light sleep stops the SPI clock, the read
     * times out (0x107) and the medium is reported dead. */
    return !_board_busy() && !recorder_service_is_busy() &&
           !music_service_is_playing() &&
           (!s_sleep_context.device_link_participant ||
            !device_link_service_is_busy()) &&
           app_manager_pm_standby_commit_guard(generation, NULL);
}

static void _app_runtime_pm_commit_callback(uint32_t generation, void *context)
{
    (void)context;
    app_manager_pm_standby_commit_callback(generation, NULL);
#if CONFIG_IDF_TARGET_ESP32S31
    if (s_sleep_context.deep_pending)
    {
        s_clock_valid = time_service_get_quality() != TIME_SERVICE_QUALITY_INVALID;
        s_sleep_epoch = time(NULL);
    }
#endif
    _set_console_sleep(true);
}

static bool _app_runtime_pm_standby_request_begin(void)
{
    bool admitted = atomic_load_explicit(&s_standby_admitted,
                                         memory_order_acquire);
    if (admitted)
    {
        atomic_fetch_add_explicit(&s_standby_request_users, 1U,
                                  memory_order_acq_rel);
        admitted = atomic_load_explicit(&s_standby_admitted,
                                        memory_order_acquire);
        if (!admitted)
        {
            atomic_fetch_sub_explicit(&s_standby_request_users, 1U,
                                      memory_order_release);
        }
    }
    return admitted;
}

static esp_err_t _app_runtime_pm_request_standby(void)
{
    if (!s_system_pm_available)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (_app_runtime_pm_is_standby_allowed() &&
            _app_runtime_pm_standby_request_begin())
    {
        result = system_pm_request_standby();
        atomic_fetch_sub_explicit(&s_standby_request_users, 1U,
                                  memory_order_release);
    }
    return result;
}

static esp_err_t _app_runtime_pm_cancel_standby(void)
{
    if (!s_system_pm_available)
    {
        return ESP_OK;
    }
    return system_pm_cancel_standby();
}

static esp_err_t _app_runtime_pm_read_gauge(power_gauge_metric_t metric, int32_t *value)
{
    static const bsp_gauge_metric_t metrics[POWER_GAUGE_COUNT] =
    {
        [POWER_GAUGE_REMAINING_MAH] = BSP_GAUGE_REMAINING_MAH,
        [POWER_GAUGE_FULL_MAH] = BSP_GAUGE_FULL_MAH,
        [POWER_GAUGE_AVERAGE_MA] = BSP_GAUGE_AVERAGE_MA,
        [POWER_GAUGE_EMPTY_MIN] = BSP_GAUGE_EMPTY_MIN,
        [POWER_GAUGE_FULL_MIN] = BSP_GAUGE_FULL_MIN,
        [POWER_GAUGE_AVERAGE_MW] = BSP_GAUGE_AVERAGE_MW,
        [POWER_GAUGE_INTERNAL_DECIC] = BSP_GAUGE_INTERNAL_DECIC,
        [POWER_GAUGE_CYCLES] = BSP_GAUGE_CYCLES,
        [POWER_GAUGE_HEALTH_PERCENT] = BSP_GAUGE_HEALTH_PERCENT,
        [POWER_GAUGE_DESIGN_MAH] = BSP_GAUGE_DESIGN_MAH,
    };
    if ((unsigned)metric >= POWER_GAUGE_COUNT || !value)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return s_bsp_power && s_bsp_power->read_gauge ?
           s_bsp_power->read_gauge(metrics[metric], value) : ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t _app_runtime_pm_power_get_info(power_info_t *output)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (output == NULL || s_bsp_power == NULL || s_bsp_power->get_info == NULL)
    {
        return result;
    }

    bsp_power_info_t board_info = {0};
    result = s_bsp_power->get_info(&board_info);
    if (result == ESP_OK)
    {
        static const power_charge_phase_t phases[] =
        {
            [BSP_CHARGE_UNKNOWN] = POWER_CHARGE_UNKNOWN,
            [BSP_CHARGE_TRICKLE] = POWER_CHARGE_TRICKLE,
            [BSP_CHARGE_PRECHARGE] = POWER_CHARGE_PRECHARGE,
            [BSP_CHARGE_CONSTANT_CURRENT] = POWER_CHARGE_CONSTANT_CURRENT,
            [BSP_CHARGE_CONSTANT_VOLTAGE] = POWER_CHARGE_CONSTANT_VOLTAGE,
            [BSP_CHARGE_COMPLETE] = POWER_CHARGE_COMPLETE,
            [BSP_CHARGE_STOPPED] = POWER_CHARGE_STOPPED,
        };
        output->charge_phase = (unsigned)board_info.charge_phase < sizeof(phases) / sizeof(phases[0]) ?
                               phases[board_info.charge_phase] : POWER_CHARGE_UNKNOWN;
        output->pmu_present = board_info.pmu_present;
        output->pmu_temperature_valid = board_info.pmu_temperature_valid;
        output->pmu_temperature_decic = board_info.pmu_temperature_decic;
        output->battery_full = board_info.battery_full;
        output->system_voltage_mv = board_info.system_voltage_mv;
        output->vbus_voltage_mv = board_info.vbus_voltage_mv;
        output->battery_voltage_mv = board_info.battery_voltage_mv;
        output->battery_current_ma = board_info.battery_current_ma;
        output->battery_current_valid = board_info.battery_current_valid;
        output->battery_percent = board_info.battery_percent;
        output->is_charging = board_info.is_charging;
        output->is_discharging = board_info.is_discharging;
        output->is_vbus_connected = board_info.is_vbus_connected;
    }
    return result;
}

static void _app_runtime_pm_bsp_input_callback(bsp_key_t key,
        bsp_key_event_t event, void *user_data)
{
    (void)user_data;
    app_manager_key_t app_key;
    app_manager_key_event_t app_event;
    bool mapped = true;

    switch (key)
    {
    case BSP_KEY_HOME:
        app_key = APP_MANAGER_KEY_HOME;
        break;
    case BSP_KEY_POWER:
        app_key = APP_MANAGER_KEY_POWER;
        break;
    default:
        mapped = false;
        break;
    }

    if (mapped)
    {
        switch (event)
        {
        case BSP_KEY_EVENT_DOWN:
            app_event = APP_MANAGER_KEY_EVENT_DOWN;
            break;
        case BSP_KEY_EVENT_UP:
            app_event = APP_MANAGER_KEY_EVENT_UP;
            break;
        case BSP_KEY_EVENT_CLICK:
            app_event = APP_MANAGER_KEY_EVENT_CLICK;
            break;
        case BSP_KEY_EVENT_LONG_PRESS:
            app_event = APP_MANAGER_KEY_EVENT_LONG_PRESS;
            break;
        default:
            mapped = false;
            break;
        }
    }

    if (mapped)
    {
        const app_manager_input_cb_t callback = s_app_input_callback;
        if (callback != NULL)
        {
            callback(app_key, app_event, s_app_input_context);
        }
    }
}

static esp_err_t _app_runtime_pm_input_register(app_manager_input_cb_t callback,
        void *user_data)
{
    esp_err_t result = ESP_ERR_INVALID_ARG;
    if (callback == NULL || s_bsp_input == NULL ||
            s_bsp_input->register_handler == NULL)
    {
        return result;
    }
    if (s_app_input_callback != NULL)
    {
        result = ESP_ERR_INVALID_STATE;
        return result;
    }

    s_app_input_callback = callback;
    s_app_input_context = user_data;
    result = s_bsp_input->register_handler(_app_runtime_pm_bsp_input_callback,
                                           NULL);
    if (result != ESP_OK)
    {
        s_app_input_callback = NULL;
        s_app_input_context = NULL;
    }
    return result;
}

static esp_err_t _app_runtime_pm_input_unregister(void)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    if (s_bsp_input == NULL || s_bsp_input->unregister_handler == NULL)
    {
        return result;
    }
    result = s_bsp_input->unregister_handler();
    if (result == ESP_OK)
    {
        s_app_input_callback = NULL;
        s_app_input_context = NULL;
    }
    return result;
}

static esp_err_t _app_runtime_pm_prepare_failed(
    app_runtime_sleep_context_t *sleep, uint32_t timeout_ms,
    esp_err_t primary_error)
{
    const esp_err_t recovery_result = _app_runtime_pm_complete_sleep(timeout_ms,
        sleep);
    if (recovery_result != ESP_OK)
    {
        LOG_E("sleep rollback failed: %s", esp_err_to_name(recovery_result));
    }
    return primary_error;
}

static uint32_t _app_runtime_pm_timeout(uint32_t timeout_ms, int64_t deadline_us)
{
    if (deadline_us == 0)
    {
        return timeout_ms;
    }
    const int64_t remaining = deadline_us - esp_timer_get_time();
    return remaining > 0 ? (uint32_t)((remaining + 999) / 1000) : 0U;
}

static esp_err_t _app_runtime_pm_prepare_services(uint32_t timeout_ms,
        app_runtime_sleep_context_t *sleep, int64_t deadline_us)
{
    esp_err_t result = ESP_OK;
    if (sleep->chore_resume_required || sleep->camera_resume_required ||
            sleep->device_link_resume_required ||
            sleep->connectivity_resume_required || sleep->imu_resume_required ||
            sleep->audio_resume_required || sleep->time_resume_required ||
            sleep->weather_resume_required ||
            sleep->power_resume_required || sleep->input_resume_required ||
            sleep->console_resume_required || sleep->file_resume_required)
    {
        result = _app_runtime_pm_complete_sleep(timeout_ms, sleep);
        if (result != ESP_OK)
        {
            return result;
        }
    }

    /* Refuse before suspending any participant. Light sleep stops the SPI
     * clock, so a recording or playback that still owns the card cannot be put
     * to sleep: the transfer times out (0x107) and the fault path reports the
     * medium dead. This runs after the recovery block above so a leftover
     * obligation from an earlier attempt is still honoured first. */
    if (recorder_service_is_busy())
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* The chore worker is the first service to suspend and the last to
     * resume so its queued jobs never run while other services sleep. */
    sleep->chore_resume_required = true;
    result = chore_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
    if (result != ESP_OK)
    {
        goto rollback;
    }

#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    /* Stop preview on the camera worker before sleep or a USB restart. */
    if (sleep->camera_participant)
    {
        sleep->camera_resume_required = true;
        result = camera_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }
#endif
    if (sleep->file_participant)
    {
        /* Close admission and wait for in-flight file work. A running format
         * makes this time out, which rolls the standby request back. */
        sleep->file_resume_required = true;
        result = file_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            if (result != ESP_ERR_TIMEOUT)
            {
                sleep->file_resume_required = false;
            }
            goto rollback;
        }
    }

    if (sleep->device_link_participant)
    {
        /* The resume requirement is armed before the suspend so a
         * timed-out suspend (which may still apply later) is undone by the
         * wake or rollback path. A timeout is not a confirmed suspension:
         * standby preparation must fail, with the resume obligation kept
         * armed. A rejected command leaves no suspension to undo. */
        sleep->device_link_resume_required = true;
        const uint32_t remaining = _app_runtime_pm_timeout(timeout_ms, deadline_us);
        result = deadline_us == 0 ? device_link_service_suspend(remaining) :
                 device_link_service_prepare_shutdown(remaining);
        if (result == ESP_ERR_TIMEOUT)
        {
            goto rollback;
        }
        if (result != ESP_OK)
        {
            sleep->device_link_resume_required = false;
            goto rollback;
        }
    }

    if (sleep->weather_participant)
    {
        sleep->weather_resume_required = true;
        result = weather_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }

    if (sleep->connectivity_participant)
    {
        sleep->connectivity_resume_required = true;
        result = connectivity_manager_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }

    if (sleep->audio_participant)
    {
        bool resume_required = false;
        result = audio_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us), &resume_required);
        sleep->audio_resume_required = resume_required;
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }

    /* A screen-off pause owns its own resume, including timer-only wakes. */
    if (sleep->imu_participant &&
            (!sleep->wrist_mask || imu_service_get_state() != IMU_SERVICE_STATE_PAUSED))
    {
        sleep->imu_resume_required = true;
        result = imu_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }

    if (sleep->time_participant)
    {
        sleep->time_resume_required = true;
        result = time_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
        if (result != ESP_OK)
        {
            goto rollback;
        }
    }

    /* Let a timer that expired during preparation finish its alert. */
    if (!deadline_us && _board_busy())
    {
        result = ESP_ERR_INVALID_STATE;
        goto rollback;
    }
    sleep->power_resume_required = true;
    result = power_service_suspend(_app_runtime_pm_timeout(timeout_ms, deadline_us));
    if (result != ESP_OK)
    {
        goto rollback;
    }

    if (deadline_us != 0)
    {
        return ESP_OK;
    }
    sleep->input_resume_required = true;
    result = sleep->input->prepare_sleep(timeout_ms);
    if (result != ESP_OK)
    {
        goto rollback;
    }
    if (!app_manager_pm_standby_prepare_guard())
    {
        result = ESP_ERR_INVALID_STATE;
        goto rollback;
    }
    return result;

rollback:
    return _app_runtime_pm_prepare_failed(sleep, timeout_ms, result);
}

#if CONFIG_IDF_TARGET_ESP32S31
static esp_err_t _prepare_deep_sleep(app_runtime_sleep_context_t *sleep)
{
    const bsp_media_ops_t *media = bsp_hal_get_media();
    if (media)
    {
        esp_err_t result = sd_storage_service_shutdown_acquire(&sleep->storage);
        if (result == ESP_OK && media->is_mounted() && media->sync)
        {
            result = media->sync();
        }
        if (result != ESP_OK)
        {
            return result;
        }
    }
    sleep->deep_inputs = _wake_inputs();
    return bsp_mosaico_prepare_deep_sleep(&sleep->deep_inputs);
}
#endif

static esp_err_t _app_runtime_pm_prepare_sleep(uint32_t timeout_ms, void *context)
{
#if CONFIG_IDF_TARGET_ESP32S31
    app_runtime_sleep_context_t *sleep = context;
    const bool deep = _deep_due();
    esp_err_t result = ESP_OK;
    if (deep && sleep->battery_participant)
    {
        result = battery_service_flush(250);
    }
    if (result == ESP_OK)
    {
        result = _app_runtime_pm_prepare_services(timeout_ms, sleep, 0);
    }
    if (deep && result == ESP_OK)
    {
        result = _prepare_deep_sleep(sleep);
        sleep->deep_pending = result == ESP_OK;
        if (!sleep->deep_pending)
        {
            result = _app_runtime_pm_prepare_failed(sleep, timeout_ms, result);
        }
    }
    if (deep && result != ESP_OK)
    {
        _defer_deep_sleep(sleep);
    }
    return result;
#else
    return _app_runtime_pm_prepare_services(timeout_ms, context, 0);
#endif
}

esp_err_t app_runtime_pm_prepare_shutdown(int64_t deadline_us)
{
    const esp_err_t result = _app_runtime_pm_cancel_standby();
    if (result != ESP_OK)
    {
        return result;
    }
    /* No input suspension or light-sleep commit. Keep the PMU bus and UI live. */
    return _app_runtime_pm_prepare_services(APP_RUNTIME_SLEEP_TIMEOUT_MS,
                                            &s_sleep_context, deadline_us);
}

esp_err_t app_runtime_pm_restore_shutdown(void)
{
    return _app_runtime_pm_complete_sleep(APP_RUNTIME_SLEEP_TIMEOUT_MS, &s_sleep_context);
}

static esp_err_t _app_runtime_pm_complete_sleep(uint32_t timeout_ms,
        void *context)
{
    app_runtime_sleep_context_t *sleep = context;
    esp_err_t first_error = ESP_OK;
#if CONFIG_IDF_TARGET_ESP32S31
    if (sleep->deep_pending)
    {
        /* A successful deep entry cold boots and never reaches completion. */
        bsp_mosaico_abort_deep_sleep();
        sleep->deep_pending = false;
        _defer_deep_sleep(sleep);
    }
    if (sleep->storage.token)
    {
        first_error = sd_storage_service_usage_release(&sleep->storage);
        sleep->storage.token = 0;
    }
#endif

    _set_console_sleep(false);
    if (sleep->input_resume_required)
    {
        const esp_err_t result = sleep->input->complete_sleep(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->input_resume_required = false;
        }
    }
    if (sleep->file_resume_required)
    {
        const esp_err_t result = file_service_resume();
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->file_resume_required = false;
        }
    }
    if (sleep->power_resume_required)
    {
        const esp_err_t result = power_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->power_resume_required = false;
        }
    }
    if (sleep->time_resume_required)
    {
        const esp_err_t result = time_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->time_resume_required = false;
        }
    }
    if (sleep->imu_resume_required)
    {
        const esp_err_t result = imu_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->imu_resume_required = false;
        }
    }
    if (sleep->audio_resume_required)
    {
        const esp_err_t result = audio_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->audio_resume_required = false;
        }
    }
    if (sleep->connectivity_resume_required)
    {
        const esp_err_t result = connectivity_manager_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->connectivity_resume_required = false;
        }
    }
    if (sleep->weather_resume_required)
    {
        const esp_err_t result = weather_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->weather_resume_required = false;
        }
    }
    if (sleep->device_link_resume_required)
    {
        const esp_err_t result = device_link_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->device_link_resume_required = false;
        }
    }
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    if (sleep->camera_resume_required)
    {
        camera_service_resume();
        sleep->camera_resume_required = false;
    }
#endif
    if (sleep->chore_resume_required)
    {
        const esp_err_t result = chore_service_resume(timeout_ms);
        _app_runtime_pm_record_first_error(&first_error, result);
        if (result == ESP_OK)
        {
            sleep->chore_resume_required = false;
        }
    }
    return first_error;
}

static void _app_runtime_pm_display_changed(app_manager_pm_state_t state, bool wrist_wake)
{
    if (state == APP_MANAGER_PM_DIM)
    {
        battery_service_display(POWER_MODE_DIM);
        power_service_set_display_mode(POWER_MODE_DIM);
        return;
    }
    if (state != APP_MANAGER_PM_SCREEN_OFF && state != APP_MANAGER_PM_ACTIVE)
    {
        return;
    }
    const bool off = state == APP_MANAGER_PM_SCREEN_OFF;
#if CONFIG_IDF_TARGET_ESP32S31
    const uint32_t delay_ms = app_product_config_get()->deep_sleep_after_ms;
    if (!off)
    {
        s_sleep_context.deep_deadline_us = 0;
        s_sleep_context.deep_failures = 0;
    }
    else if (delay_ms && !s_sleep_context.deep_deadline_us)
    {
        /* A timer-only wake returns to SCREEN_OFF without turning on the display. */
        s_sleep_context.deep_deadline_us = esp_timer_get_time() + (int64_t)delay_ms * 1000;
        LOG_I("screen off standby_ms=%ld wrist=%u", (long)app_manager_pm_get_standby_delay_ms(), wrist_wake);
    }
#endif
    battery_service_display(off ? POWER_MODE_SCREEN_OFF : POWER_MODE_ACTIVE);
    power_service_set_display_mode(off ? POWER_MODE_SCREEN_OFF : POWER_MODE_ACTIVE);
    if (!s_sleep_context.wrist_mask || !s_sleep_context.imu_participant)
    {
        return;
    }

    esp_err_t result;
    if (off)
    {
        result = imu_service_suspend(APP_RUNTIME_SLEEP_TIMEOUT_MS);
        if (result == ESP_OK)
        {
            result = imu_service_set_wrist_wake(wrist_wake);
        }
    }
    else
    {
        result = imu_service_resume(APP_RUNTIME_SLEEP_TIMEOUT_MS);
        /* A failed wake-mode transfer leaves sampling paused. Retry it once
         * here because the display reports its ACTIVE transition only once. */
        if (result == ESP_FAIL)
        {
            result = imu_service_resume(APP_RUNTIME_SLEEP_TIMEOUT_MS);
        }
    }
    if (result != ESP_OK)
    {
        LOG_W("IMU display transition failed: %d", (int)result);
    }
}

app_manager_pm_callbacks_t app_runtime_pm_get_callbacks(void)
{
    return (app_manager_pm_callbacks_t)
    {
        .state_changed = _app_runtime_pm_display_changed,
        .saving = battery_service_saving,
#if CONFIG_IDF_TARGET_ESP32S31
        .idle = _app_runtime_pm_idle,
#endif
        .take_motion = s_sleep_context.wrist_mask ? imu_service_take_motion : NULL,
    };
}

static void _app_runtime_pm_plan_wake(system_pm_wake_plan_t *plan, void *context)
{
    const app_runtime_sleep_context_t *sleep = context;
#if CONFIG_IDF_TARGET_ESP32S31
    if (sleep->deep_pending)
    {
        plan->deep_sleep = true;
        plan->gpio_mask &= sleep->deep_inputs;
        return;
    }
#endif
    imu_service_motion_t motion;
    if (sleep->wrist_mask && (imu_service_get_motion(&motion) != ESP_OK || !motion.wrist_armed))
    {
        plan->gpio_mask &= ~sleep->wrist_mask;
    }
    bool feedback;
    if (sleep->timer_wake && app_manager_haptics_get(&feedback, NULL) == ESP_OK && feedback)
    {
        plan->deadline_us = timer_service_next_deadline_us();
    }
#if CONFIG_IDF_TARGET_ESP32S31
    if (sleep->deep_deadline_us && app_manager_pm_can_deep_sleep())
    {
        const int64_t now = esp_timer_get_time();
        int64_t deep = sleep->deep_deadline_us;
        timer_service_snapshot_t timers;
        if (timer_service_get_snapshot(&timers) != ESP_OK ||
                app_standby_timer_active(timers.focus_state) ||
                app_standby_timer_active(timers.stopwatch_state) ||
                timers.countdown_state == TIMER_SERVICE_PAUSED)
        {
            return;
        }
        if (timers.countdown_state == TIMER_SERVICE_RUNNING)
        {
            /* A silent countdown needs no early alert. It can make a cold
             * boot safe once it expires, unlike a repeating focus session. */
            const int64_t end = timer_service_next_deadline_us();
            if (end > deep)
            {
                deep = end;
            }
        }
        plan->deadline_us = app_standby_deadline(deep, plan->deadline_us, now);
        /* Crossing the threshold during preparation requires another pass
         * through the flush and storage guards before a cold wake is safe. */
        if (deep <= now)
        {
            plan->deadline_us = now;
        }
    }
#endif
}

static bool _confirm_wrist_wake(void)
{
    return imu_service_take_motion(true);
}

static void _app_runtime_pm_system_wake_callback(
    const system_pm_wake_event_t *event, void *context)
{
    (void)context;
    battery_service_sleep(event->sleep_us);
    /* Products with a dedicated key as their only source wake the display
     * on every completion. Shared lines and timers require classification. */
    if (!s_sleep_context.wrist_mask && !s_sleep_context.timer_wake)
    {
        power_service_record_wake(event->reason == SYSTEM_PM_WAKE_REASON_SLEEP_ERROR ?
                                  POWER_WAKE_FAILED : POWER_WAKE_KEY, event->sleep_us);
        (void)app_manager_pm_notify_system_wake();
        return;
    }

    power_wake_reason_t reason = POWER_WAKE_OTHER;
    if (event->reason == SYSTEM_PM_WAKE_REASON_SLEEP_ERROR)
    {
        reason = POWER_WAKE_FAILED;
    }
    else if (event->gpio_wakeup_mask & s_sleep_context.key_mask)
    {
        reason = POWER_WAKE_KEY;
    }
    else if ((event->gpio_wakeup_mask & s_sleep_context.wrist_mask) &&
             event->gpio_num != SYSTEM_PM_WAKE_SOURCE_NONE)
    {
        reason = POWER_WAKE_WRIST;
    }
    else if (event->reason == SYSTEM_PM_WAKE_REASON_TIMER)
    {
        reason = POWER_WAKE_TIMER;
    }
    power_service_record_wake(reason, event->sleep_us);
    timer_service_notify_wake();
    /* A failed peripheral restore replaces the wake reason with SLEEP_ERROR.
     * Keep a confirmed key or wrist request through the worker's retry. */
    const bool retry_input = event->complete_result != ESP_OK &&
                             event->gpio_num != SYSTEM_PM_WAKE_SOURCE_NONE;
    if (reason == POWER_WAKE_KEY || reason == POWER_WAKE_WRIST || retry_input)
    {
        (void)app_manager_pm_notify_system_wake();
    }
    else
    {
        (void)app_manager_pm_notify_background_wake();
    }
}

void app_runtime_pm_reset(void)
{
    s_system_pm_available = false;
    memset(&s_sleep_context, 0, sizeof(s_sleep_context));
    s_bsp_power = NULL;
    s_bsp_input = NULL;
    s_app_input_callback = NULL;
    s_app_input_context = NULL;
}

void app_runtime_pm_close_admission(void)
{
    atomic_store_explicit(&s_standby_admitted, false, memory_order_release);
    while (atomic_load_explicit(&s_standby_request_users,
                                memory_order_acquire) != 0U)
    {
        vTaskDelay(1);
    }
}

void app_runtime_pm_open_admission(void)
{
    atomic_store_explicit(&s_standby_admitted, true, memory_order_release);
}

esp_err_t app_runtime_pm_build_system_config(system_pm_config_t *config,
        bool system_pm_supported)
{
    esp_err_t result = ESP_ERR_INVALID_STATE;
    s_system_pm_available = false;
    if (config == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    s_bsp_input = bsp_hal_get_input();
    if (s_bsp_input == NULL)
    {
        return result;
    }

    bsp_wakeup_descriptor_t descriptor;
    result = bsp_get_wakeup_descriptor(&descriptor);
    if (result != ESP_OK)
    {
        return result;
    }

    memset(config, 0, sizeof(*config));
    for (int gpio = 0; gpio < 64; ++gpio)
    {
        const uint64_t bit = UINT64_C(1) << gpio;
        if ((descriptor.gpio_mask & bit) == 0)
        {
            continue;
        }
        if (config->wake_source_count == SYSTEM_PM_MAX_WAKE_SOURCES)
        {
            result = ESP_ERR_INVALID_SIZE;
            return result;
        }
        system_pm_wake_source_t *source =
            &config->wake_sources[config->wake_source_count++];
        source->gpio_num = gpio;
        source->digital = (descriptor.digital_mask & bit) != 0;
        if (descriptor.wrist_mask & bit)
        {
            source->confirm = _confirm_wrist_wake;
        }
        source->active_level = (descriptor.active_low_mask & bit) != 0 ?
                               SYSTEM_PM_WAKE_LEVEL_LOW :
                               SYSTEM_PM_WAKE_LEVEL_HIGH;
    }
    if (config->wake_source_count == 0)
    {
        /* Some boards have no RTC-capable key GPIO and deliberately use the
         * app-manager screen-off path. Other boards must fail closed: an empty
         * wake-source set means the board descriptor or wiring regressed. */
        result = system_pm_supported ? ESP_ERR_INVALID_STATE :
                 ESP_ERR_NOT_SUPPORTED;
        return result;
    }

    s_sleep_context.input = s_bsp_input;
    s_sleep_context.wrist_mask = descriptor.wrist_mask;
    s_sleep_context.key_mask = descriptor.gpio_mask & ~descriptor.wrist_mask;
    config->plan_wake = _app_runtime_pm_plan_wake;
    config->prepare_sleep = _app_runtime_pm_prepare_sleep;
    config->complete_sleep = _app_runtime_pm_complete_sleep;
    config->sleep_hook_context = &s_sleep_context;
    config->prepare_timeout_ms = APP_RUNTIME_SLEEP_TIMEOUT_MS;
    config->wake_callback = _app_runtime_pm_system_wake_callback;
    config->commit_guard = _app_runtime_pm_commit_guard;
    config->commit_callback = _app_runtime_pm_commit_callback;
    config->commit_context = NULL;
    s_system_pm_available = true;
    return result;
}

app_manager_input_ops_t app_runtime_pm_get_input_ops(void)
{
    return (app_manager_input_ops_t)
    {
        .register_handler = _app_runtime_pm_input_register,
        .unregister_handler = _app_runtime_pm_input_unregister,
    };
}

app_manager_standby_ops_t app_runtime_pm_get_standby_ops(void)
{
    return (app_manager_standby_ops_t)
    {
        .request_standby = _app_runtime_pm_request_standby,
        .cancel_standby = _app_runtime_pm_cancel_standby,
        .is_standby_allowed = _app_runtime_pm_is_standby_allowed,
    };
}

esp_err_t app_runtime_pm_prepare_power(bsp_capabilities_t capabilities)
{
    esp_err_t result = ESP_OK;
    s_sleep_context.timer_wake = (capabilities & BSP_CAPABILITY_MOTOR) != 0;
    if ((capabilities & BSP_CAPABILITY_POWER) != 0)
    {
        s_bsp_power = bsp_hal_get_power();
        if (s_bsp_power == NULL)
        {
            result = ESP_ERR_INVALID_STATE;
            return result;
        }
        const power_service_power_ops_t power_ops =
        {
            .is_available = s_bsp_power->is_available,
            .get_info = _app_runtime_pm_power_get_info,
            .read_gauge = s_bsp_power->read_gauge ? _app_runtime_pm_read_gauge : NULL,
            .gauge_design_mah = s_bsp_power->gauge_design_mah,
            .poll_irq = s_bsp_power->poll_irq,
            .diagnostics = s_bsp_power->diagnostics,
            .motor_pulse = s_bsp_power->motor_pulse,
            .has_status_led = s_bsp_power->has_status_led,
        };
        result = power_service_register_power_ops(&power_ops);
    }
    else
    {
        LOG_W("PMU unavailable; power snapshots remain invalid");
    }
    return result;
}

void app_runtime_pm_clear_power(void)
{
    s_bsp_power = NULL;
}

void app_runtime_pm_set_connectivity_participant(bool enabled)
{
    s_sleep_context.connectivity_participant = enabled;
}

void app_runtime_pm_set_device_link_participant(bool enabled)
{
    s_sleep_context.device_link_participant = enabled;
}

void app_runtime_pm_set_camera_participant(bool enabled)
{
    s_sleep_context.camera_participant = enabled;
}

void app_runtime_pm_set_imu_participant(bool enabled)
{
    s_sleep_context.imu_participant = enabled;
}

void app_runtime_pm_set_audio_participant(bool enabled)
{
    s_sleep_context.audio_participant = enabled;
}

void app_runtime_pm_set_time_participant(bool enabled)
{
    s_sleep_context.time_participant = enabled;
}

void app_runtime_pm_set_battery_participant(bool enabled)
{
    s_sleep_context.battery_participant = enabled;
}

void app_runtime_pm_set_weather_participant(bool enabled)
{
    s_sleep_context.weather_participant = enabled;
}

void app_runtime_pm_set_file_participant(bool enabled)
{
    s_sleep_context.file_participant = enabled;
}

void app_runtime_pm_detach_bsp(void)
{
    s_system_pm_available = false;
    s_bsp_input = NULL;
    s_sleep_context.input = NULL;
    s_app_input_callback = NULL;
    s_app_input_context = NULL;
}
