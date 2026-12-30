#include "app_runtime_power.h"
#include "battery_service.h"
#include "app_runtime_pm.h"
#include "bsp_usb_console.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "music_service.h"
#include "recorder_service.h"
#include "sd_storage_service.h"

#include <assert.h>
#include <stddef.h>

static TaskFunction_t s_worker;
static void *s_argument;
static int64_t s_now;
static recorder_service_snapshot_t s_snapshot;
static bool s_fail_save;
static bool s_storage_busy;
static bool s_prepared;
static bool s_locked;
static bool s_media_sync_enabled;
static unsigned s_media_sync_count;
static esp_err_t s_media_sync_result;
static int64_t s_media_sync_advance_us;
static bool s_physically_mounted = true;
static unsigned s_off_count;
static unsigned s_restart_count;
static unsigned s_download_count;
static esp_err_t s_off_result;

void test_log_write(const char *level, const char *tag, const char *format, ...)
{
    (void)level;
    (void)tag;
    (void)format;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name,
                                   uint32_t stack_depth, void *argument,
                                   UBaseType_t priority, TaskHandle_t *task,
                                   BaseType_t core_id)
{
    (void)name;
    (void)stack_depth;
    (void)priority;
    (void)task;
    assert(core_id == CONFIG_MAIN_PROJECT_TASK_CORE_ID);
    assert(s_worker == NULL);
    s_worker = entry;
    s_argument = argument;
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task)
{
    assert(task == NULL);
    s_worker = NULL;
}

esp_err_t battery_service_flush(uint32_t timeout_ms)
{
    assert(timeout_ms == 250);
    return ESP_ERR_TIMEOUT;
}

int64_t esp_timer_get_time(void)
{
    return s_now;
}

void vTaskDelay(TickType_t ticks)
{
    s_now += ticks * 1000;
    if (s_snapshot.operation_pending)
    {
        assert(!s_prepared);
        s_snapshot.operation_pending = false;
        s_snapshot.state = s_fail_save ? RECORDER_SERVICE_ERROR : RECORDER_SERVICE_IDLE;
        s_snapshot.last_error = s_fail_save ? ESP_FAIL : ESP_OK;
    }
}

esp_err_t recorder_service_get_snapshot(recorder_service_snapshot_t *snapshot)
{
    *snapshot = s_snapshot;
    return ESP_OK;
}

bool recorder_service_is_busy(void)
{
    return s_snapshot.operation_pending;
}

esp_err_t recorder_service_stop(void)
{
    ++s_snapshot.operation_id;
    s_snapshot.operation_pending = true;
    return ESP_OK;
}

esp_err_t recorder_service_stop_playback(void)
{
    return recorder_service_stop();
}

bool music_service_is_playing(void)
{
    return false;
}

esp_err_t music_service_stop(void)
{
    return ESP_OK;
}

esp_err_t app_runtime_pm_prepare_shutdown(int64_t deadline_us)
{
    assert(!s_snapshot.operation_pending && s_now < deadline_us);
    s_prepared = true;
    return ESP_OK;
}

esp_err_t app_runtime_pm_restore_shutdown(void)
{
    assert(s_prepared && !s_locked);
    s_prepared = false;
    return ESP_OK;
}

esp_err_t sd_storage_service_shutdown_acquire(sd_storage_service_usage_t *usage)
{
    assert(s_prepared && !s_locked);
    if (s_storage_busy)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_locked = true;
    usage->token = 2U;
    usage->generation = 1U;
    return ESP_OK;
}

esp_err_t sd_storage_service_usage_release(const sd_storage_service_usage_t *usage)
{
    assert(s_locked && usage->token == 2U);
    s_locked = false;
    return ESP_OK;
}

static esp_err_t _test_media_sync(void)
{
    assert(s_locked && s_prepared);
    ++s_media_sync_count;
    s_now += s_media_sync_advance_us;
    return s_media_sync_result;
}

static bool _test_is_mounted(void)
{
    assert(s_locked && s_prepared);
    return s_physically_mounted;
}

const bsp_media_ops_t *bsp_hal_get_media(void)
{
    static const bsp_media_ops_t sync_ops =
    {
        .sync = _test_media_sync,
        .is_mounted = _test_is_mounted,
    };
    static const bsp_media_ops_t no_sync_ops = {.is_mounted = _test_is_mounted};
    return s_media_sync_enabled ? &sync_ops : &no_sync_ops;
}

static esp_err_t _test_off(void)
{
    assert(s_locked && s_prepared);
    ++s_off_count;
    return s_off_result;
}

