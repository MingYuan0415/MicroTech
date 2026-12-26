#define DBG_TAG "app_network"
#include "mt_log.h"

#include "app_network.h"
#include "connectivity_manager.h"
#include "device_link_network.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "music_service.h"
#include "network_service.h"
#include "time_service.h"
#include "weather_service.h"

#include <stdatomic.h>
#include <string.h>

#if CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM && CONFIG_SPIRAM_XIP_FROM_PSRAM
    #include "freertos/idf_additions.h"
    #define NETWORK_EXTERNAL_STACK 1
#else
    #define NETWORK_EXTERNAL_STACK 0
#endif

#if NETWORK_EXTERNAL_STACK || CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    #include "esp_heap_caps.h"
#endif

#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    #include "network_http.h"
#endif

typedef struct app_network_diagnostic
{
    uint8_t id;
    uint32_t param;
} app_network_diagnostic_t;

/* State and time coalesce independently of the bounded diagnostic FIFO. */
typedef struct app_network_pending
{
    uint64_t wifi_generation;
    uint32_t ipv4;
    bool available;
    bool metered;
    bool file_active;
    uint64_t utc_ms;
    int64_t received_us;
    app_network_diagnostic_t diagnostics[4];
    size_t count;
} app_network_pending_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static app_network_pending_t s_pending;
static SemaphoreHandle_t s_wake;
static SemaphoreHandle_t s_done;
static atomic_bool s_stopping;
static bool s_running;
static bool s_music;
static bool s_needs_time;

static void _network_wake(void)
{
    if (s_wake)
    {
        (void)xSemaphoreGive(s_wake);
    }
}

void app_network_wifi(uint64_t generation, uint32_t ipv4)
{
    portENTER_CRITICAL(&s_lock);
    if (generation >= s_pending.wifi_generation)
    {
        s_pending.wifi_generation = generation;
        s_pending.ipv4 = ipv4;
    }
    portEXIT_CRITICAL(&s_lock);
    _network_wake();
}

void app_network_clock_changed(void)
{
    _network_wake();
}

void app_network_file_activity(bool active)
{
    portENTER_CRITICAL(&s_lock);
    s_pending.file_active = active;
    portEXIT_CRITICAL(&s_lock);
    _network_wake();
}

static void _network_phone(bool available, bool metered)
{
    portENTER_CRITICAL(&s_lock);
    s_pending.available = available;
    s_pending.metered = metered;
    if (!available)
    {
        s_pending.utc_ms = 0U;
    }
    portEXIT_CRITICAL(&s_lock);
    _network_wake();
}

static void _network_time(uint64_t utc_ms)
{
    if (utc_ms > UINT64_MAX - 60000U)
    {
        return;
    }
    const int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    if (s_pending.available)
    {
        s_pending.utc_ms = utc_ms;
        s_pending.received_us = now;
    }
    portEXIT_CRITICAL(&s_lock);
    _network_wake();
}

static void _network_apply_phone_time(void)
{
    /* A sample sent while Wi-Fi is preferred can cover a prompt fallback.
     * Revocation clears it, and every accepted sample is used at most once. */
    portENTER_CRITICAL(&s_lock);
    const uint64_t utc_ms = s_pending.utc_ms;
    const int64_t received_us = s_pending.received_us;
    s_pending.utc_ms = 0U;
    portEXIT_CRITICAL(&s_lock);
    const int64_t elapsed = esp_timer_get_time() - received_us;
    if (utc_ms && elapsed >= 0 && elapsed < INT64_C(60000000))
    {
        (void)time_service_set_phone_utc(utc_ms + (uint64_t)(elapsed / 1000));
    }
}

#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
static void _network_diagnostic(uint8_t id, uint32_t param)
{
    portENTER_CRITICAL(&s_lock);
    if (s_pending.count < sizeof(s_pending.diagnostics) / sizeof(s_pending.diagnostics[0]))
    {
        s_pending.diagnostics[s_pending.count++] = (app_network_diagnostic_t)
        {
            id, param
        };
    }
    portEXIT_CRITICAL(&s_lock);
    _network_wake();
}

