#define DBG_TAG "runtime_power"
#include "mt_log.h"

#include "app_runtime_power.h"
#include "app_runtime_pm.h"
#include "bsp_hal.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "music_service.h"
#include "recorder_service.h"
#include "sd_storage_service.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S31
    #include "bsp_usb_console.h"
#endif

#include <stdatomic.h>

#define POWER_OFF_WAIT_MS 2000U

static atomic_bool s_admitted;
static atomic_bool s_running;
static atomic_int s_status;
static int64_t s_deadline_us;
static bool s_recorder;
static bool s_music;
static bool s_sd;
static bool s_download;

static bool _power_can_shutdown(void)
{
    const bsp_power_ops_t *power = bsp_hal_get_power();
    return power != NULL && power->power_off != NULL &&
           (power->is_available == NULL || power->is_available());
}

static bool _power_recording(void)
{
    recorder_service_snapshot_t snapshot;
    return atomic_load(&s_admitted) && s_recorder &&
           recorder_service_get_snapshot(&snapshot) == ESP_OK &&
           (snapshot.state == RECORDER_SERVICE_RECORDING ||
            snapshot.state == RECORDER_SERVICE_PAUSED);
}

static bool _power_before_deadline(int64_t deadline)
{
    return atomic_load(&s_admitted) && esp_timer_get_time() < deadline;
}

static bool _power_finish_recorder(int64_t deadline)
{
    uint32_t stop_id = 0;
    bool pending = atomic_load(&s_status) == APP_MANAGER_POWER_SAVING;
    recorder_service_snapshot_t snapshot;
    while (_power_before_deadline(deadline))
    {
        if (recorder_service_get_snapshot(&snapshot) != ESP_OK ||
                (stop_id != 0 && snapshot.operation_id != stop_id))
        {
            return false;
        }
        if (snapshot.operation_pending)
        {
            pending = true;
            vTaskDelay(1);
            continue;
        }
        if ((pending && snapshot.state == RECORDER_SERVICE_ERROR) ||
                (stop_id != 0 && (snapshot.last_error != ESP_OK ||
                                  snapshot.state != RECORDER_SERVICE_IDLE)))
        {
            return false;
        }
        if (snapshot.state == RECORDER_SERVICE_RECORDING ||
                snapshot.state == RECORDER_SERVICE_PAUSED ||
                snapshot.state == RECORDER_SERVICE_PLAYING)
        {
            const bool playback = snapshot.state == RECORDER_SERVICE_PLAYING;
            if (!playback)
            {
                atomic_store(&s_status, APP_MANAGER_POWER_SAVING);
            }
            const uint32_t previous = snapshot.operation_id;
            const esp_err_t result = playback ? recorder_service_stop_playback() :
                                     recorder_service_stop();
            if (result != ESP_OK || recorder_service_get_snapshot(&snapshot) != ESP_OK ||
                    snapshot.operation_id == previous)
            {
                return false;
            }
            stop_id = snapshot.operation_id;
        }
        else if (!recorder_service_is_busy())
        {
            return true;
        }
        vTaskDelay(1);
    }
    return false;
}

static bool _power_lock_storage(int64_t deadline, sd_storage_service_usage_t *usage)
{
    while (_power_before_deadline(deadline))
    {
        sd_storage_service_snapshot_t snapshot;
        if (sd_storage_service_get_snapshot(&snapshot) != ESP_OK)
        {
            return false;
        }
        if (snapshot.phase == SD_STORAGE_SERVICE_PHASE_UNMOUNTED ||
                snapshot.phase == SD_STORAGE_SERVICE_PHASE_ERROR)
        {
            return !snapshot.maintenance && snapshot.access_users == 0U && snapshot.session_users == 0U;
        }
        if (snapshot.mounted && sd_storage_service_usage_acquire(
                    SD_STORAGE_SERVICE_USAGE_MAINTENANCE, usage) == ESP_OK)
        {
            return true;
        }
        vTaskDelay(1);
    }
    return false;
}