const bsp_power_ops_t *bsp_hal_get_power(void)
{
    static const bsp_power_ops_t ops = {.power_off = _test_off};
    return &ops;
}

void esp_restart(void)
{
    assert(s_locked && s_prepared);
    ++s_restart_count;
}

void bsp_usb_restart_for_download(void)
{
    assert(s_locked && s_prepared);
    ++s_download_count;
}

int main(void)
{
    const app_manager_power_ops_t ops = app_runtime_power_get_ops();
    app_runtime_power_open(true, true, true);
    s_snapshot.state = RECORDER_SERVICE_RECORDING;
    assert(ops.can_power_off() && ops.is_recording());
    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_OK);
    assert(ops.status() == APP_MANAGER_POWER_SAVING);
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_ERR_INVALID_STATE);
    s_worker(s_argument);
    assert(s_off_count == 1U && !s_locked && !s_prepared);
    assert(s_now >= 2000000 && ops.status() == APP_MANAGER_POWER_FAILED);

    s_snapshot.state = RECORDER_SERVICE_PAUSED;
    s_fail_save = true;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED && s_restart_count == 0U);

    s_snapshot.state = RECORDER_SERVICE_IDLE;
    s_storage_busy = true;
    const int64_t start = s_now;
    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_now - start == 10000000 && ops.status() == APP_MANAGER_POWER_BUSY);
    assert(s_off_count == 1U && !s_prepared);

    s_storage_busy = false;
    s_off_result = ESP_FAIL;
    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_off_count == 2U && !s_locked && !s_prepared);
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_restart_count == 1U && !s_locked && !s_prepared);

    s_off_result = ESP_OK;
    s_media_sync_enabled = true;
    s_media_sync_result = ESP_OK;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == 1U && s_restart_count == 2U);
    assert(!s_locked && !s_prepared);

    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == 2U && s_off_count == 3U);
    assert(!s_locked && !s_prepared);

    s_media_sync_result = ESP_FAIL;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == 3U && s_restart_count == 2U && s_off_count == 3U);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED && !s_locked && !s_prepared);

    assert(app_runtime_power_usb_restart(true) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == 4U && s_download_count == 0U);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED);
    s_media_sync_result = ESP_OK;
    assert(app_runtime_power_usb_restart(true) == ESP_OK);
    assert(app_runtime_power_usb_restart(false) == ESP_ERR_INVALID_STATE);
    s_worker(s_argument);
    assert(s_media_sync_count == 5U && s_download_count == 1U && s_restart_count == 2U);
    assert(app_runtime_power_usb_restart(false) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == 6U && s_download_count == 1U && s_restart_count == 3U);

    /* An unmount that failed to sync retains its physical mount. */
    s_media_sync_result = ESP_FAIL;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED);
    assert(s_restart_count == 3U && !s_locked && !s_prepared);
    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED && s_off_count == 3U);
    assert(app_runtime_power_usb_restart(true) == ESP_OK);
    s_worker(s_argument);
    assert(ops.status() == APP_MANAGER_POWER_SAVE_FAILED && s_download_count == 1U);
    assert(!s_locked && !s_prepared);

    s_media_sync_result = ESP_OK;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_restart_count == 4U && !s_locked && !s_prepared);

    /* Blank media has no backend cache to flush. */
    s_physically_mounted = false;
    s_media_sync_result = ESP_FAIL;
    const unsigned sync_before = s_media_sync_count;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_media_sync_count == sync_before && s_restart_count == 5U);
    assert(!s_locked && !s_prepared);

    s_physically_mounted = true;
    s_media_sync_result = ESP_OK;
    s_media_sync_advance_us = 20000000;
    const unsigned restart_before = s_restart_count;
    const int64_t overrun_start = s_now;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_now - overrun_start >= 20000000);
    assert(s_restart_count == restart_before && ops.status() == APP_MANAGER_POWER_BUSY);
    assert(!s_locked && !s_prepared);
    s_media_sync_advance_us = 0;
    assert(ops.request(APP_MANAGER_POWER_RESTART, 10000U) == ESP_OK);
    s_worker(s_argument);
    assert(s_restart_count == restart_before + 1U && !s_locked && !s_prepared);

    app_runtime_power_close();
    assert(app_runtime_power_usb_restart(true) == ESP_ERR_INVALID_STATE);
    assert(ops.request(APP_MANAGER_POWER_OFF, 10000U) == ESP_ERR_INVALID_STATE);
    return 0;
}