static void _network_probe(app_network_diagnostic_t probe, network_status_t status)
{
    const unsigned id = probe.id;
    bool ok = false;
    if (id > 0U && id < 20U)
    {
        const bool clock_ready = id == 1U || id == 6U ||
                                 time_service_get_quality() != TIME_SERVICE_QUALITY_INVALID;
        if (clock_ready && network_http_diagnostic(probe.id, probe.param))
        {
            return;
        }
    }
    else if (id == 20U)
    {
        ok = weather_service_request_refresh() == ESP_OK;
    }
    else if (id == 21U)
    {
        weather_service_status_snapshot_t weather = {0};
        music_service_status_t music = {0};
        const esp_err_t weather_result = weather_service_get_status(&weather);
        const esp_err_t music_result = music_service_get_status(&music);
        LOG_I("DLN_PROBE id=21 route=%u generation=%lu wifi=%u phone=%u metered=%u "
              "time=%u weather=%u failure=%u available=%lu retry=%lu music=%u playing=%u "
              "internal=%u psram=%u rtc=%d largest=%u stack=%u",
              (unsigned)status.route, (unsigned long)status.generation,
              (unsigned)status.wifi_available, (unsigned)status.phone_available, (unsigned)status.metered,
              (unsigned)time_service_get_quality(), (unsigned)weather.state,
              (unsigned)weather.failure, (unsigned long)weather.available_mask,
              (unsigned long)weather.retry_after_seconds, (unsigned)music.state,
              (unsigned)music_service_is_playing(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
              time_service_get_last_rtc_error(),
              (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
              (unsigned)uxTaskGetStackHighWaterMark(NULL));
        ok = weather_result == ESP_OK && (!s_music || music_result == ESP_OK);
    }
    else if (id == 22U)
    {
        ok = connectivity_manager_resume(3000U) == ESP_OK;
    }
    else if (id == 23U && s_music && status.route == NETWORK_ROUTE_PHONE)
    {
        if (music_service_diagnostic(probe.param) == ESP_OK)
        {
            return;
        }
    }
    else if (id == 24U && status.phone_available && status.route == NETWORK_ROUTE_WIFI)
    {
        /* Inject two failed direct transports without changing saved Wi-Fi or the access point. */
        int64_t now_ms = esp_timer_get_time() / 1000;
        network_service_report(status, NETWORK_RESULT_FAILURE, now_ms);
        network_service_report(status, NETWORK_RESULT_FAILURE, now_ms);
        ok = network_service_get_status().route == NETWORK_ROUTE_PHONE;
    }
    LOG_I("DLN_PROBE id=%u done=1 ok=%u", id, (unsigned)ok);
}
#endif

static void _network_worker(void *context)
{
    (void)context;
    network_status_t previous = {0};
    bool weather_ready = false;
    bool initial = true;
    for (;;)
    {
        xSemaphoreTake(s_wake, portMAX_DELAY);
        if (atomic_load(&s_stopping))
        {
            break;
        }
        portENTER_CRITICAL(&s_lock);
        const app_network_pending_t pending = s_pending;
        s_pending.count = 0U;
        portEXIT_CRITICAL(&s_lock);

        network_service_set_wifi(pending.ipv4);
        network_service_set_phone(pending.available, pending.metered);
        const network_status_t status = network_service_get_status();
        const bool wifi = status.route == NETWORK_ROUTE_WIFI;
        if (initial || previous.route != status.route)
        {
            dln_set_route((uint8_t)status.route);
            (void)time_service_set_network_ready(wifi);
        }
        if (status.route == NETWORK_ROUTE_PHONE && pending.utc_ms)
        {
            _network_apply_phone_time();
        }
        const bool online = status.route != NETWORK_ROUTE_OFFLINE;
        const bool ready = online && (wifi || !pending.file_active) &&
                           (!s_needs_time || time_service_get_quality() != TIME_SERVICE_QUALITY_INVALID);
        if (initial || previous.generation != status.generation || ready != weather_ready)
        {
            (void)weather_service_set_network_ready(ready, status.generation);
            weather_ready = ready;
        }
        if (s_music && (initial || online != (previous.route != NETWORK_ROUTE_OFFLINE)))
        {
            (void)music_service_set_network_ready(online);
        }
        previous = status;
        initial = false;
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
        for (size_t index = 0; index < pending.count; ++index)
        {
            _network_probe(pending.diagnostics[index], status);
        }
#endif
    }
    xSemaphoreGive(s_done);
#if NETWORK_EXTERNAL_STACK
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

esp_err_t app_network_start(void)
{
    s_wake = xSemaphoreCreateBinary();
    s_done = xSemaphoreCreateBinary();
    esp_err_t result = ESP_ERR_NO_MEM;
    if (s_wake && s_done)
    {
        network_service_set_listener(_network_wake);
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
        result = dln_start(_network_phone, _network_time, _network_diagnostic);
#else
        result = dln_start(_network_phone, _network_time, NULL);
#endif
    }
    if (result != ESP_OK)
    {
        network_service_reset();
        if (s_wake)
        {
            vSemaphoreDelete(s_wake);
            s_wake = NULL;
        }
        if (s_done)
        {
            vSemaphoreDelete(s_done);
            s_done = NULL;
        }
    }
    return result;
}

esp_err_t app_network_activate(bool music, bool needs_time)
{
    s_music = music;
    s_needs_time = needs_time;
    atomic_store(&s_stopping, false);
#if NETWORK_EXTERNAL_STACK
    s_running = xTaskCreatePinnedToCoreWithCaps(_network_worker, "app_network", 5120U, NULL,
        4U, NULL, CONFIG_MAIN_PROJECT_TASK_CORE_ID,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS;
#else
    s_running = xTaskCreatePinnedToCore(_network_worker, "app_network", 5120U, NULL,
                                        4U, NULL, CONFIG_MAIN_PROJECT_TASK_CORE_ID) == pdPASS;
#endif
    if (!s_running)
    {
        return ESP_ERR_NO_MEM;
    }
    _network_wake();
    return ESP_OK;
}

void app_network_quiesce(void)
{
    if (s_running)
    {
        atomic_store(&s_stopping, true);
        _network_wake();
        xSemaphoreTake(s_done, portMAX_DELAY);
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
        network_http_diagnostic_stop();
#endif
        s_running = false;
    }
}

void app_network_stop(void)
{
    dln_stop();
    network_service_reset();
    vSemaphoreDelete(s_done);
    vSemaphoreDelete(s_wake);
    s_done = NULL;
    s_wake = NULL;
    memset(&s_pending, 0, sizeof(s_pending));
}