static app_manager_power_status_t _power_execute(app_manager_power_action_t action)
{
    const int64_t deadline = s_deadline_us;
    if (!_power_before_deadline(deadline))
    {
        return APP_MANAGER_POWER_BUSY;
    }
    if (s_recorder && !_power_finish_recorder(deadline))
    {
        return atomic_load(&s_status) == APP_MANAGER_POWER_SAVING ?
               APP_MANAGER_POWER_SAVE_FAILED : APP_MANAGER_POWER_BUSY;
    }
    atomic_store(&s_status, APP_MANAGER_POWER_EXECUTING);
    if (s_music && music_service_is_playing() && music_service_stop() != ESP_OK)
    {
        return APP_MANAGER_POWER_BUSY;
    }
    if (!_power_before_deadline(deadline) || app_runtime_pm_prepare_shutdown(deadline) != ESP_OK)
    {
        return APP_MANAGER_POWER_BUSY;
    }
    sd_storage_service_usage_t usage = {0};
    app_manager_power_status_t status = APP_MANAGER_POWER_BUSY;
    if ((!s_sd || _power_lock_storage(deadline, &usage)) && _power_before_deadline(deadline) &&
            !recorder_service_is_busy() && !music_service_is_playing())
    {
        status = APP_MANAGER_POWER_FAILED;
        const bsp_media_ops_t *media = usage.token != 0U ? bsp_hal_get_media() : NULL;
        if (media && media->sync && media->sync() != ESP_OK)
        {
            LOG_E("media sync failed before shutdown");
            status = APP_MANAGER_POWER_SAVE_FAILED;
        }
        else if (action == APP_MANAGER_POWER_RESTART)
        {
#if CONFIG_IDF_TARGET_ESP32S31
            if (s_download)
            {
                bsp_usb_restart_for_download();
            }
            else
#endif
            {
                esp_restart();
            }
        }
        else if (_power_can_shutdown())
        {
            const esp_err_t result = bsp_hal_get_power()->power_off();
            if (result == ESP_OK)
            {
                vTaskDelay(pdMS_TO_TICKS(POWER_OFF_WAIT_MS));
            }
            LOG_E("PMU shutdown returned with power still on: %d", (int)result);
        }
    }
    if (usage.token != 0U)
    {
        (void)sd_storage_service_usage_release(&usage);
    }
    if (app_runtime_pm_restore_shutdown() != ESP_OK)
    {
        LOG_E("service recovery pending after power request");
    }
    return status;
}

static void _power_worker(void *arg)
{
    const app_manager_power_action_t action = (app_manager_power_action_t)(uintptr_t)arg;
    const app_manager_power_status_t result = _power_execute(action);
    atomic_store(&s_status, result);
    atomic_store(&s_running, false);
    vTaskDelete(NULL);
}

static esp_err_t _power_begin(app_manager_power_action_t action, uint32_t timeout_ms, bool download)
{
    if (timeout_ms == 0U || (action != APP_MANAGER_POWER_OFF && action != APP_MANAGER_POWER_RESTART))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (atomic_exchange(&s_running, true))
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (!atomic_load(&s_admitted) || (action == APP_MANAGER_POWER_OFF && !_power_can_shutdown()))
    {
        atomic_store(&s_running, false);
        return ESP_ERR_INVALID_STATE;
    }
    s_download = download;
    s_deadline_us = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    atomic_store(&s_status, _power_recording() ? APP_MANAGER_POWER_SAVING : APP_MANAGER_POWER_EXECUTING);
    if (xTaskCreatePinnedToCore(_power_worker, "power_action", 6144U,
                                (void *)(uintptr_t)action, 5U, NULL,
                                CONFIG_MAIN_PROJECT_TASK_CORE_ID) != pdPASS)
    {
        atomic_store(&s_running, false);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t _power_request(app_manager_power_action_t action, uint32_t timeout_ms)
{
    return _power_begin(action, timeout_ms, false);
}

esp_err_t app_runtime_power_usb_restart(bool download)
{
#if CONFIG_IDF_TARGET_ESP32S31
    return _power_begin(APP_MANAGER_POWER_RESTART, 5000, download);
#else
    (void)download;
    return ESP_ERR_NOT_SUPPORTED;
#endif
}

static app_manager_power_status_t _power_status(void)
{
    return (app_manager_power_status_t)atomic_load(&s_status);
}

app_manager_power_ops_t app_runtime_power_get_ops(void)
{
    return (app_manager_power_ops_t)
    {
        .can_power_off = _power_can_shutdown,
        .is_recording = _power_recording,
        .request = _power_request,
        .status = _power_status,
    };
}

void app_runtime_power_open(bool recorder, bool music, bool sd)
{
    s_recorder = recorder;
    s_music = music;
    s_sd = sd;
    atomic_store(&s_admitted, true);
}

void app_runtime_power_close(void)
{
    atomic_store(&s_admitted, false);
    while (atomic_load(&s_running))
    {
        vTaskDelay(1);
    }
}
