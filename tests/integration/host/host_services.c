#include "apps_integration_runtime.h"

#include "app_manager.h"
#include "app_manager_power_menu.h"
#include "app_manager_display.h"
#include "app_manager_keymap.h"
#include "audio_service.h"
#include "event_bus.h"
#include "esp_app_desc.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "host_connectivity_manager.h"
#include "host_device_link_service.h"
#include "host_factory_reset_service.h"
#include "host_power.h"
#include "imu_service.h"
#include "nv_storage.h"
#include "nvs.h"
#include "photo_service.h"
#include "power_service.h"
#include "sd_storage_service.h"
#include "time_service.h"
#include "weather_service.h"

#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

EVENT_BUS_DEFINE_ID(POWER_SERVICE_MSG);
EVENT_BUS_DEFINE_ID(IMU_SERVICE_MSG);
EVENT_BUS_DEFINE_ID(TIME_SERVICE_MSG);
EVENT_BUS_DEFINE_ID(WEATHER_SERVICE_MSG);

static uint8_t s_brightness = 192;
static uint8_t s_panel_brightness = 192;
static unsigned s_brightness_commits;
static uint32_t s_brightness_revision;
static atomic_uint s_volume_revision;
static bool s_brightness_pending;
static int32_t s_screen_timeout_ms = 30000;
static int32_t s_standby_timeout_ms = 5000;
static bool s_standby_supported = true;
static atomic_uint s_display_hold_ms;
static atomic_bool s_power_available;
static atomic_bool s_magnetometer_active;
static atomic_bool s_battery_active;
static atomic_uint s_magnetometer_age_ms;
static power_service_snapshot_t s_power_snapshot;
static bool s_power_snapshot_valid;
static bool s_screen_resumed;
static app_manager_key_action_t
s_key_bindings[APP_MANAGER_KEY_COUNT][APP_MANAGER_KEY_GESTURE_COUNT];
static unsigned s_screen_resume_failures;
static atomic_bool s_time_available;
static atomic_int_fast64_t s_local_epoch;
static atomic_bool s_imu_available;
static atomic_bool s_audio_available;

typedef struct host_blob_slot
{
    const char *key;
    uint8_t *data;
    size_t capacity;
    size_t size;
    esp_err_t missing_error;
    esp_err_t small_error;
} host_blob_slot_t;

static uint8_t s_level_calibration_blob[64];
static uint8_t s_home_style_blob[512];
static uint8_t s_compass_cal_blob[64];

static host_blob_slot_t s_blobs[] =
{
    {
        .key = "level_cal", .data = s_level_calibration_blob,
        .capacity = sizeof(s_level_calibration_blob),
        .missing_error = ESP_ERR_NOT_FOUND, .small_error = ESP_ERR_INVALID_SIZE,
    },
    {
        .key = "home_style", .data = s_home_style_blob,
        .capacity = sizeof(s_home_style_blob),
        .missing_error = ESP_ERR_NVS_NOT_FOUND, .small_error = ESP_ERR_NVS_INVALID_LENGTH,
    },
    {
        .key = "compass_cal", .data = s_compass_cal_blob,
        .capacity = sizeof(s_compass_cal_blob),
        .missing_error = ESP_ERR_NVS_NOT_FOUND, .small_error = ESP_ERR_NVS_INVALID_LENGTH,
    },
};

static atomic_bool s_storage_available;
static atomic_uint s_random_nonce = 0x13579BDFU;
static atomic_uint s_imu_sequence = 1U;
static atomic_int s_time_quality = TIME_SERVICE_QUALITY_RTC;
static atomic_bool s_time_sync_owned;
static atomic_bool s_time_alarm_enabled;
static atomic_bool s_time_sync_blocked;
static atomic_bool s_time_sync_entered;
static pthread_mutex_t s_audio_mutex = PTHREAD_MUTEX_INITIALIZER;
static audio_service_state_t s_audio_state = AUDIO_SERVICE_STATE_READY;
static audio_service_lease_t s_audio_lease;
static audio_service_session_kind_t s_audio_kind;
static uint32_t s_audio_lease_generation;
static bool s_audio_fail_next_release;
static atomic_uint s_audio_volume = 60U;
static atomic_bool s_audio_muted;
/* Persisted-volume record, separate from the live audio level. */
static atomic_uint s_nv_volume;
static bool s_has_motion;
static bool s_raise;
static bool s_flip;
static atomic_bool s_has_haptics;
static atomic_bool s_haptics_enabled;
static atomic_uchar s_strength;
static atomic_uint s_feedback_count;
static atomic_bool s_nv_volume_present;
static atomic_uint s_nv_battery_v1;
static atomic_bool s_nv_battery_v1_present;
static atomic_uint s_nv_volume_set_count;
static atomic_bool s_audio_pa_enabled;
static atomic_uint s_audio_read_count;
static atomic_uint s_audio_set_volume_count;
static atomic_int s_audio_read_peak;
static atomic_bool s_audio_fail_next_volume;
static atomic_bool s_audio_fail_after_volume;
static atomic_bool s_audio_fail_next_mute;
static atomic_uint s_weather_snapshot_index;
static atomic_uint s_weather_snapshot_acquires;
static atomic_bool s_weather_previous;
static atomic_uint s_weather_snapshot_leases;
static atomic_uint s_weather_refresh_count;
static atomic_int s_weather_refresh_result;
static atomic_int s_weather_state;
static atomic_uint s_weather_retry_after_seconds;
static weather_service_snapshot_t s_weather_snapshots[2];
static const esp_app_desc_t s_app_description =
{
    .version = "test-version",
    .project_name = "microtech-test",
    .time = "12:00:00",
    .date = "Jul 19 2026",
    .idf_ver = "v6.0-test",
};

static void _host_key_bindings_reset(void)
{
    memset(s_key_bindings, 0, sizeof(s_key_bindings));
    s_key_bindings[APP_MANAGER_KEY_HOME][APP_MANAGER_KEY_GESTURE_SINGLE] =
        APP_MANAGER_KEY_ACTION_HOME_DEFAULT;
    s_key_bindings[APP_MANAGER_KEY_HOME][APP_MANAGER_KEY_GESTURE_DOUBLE] =
        APP_MANAGER_KEY_ACTION_TASK_SWITCHER;
    s_key_bindings[APP_MANAGER_KEY_POWER][APP_MANAGER_KEY_GESTURE_SINGLE] =
        APP_MANAGER_KEY_ACTION_SCREEN_TOGGLE;
    s_key_bindings[APP_MANAGER_KEY_POWER][APP_MANAGER_KEY_GESTURE_LONG] =
        APP_MANAGER_KEY_ACTION_POWER_MENU;
}

void host_runtime_reset(void)
{
    s_brightness = 192;
    s_panel_brightness = 192;
    s_brightness_commits = 0U;
    s_brightness_revision = 0U;
    s_brightness_pending = false;
    _host_key_bindings_reset();
    host_haptics_set_supported(false);
    host_motion_set_supported(false);
    s_screen_timeout_ms = 30000;
    s_standby_timeout_ms = 5000;
    s_standby_supported = true;
    atomic_store(&s_power_available, true);
    atomic_store(&s_magnetometer_active, false);
    atomic_store(&s_battery_active, false);
    atomic_store(&s_magnetometer_age_ms, 0U);
    s_power_snapshot_valid = false;
    s_screen_resumed = false;
    s_screen_resume_failures = 0U;
    atomic_store(&s_time_available, true);
    atomic_store(&s_local_epoch, 0);
    atomic_store(&s_imu_available, true);
    pthread_mutex_lock(&s_audio_mutex);
    assert(s_audio_lease.token == 0U);
    atomic_store(&s_audio_available, true);
    s_audio_state = AUDIO_SERVICE_STATE_READY;
    s_audio_kind = AUDIO_SERVICE_SESSION_RECORD;
    s_audio_fail_next_release = false;
    pthread_mutex_unlock(&s_audio_mutex);
    atomic_store(&s_storage_available, true);
    atomic_store(&s_random_nonce, 0x13579BDFU);
    atomic_store(&s_imu_sequence, 1U);
    atomic_store(&s_time_quality, TIME_SERVICE_QUALITY_RTC);
    atomic_store(&s_time_sync_owned, false);
    atomic_store(&s_time_alarm_enabled, false);
    atomic_store(&s_time_sync_blocked, false);
    atomic_store(&s_time_sync_entered, false);
    atomic_store(&s_audio_volume, 60U);
    atomic_store(&s_audio_muted, false);
    atomic_store(&s_audio_pa_enabled, false);
    atomic_store(&s_audio_read_count, 0U);
    atomic_store(&s_audio_set_volume_count, 0U);
    atomic_store(&s_audio_read_peak, 512);
    atomic_store(&s_audio_fail_next_volume, false);
    atomic_store(&s_audio_fail_after_volume, false);
    atomic_store(&s_audio_fail_next_mute, false);
    atomic_store(&s_volume_revision, 0U);
    atomic_store(&s_nv_volume, 0U);
    atomic_store(&s_nv_volume_present, false);
    atomic_store(&s_nv_volume_set_count, 0U);
    atomic_store(&s_nv_battery_v1, 0U);
    atomic_store(&s_nv_battery_v1_present, false);
    atomic_store(&s_weather_snapshot_index, 0U);
    atomic_store(&s_weather_snapshot_acquires, 0U);
    atomic_store(&s_weather_previous, false);
    atomic_store(&s_weather_snapshot_leases, 0U);
    atomic_store(&s_weather_refresh_count, 0U);
    atomic_store(&s_weather_refresh_result, ESP_OK);
    atomic_store(&s_weather_state, WEATHER_SERVICE_STATE_READY);
    atomic_store(&s_weather_retry_after_seconds, 0U);
    memset(s_weather_snapshots, 0, sizeof(s_weather_snapshots));
    for (size_t index = 0U; index < 2U; ++index)
    {
        weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
        snapshot->generation = index + 1U;
        snapshot->available_mask = WEATHER_SERVICE_DATA_LOCATION |
                                   WEATHER_SERVICE_DATA_CURRENT |
                                   WEATHER_SERVICE_DATA_ALERTS |
                                   WEATHER_SERVICE_DATA_HOURLY |
                                   WEATHER_SERVICE_DATA_DAILY;
        memcpy(snapshot->location.city, "Shenzhen", sizeof("Shenzhen"));
        memcpy(snapshot->location.region, "Guangdong", sizeof("Guangdong"));
        memcpy(snapshot->location.country, "CN", sizeof("CN"));
        memcpy(snapshot->location.timezone, "Asia/Shanghai",
               sizeof("Asia/Shanghai"));
        memcpy(snapshot->location.provider, "maxmind", sizeof("maxmind"));
        snapshot->location.available = true;
        snapshot->current.meta.available = true;
        snapshot->current.temperature_tenths_c = 312;
        snapshot->current.feels_like_tenths_c = 356;
        snapshot->current.observed_at.epoch_seconds = 1785888000;
        snapshot->current.observed_at.offset_minutes = 480;
        snapshot->current.meta.updated_at = snapshot->current.observed_at;
        snapshot->current.meta.fetched_at = snapshot->current.observed_at;
        snapshot->current.condition_code = 101U;
        memcpy(snapshot->current.condition_text, "多云", sizeof("多云"));
        snapshot->current.humidity_percent = 72U;
        snapshot->current.precipitation_tenths_mm = 18U;
        snapshot->current.wind_speed_tenths_kmh = 123U;
        memcpy(snapshot->current.wind_direction, "东南风", sizeof("东南风"));
        memcpy(snapshot->current.wind_scale, "3 级", sizeof("3 级"));
        snapshot->current.pressure_hpa = 1004U;
        snapshot->current.visibility_tenths_km = 185U;
        snapshot->hourly.meta.available = true;
        snapshot->hourly.count = 12U;
        snapshot->hourly.meta.updated_at = snapshot->current.observed_at;
        snapshot->hourly.meta.fetched_at = snapshot->current.observed_at;
        for (uint8_t hour = 0U; hour < snapshot->hourly.count; ++hour)
        {
            weather_service_hour_t *item = &snapshot->hourly.items[hour];
            item->forecast_at.epoch_seconds = 1785891600 +
                                              (int64_t)hour * 3600;
            item->forecast_at.offset_minutes = 480;
            item->temperature_tenths_c = (int16_t)(320 - (int16_t)hour * 3);
            item->condition_code = hour % 3U == 0U ? 100U : 101U;
            memcpy(item->condition_text, hour % 3U == 0U ? "晴" : "多云",
                   hour % 3U == 0U ? sizeof("晴") : sizeof("多云"));
            item->humidity_percent = (uint8_t)(65U + hour);
            item->precipitation_chance_percent = (uint8_t)(hour * 3U);
            item->precipitation_tenths_mm = (uint16_t)(hour * 2U);
            item->wind_speed_tenths_kmh = (uint16_t)(100U + hour * 4U);
            memcpy(item->wind_direction, "东南风", sizeof("东南风"));
        }
        snapshot->daily.meta.available = true;
        snapshot->daily.count = 7U;
        snapshot->daily.meta.updated_at = snapshot->current.observed_at;
        snapshot->daily.meta.fetched_at = snapshot->current.observed_at;
        static const char *const dates[] =
        {
            "2026-08-05", "2026-08-06", "2026-08-07", "2026-08-08",
            "2026-08-09", "2026-08-10", "2026-08-11",
        };
        for (uint8_t day = 0U; day < snapshot->daily.count; ++day)
        {
            weather_service_day_t *item = &snapshot->daily.items[day];
            memcpy(item->date, dates[day], sizeof(item->date));
            item->maximum_temperature_tenths_c =
                (int16_t)(340 - (int16_t)day * 4);
            item->minimum_temperature_tenths_c =
                (int16_t)(270 - (int16_t)day * 2);
            item->day_condition_code = day % 2U == 0U ? 100U : 305U;
            item->night_condition_code = day % 2U == 0U ? 150U : 305U;
            memcpy(item->day_condition_text,
                   day % 2U == 0U ? "晴" : "小雨",
                   day % 2U == 0U ? sizeof("晴") : sizeof("小雨"));
            memcpy(item->night_condition_text,
                   day % 2U == 0U ? "晴" : "小雨",
                   day % 2U == 0U ? sizeof("晴") : sizeof("小雨"));
            item->humidity_percent = (uint8_t)(65U + day);
            item->precipitation_tenths_mm = (uint16_t)(day * 12U);
            item->visibility_tenths_km = 180U;
            item->uv_index = (uint8_t)(7U - day);
        }
        snapshot->alerts.meta.available = true;
    }
    s_weather_snapshots[0].alerts.count = 2U;
    s_weather_snapshots[0].alerts.items[0].key = UINT64_C(0x1234);
    memcpy(s_weather_snapshots[0].alerts.items[0].title, "暴雨红色预警",
           sizeof("暴雨红色预警"));
    memcpy(s_weather_snapshots[0].alerts.items[0].type_name, "暴雨",
           sizeof("暴雨"));
    memcpy(s_weather_snapshots[0].alerts.items[0].severity, "severe",
           sizeof("severe"));
    memcpy(s_weather_snapshots[0].alerts.items[0].status, "active",
           sizeof("active"));
    memcpy(s_weather_snapshots[0].alerts.items[0].description,
           "预计未来三小时有强降雨。", sizeof("预计未来三小时有强降雨。"));
    memcpy(s_weather_snapshots[0].alerts.items[0].instruction,
           "请减少外出。", sizeof("请减少外出。"));
    s_weather_snapshots[0].alerts.items[0].starts_at.epoch_seconds =
        1785888000;
    s_weather_snapshots[0].alerts.items[0].starts_at.offset_minutes = 480;
    s_weather_snapshots[0].alerts.items[0].ends_at.epoch_seconds = 1785909600;
    s_weather_snapshots[0].alerts.items[0].ends_at.offset_minutes = 480;
    s_weather_snapshots[0].alerts.items[1].key = UINT64_C(0x5678);
    memcpy(s_weather_snapshots[0].alerts.items[1].title, "高温橙色预警",
           sizeof("高温橙色预警"));
    memcpy(s_weather_snapshots[0].alerts.items[1].type_name, "高温",
           sizeof("高温"));
    memcpy(s_weather_snapshots[0].alerts.items[1].severity, "中等",
           sizeof("中等"));
    memcpy(s_weather_snapshots[0].alerts.items[1].status, "预警中",
           sizeof("预警中"));
    memcpy(s_weather_snapshots[0].alerts.items[1].description,
           "预计午后最高气温超过三十七度。",
           sizeof("预计午后最高气温超过三十七度。"));
    memcpy(s_weather_snapshots[0].alerts.items[1].instruction,
           "请减少户外活动。", sizeof("请减少户外活动。"));
    s_weather_snapshots[0].alerts.items[1].starts_at.epoch_seconds =
        1785891600;
    s_weather_snapshots[0].alerts.items[1].starts_at.offset_minutes = 480;
    s_weather_snapshots[0].alerts.items[1].ends_at.epoch_seconds = 1785931200;
    s_weather_snapshots[0].alerts.items[1].ends_at.offset_minutes = 480;
    host_music_reset();
    host_recorder_reset();
    host_lv_reset();
    host_connectivity_manager_reset();
    host_device_link_service_reset();
    host_factory_reset_service_reset();
}

unsigned host_weather_refresh_count(void)
{
    return atomic_load(&s_weather_refresh_count);
}

unsigned host_weather_snapshot_lease_count(void)
{
    return atomic_load(&s_weather_snapshot_leases);
}

unsigned host_weather_snapshot_acquire_count(void)
{
    return atomic_load(&s_weather_snapshot_acquires);
}

void host_weather_set_refresh_result(esp_err_t result)
{
    atomic_store(&s_weather_refresh_result, result);
}

esp_err_t host_weather_publish(bool with_alert)
{
    unsigned index = with_alert ? 0U : 1U;
    atomic_store_explicit(&s_weather_snapshot_index, index,
                          memory_order_release);
    const weather_service_event_t event =
    {
        .generation = s_weather_snapshots[index].generation,
        .changed_mask = WEATHER_SERVICE_DATA_ALERTS,
        .state = (weather_service_state_t)atomic_load(&s_weather_state),
        .failure = WEATHER_SERVICE_FAILURE_NONE,
    };
    return event_bus_publish(WEATHER_SERVICE_MSG,
                             WEATHER_SERVICE_MSG_SUB_TYPE_SNAPSHOT,
                             &event, sizeof(event),
                             EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

void host_weather_set_available_mask(uint32_t available_mask)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
    snapshot->available_mask = available_mask;
    snapshot->location.available =
        (available_mask & WEATHER_SERVICE_DATA_LOCATION) != 0U;
    snapshot->current.meta.available =
        (available_mask & WEATHER_SERVICE_DATA_CURRENT) != 0U;
    snapshot->alerts.meta.available =
        (available_mask & WEATHER_SERVICE_DATA_ALERTS) != 0U;
    snapshot->hourly.meta.available =
        (available_mask & WEATHER_SERVICE_DATA_HOURLY) != 0U;
    snapshot->daily.meta.available =
        (available_mask & WEATHER_SERVICE_DATA_DAILY) != 0U;
}

void host_weather_set_current_freshness(bool stale, bool expired)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].current.meta.stale = stale;
    s_weather_snapshots[index].current.meta.expired = expired;
}

void host_weather_set_alert_freshness(bool stale, bool expired)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].alerts.meta.stale = stale;
    s_weather_snapshots[index].alerts.meta.expired = expired;
}

void host_weather_set_alert_type_name(const char *type_name)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
    if (snapshot->alerts.count == 0U)
    {
        return;
    }
    (void)snprintf(snapshot->alerts.items[0].type_name,
                   sizeof(snapshot->alerts.items[0].type_name), "%s",
                   type_name == NULL ? "" : type_name);
}

void host_weather_set_alert_truncated(bool truncated)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].alerts.truncated = truncated;
}

void host_weather_set_hour_count(uint8_t count)
{
    unsigned index = atomic_load(&s_weather_snapshot_index);
    assert(count <= WEATHER_SERVICE_MAX_HOURS);
    s_weather_snapshots[index].hourly.count = count;
}

void host_weather_set_hourly_freshness(bool stale, bool expired)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].hourly.meta.stale = stale;
    s_weather_snapshots[index].hourly.meta.expired = expired;
}

void host_weather_set_daily_freshness(bool stale, bool expired)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].daily.meta.stale = stale;
    s_weather_snapshots[index].daily.meta.expired = expired;
}

void host_weather_set_region(const char *region)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index, memory_order_acquire);
    weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
    (void)snprintf(snapshot->location.region, sizeof(snapshot->location.region),
                   "%s", region == NULL ? "" : region);
}

void host_weather_set_previous_location(bool previous)
{
    atomic_store(&s_weather_previous, previous);
}

void host_weather_set_city(const char *city)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
    (void)snprintf(snapshot->location.city, sizeof(snapshot->location.city),
                   "%s", city == NULL ? "" : city);
}

void host_weather_set_district(const char *district)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
    (void)snprintf(snapshot->location.district,
                   sizeof(snapshot->location.district), "%s",
                   district == NULL ? "" : district);
}

void host_weather_set_layout_extremes(bool enabled)
{
    for (size_t index = 0U; index < 2U; ++index)
    {
        weather_service_snapshot_t *snapshot = &s_weather_snapshots[index];
        snapshot->current.feels_like_tenths_c = enabled ? -1000 : 356;
        snapshot->current.precipitation_tenths_mm = enabled ? UINT16_MAX : 18U;
        snapshot->current.wind_speed_tenths_kmh = enabled ? 10000U : 123U;
        snapshot->current.visibility_tenths_km = enabled ? 10000U : 185U;
        (void)snprintf(snapshot->current.condition_text,
                       sizeof(snapshot->current.condition_text), "%s",
                       enabled ? "雷阵雨伴有冰雹和大风" : "多云");
        (void)snprintf(snapshot->current.wind_scale,
                       sizeof(snapshot->current.wind_scale), "%s",
                       enabled ? "12 级" : "3 级");

        snapshot->hourly.items[11].temperature_tenths_c = enabled ? -1000 : 287;
        snapshot->hourly.items[11].precipitation_chance_percent =
            enabled ? 100U : 33U;
        snapshot->hourly.items[11].humidity_percent = enabled ? 100U : 76U;
        snapshot->hourly.items[11].wind_speed_tenths_kmh =
            enabled ? 10000U : 144U;
        weather_service_day_t *today = &snapshot->daily.items[0];
        today->maximum_temperature_tenths_c = enabled ? 1000 : 340;
        today->minimum_temperature_tenths_c = enabled ? -1000 : 270;

        weather_service_day_t *long_day = &snapshot->daily.items[1];
        (void)snprintf(long_day->day_condition_text,
                       sizeof(long_day->day_condition_text), "%s",
                       enabled ? "雷阵雨伴有冰雹" : "小雨");
        (void)snprintf(long_day->night_condition_text,
                       sizeof(long_day->night_condition_text), "%s",
                       enabled ? "雷阵雨伴有冰雹" : "小雨");
        long_day->precipitation_tenths_mm = enabled ? UINT16_MAX : 12U;
        long_day->uv_index = enabled ? 100U : 6U;
    }
}

void host_weather_set_location_reused(bool reused)
{
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    s_weather_snapshots[index].location.reused = reused;
}

void host_weather_set_service_state(int state,
                                    uint32_t retry_after_seconds)
{
    atomic_store(&s_weather_state, state);
    atomic_store(&s_weather_retry_after_seconds, retry_after_seconds);
}

esp_err_t weather_service_get_status(
    weather_service_status_snapshot_t *status)
{
    if (status == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    *status = (weather_service_status_snapshot_t)
    {
        .generation = s_weather_snapshots[index].generation,
        .state = (weather_service_state_t)atomic_load(&s_weather_state),
        .failure = WEATHER_SERVICE_FAILURE_NONE,
        .available_mask = s_weather_snapshots[index].available_mask,
        .initialized = true,
        .configured = true,
        .network_ready = true,
        .retry_after_seconds = atomic_load(&s_weather_retry_after_seconds),
    };
    return ESP_OK;
}

esp_err_t weather_service_snapshot_acquire(
    const weather_service_snapshot_t **snapshot)
{
    if (snapshot == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    unsigned index = atomic_load_explicit(&s_weather_snapshot_index,
                                          memory_order_acquire);
    weather_service_snapshot_t *copy = malloc(sizeof(*copy));
    assert(copy != NULL);
    *copy = s_weather_snapshots[index];
    *snapshot = copy;
    atomic_fetch_add_explicit(&s_weather_snapshot_acquires, 1U,
                              memory_order_relaxed);
    atomic_fetch_add_explicit(&s_weather_snapshot_leases, 1U,
                              memory_order_relaxed);
    return ESP_OK;
}

esp_err_t weather_service_display_acquire(const weather_service_snapshot_t **snapshot,
        bool *previous_location)
{
    if (previous_location != NULL)
    {
        *previous_location = atomic_load(&s_weather_previous);
    }
    return weather_service_snapshot_acquire(snapshot);
}

void weather_service_snapshot_release(
    const weather_service_snapshot_t *snapshot)
{
    free((void *)snapshot);
    unsigned previous = atomic_fetch_sub_explicit(
                            &s_weather_snapshot_leases, 1U,
                            memory_order_relaxed);
    assert(previous > 0U);
}

esp_err_t weather_service_request_refresh(void)
{
    atomic_fetch_add(&s_weather_refresh_count, 1U);
    return atomic_load(&s_weather_refresh_result);
}

esp_err_t app_manager_get_image(uint32_t semantic_id,
                                const lv_image_dsc_t **image)
{
    if (semantic_id == 0U || image == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *image = NULL;
    return ESP_ERR_NOT_FOUND;
}

void host_optional_services_set_available(bool available)
{
    atomic_store(&s_power_available, available);
    atomic_store(&s_time_available, available);
    atomic_store(&s_imu_available, available);
    pthread_mutex_lock(&s_audio_mutex);
    atomic_store(&s_audio_available, available);
    pthread_mutex_unlock(&s_audio_mutex);
    atomic_store(&s_storage_available, available);
    if (!available)
    {
        atomic_store(&s_time_quality, TIME_SERVICE_QUALITY_INVALID);
    }
    else if (atomic_load(&s_time_quality) == TIME_SERVICE_QUALITY_INVALID)
    {
        atomic_store(&s_time_quality, TIME_SERVICE_QUALITY_RTC);
    }
}

uint8_t host_audio_volume(void)
{
    return (uint8_t)atomic_load(&s_audio_volume);
}

unsigned host_audio_read_count(void)
{
    return atomic_load(&s_audio_read_count);
}

unsigned host_audio_set_volume_count(void)
{
    return atomic_load(&s_audio_set_volume_count);
}

void host_audio_set_read_peak(int16_t peak)
{
    atomic_store(&s_audio_read_peak, peak);
}

void host_audio_set_available(bool available)
{
    pthread_mutex_lock(&s_audio_mutex);
    atomic_store(&s_audio_available, available);
    pthread_mutex_unlock(&s_audio_mutex);
}

void host_audio_fail_next_volume(void)
{
    atomic_store(&s_audio_fail_next_volume, true);
}

void host_audio_fail_after_volume(void)
{
    atomic_store(&s_audio_fail_after_volume, true);
}

void host_audio_fail_next_mute(void)
{
    atomic_store(&s_audio_fail_next_mute, true);
}

void host_volume_shortcut(uint8_t volume)
{
    assert(audio_service_set_volume_persisted(volume) == ESP_OK);
    ++s_volume_revision;
}

void host_audio_fail_next_release(void)
{
    pthread_mutex_lock(&s_audio_mutex);
    s_audio_fail_next_release = true;
    pthread_mutex_unlock(&s_audio_mutex);
}

bool host_time_alarm_is_enabled(void)
{
    return atomic_load(&s_time_alarm_enabled);
}

bool host_time_sync_is_owned(void)
{
    return atomic_load(&s_time_sync_owned);
}

void host_time_sync_set_blocked(bool blocked)
{
    if (blocked)
    {
        atomic_store(&s_time_sync_entered, false);
    }
    atomic_store(&s_time_sync_blocked, blocked);
}

bool host_time_sync_request_entered(void)
{
    return atomic_load(&s_time_sync_entered);
}

esp_err_t host_time_publish_alarm(uint32_t sequence)
{
    if (sequence == 0U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const time_service_alarm_event_t event =
    {
        .sequence = sequence,
    };
    return event_bus_publish(TIME_SERVICE_MSG,
                             TIME_SERVICE_MSG_SUB_TYPE_RTC_ALARM,
                             &event, sizeof(event), 0U);
}

void host_power_set_snapshot(const power_service_snapshot_t *snapshot)
{
    if (snapshot == NULL)
    {
        s_power_snapshot_valid = false;
        return;
    }
    s_power_snapshot = *snapshot;
    s_power_snapshot_valid = true;
}

esp_err_t power_service_magnetometer_enable(bool active)
{
    if (active && !atomic_load(&s_power_available))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    atomic_store(&s_magnetometer_active, active);
    return ESP_OK;
}

bool host_magnetometer_active(void)
{
    return atomic_load(&s_magnetometer_active);
}

void host_magnetometer_set_age_ms(uint32_t age_ms)
{
    atomic_store(&s_magnetometer_age_ms, age_ms);
}

void power_service_battery_enable(bool active)
{
    atomic_store(&s_battery_active, active);
}

bool host_power_battery_active(void)
{
    return atomic_load(&s_battery_active);
}

esp_err_t power_service_get_gauge(power_gauge_snapshot_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *out = (power_gauge_snapshot_t)
    {
        0
    };
    out->supported = false;
    return ESP_OK;
}

esp_err_t power_service_get_diagnostics(power_service_diagnostics_t *snapshot)
{
    if (snapshot == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_magnetometer_active) ||
            !atomic_load(&s_power_available))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    const int64_t age_us =
        (int64_t)atomic_load(&s_magnetometer_age_ms) * 1000LL;
    *snapshot = (power_service_diagnostics_t)
    {
        .field_ut = {{0.0F, 30.0F, -40.0F}, {0.0F, 30.0F, -40.0F}},
        .valid = {true, true},
        .has_status_led = false,
        .sampled_at_us = esp_timer_get_time() - 10000LL - age_us,
    };
    return ESP_OK;
}

esp_err_t power_service_diagnostics_enable(bool active)
{
    (void)active;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t power_service_test_output(bool led)
{
    (void)led;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t power_service_get_stats(power_service_stats_t *stats)
{
    *stats = (power_service_stats_t)
    {
        0
    };
    return ESP_OK;
}

esp_err_t power_service_get_snapshot(power_service_snapshot_t *snapshot)
{
    if (snapshot == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_power_available))
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_power_snapshot_valid)
    {
        *snapshot = s_power_snapshot;
        return ESP_OK;
    }
    *snapshot = (power_service_snapshot_t)
    {
        .info =
        {
            .battery_voltage_mv = 3910,
            .battery_percent = 78,
            .is_charging = false,
            .is_vbus_connected = false,
        },
        .sampled_at_ms = 123456,
        .valid = true,
    };
    return ESP_OK;
}

void host_time_set_local_epoch(int64_t epoch)
{
    atomic_store(&s_local_epoch, epoch);
}

esp_err_t time_service_get_local(struct tm *local_time)
{
    if (local_time == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const time_t epoch = atomic_load(&s_local_epoch);
    if (!atomic_load(&s_time_available) || epoch < 0)
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (epoch > 0)
    {
        return localtime_r(&epoch, local_time) != NULL ? ESP_OK : ESP_FAIL;
    }
    *local_time = (struct tm)
    {
        .tm_sec = 0,
        .tm_min = 30,
        .tm_hour = 8,
        .tm_mday = 16,
        .tm_mon = 6,
        .tm_year = 126,
        .tm_wday = 4,
        .tm_yday = 196,
        .tm_isdst = 0,
    };
    return ESP_OK;
}

esp_err_t time_service_get_utc(struct tm *utc_time)
{
    if (utc_time == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_time_available))
    {
        return ESP_ERR_INVALID_STATE;
    }
    *utc_time = (struct tm)
    {
        .tm_sec = 0,
        .tm_min = 30,
        .tm_hour = 0,
        .tm_mday = 16,
        .tm_mon = 6,
        .tm_year = 126,
        .tm_wday = 4,
        .tm_yday = 196,
        .tm_isdst = 0,
    };
    return ESP_OK;
}

void host_time_set_quality(int quality)
{
    atomic_store(&s_time_quality, quality);
}

time_service_quality_t time_service_get_quality(void)
{
    if (!atomic_load(&s_time_available))
    {
        return TIME_SERVICE_QUALITY_INVALID;
    }
    return (time_service_quality_t)atomic_load(&s_time_quality);
}

esp_err_t time_service_request_sync(void)
{
    if (!atomic_load(&s_time_available))
    {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_store(&s_time_sync_entered, true);
    while (atomic_load(&s_time_sync_blocked))
    {
        (void)usleep(1000U);
    }
    atomic_store(&s_time_sync_owned, true);
    atomic_store(&s_time_quality, TIME_SERVICE_QUALITY_NTP);
    return ESP_OK;
}

esp_err_t time_service_cancel_sync(void)
{
    atomic_store(&s_time_sync_owned, false);
    return ESP_OK;
}

esp_err_t time_service_alarm_configure(
    const time_service_alarm_config_t *config)
{
    if (config == NULL ||
            (!config->match_second && !config->match_minute &&
             !config->match_hour && !config->match_day &&
             !config->match_weekday))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_time_available))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    atomic_store(&s_time_alarm_enabled, true);
    return ESP_OK;
}

esp_err_t time_service_alarm_disable(void)
{
    atomic_store(&s_time_alarm_enabled, false);
    return ESP_OK;
}

esp_err_t time_service_alarm_get_status(time_service_alarm_status_t *status)
{
    if (status == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_time_available))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    *status = (time_service_alarm_status_t)
    {
        .enabled = atomic_load(&s_time_alarm_enabled),
        .pending = false,
        .interrupt_active = false,
    };
    return ESP_OK;
}

esp_err_t imu_service_get_motion(imu_service_motion_t *motion)
{
    *motion = (imu_service_motion_t)
    {
        0
    };
    return s_has_motion ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

esp_err_t imu_service_get_snapshot(imu_service_snapshot_t *snapshot)
{
    if (snapshot == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_imu_available))
    {
        *snapshot = (imu_service_snapshot_t)
        {
            0
        };
        return ESP_OK;
    }
    const uint32_t sequence = atomic_fetch_add(&s_imu_sequence, 1U);
    const int64_t now_us = esp_timer_get_time();
    *snapshot = (imu_service_snapshot_t)
    {
        .sample =
        {
            .acceleration_mps2 =
            {
                .x = 0.35F,
                .y = -0.20F,
                .z = 9.80F,
            },
            .angular_velocity_dps =
            {
                .x = 1.0F,
                .y = -2.0F,
                .z = 0.5F,
            },
            .temperature_c = 26.5F,
            .data_ready = true,
            .sampled_at_us = now_us,
            .sequence = sequence,
        },
        .sampled_at_us = now_us,
        .sequence = sequence,
        .valid = true,
        .available = true,
    };
    return ESP_OK;
}

imu_service_state_t imu_service_get_state(void)
{
    return IMU_SERVICE_STATE_RUNNING;
}

esp_err_t audio_service_get_config(audio_service_config_t *config)
{
    if (config == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *config = (audio_service_config_t)
    {
        .sample_rate_hz = 16000U,
        .bits_per_sample = 16U,
        .channels = 2U,
        .mclk_multiple = 384U,
    };
    return ESP_OK;
}

bool audio_service_is_available(void)
{
    return atomic_load(&s_audio_available);
}

audio_service_state_t audio_service_get_state(void)
{
    pthread_mutex_lock(&s_audio_mutex);
    const audio_service_state_t state = s_audio_state;
    pthread_mutex_unlock(&s_audio_mutex);
    return state;
}

bool audio_service_is_leased(void)
{
    pthread_mutex_lock(&s_audio_mutex);
    const bool leased = s_audio_lease.token != 0U;
    pthread_mutex_unlock(&s_audio_mutex);
    return leased;
}

/* Called only while s_audio_mutex protects the owner and stream state. */
static bool _audio_lease_matches(audio_service_lease_t lease)
{
    return lease.token != 0U && lease.token == s_audio_lease.token &&
           lease.generation == s_audio_lease.generation;
}

esp_err_t audio_service_acquire(audio_service_session_kind_t kind,
                                audio_service_lease_t *lease)
{
    if (lease == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *lease = (audio_service_lease_t)
    {
        0
    };
    if (kind != AUDIO_SERVICE_SESSION_RECORD &&
            kind != AUDIO_SERVICE_SESSION_PLAYBACK &&
            kind != AUDIO_SERVICE_SESSION_MAINTENANCE)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_audio_mutex);
    if (!atomic_load(&s_audio_available) || s_audio_lease.token != 0U ||
            s_audio_state != AUDIO_SERVICE_STATE_READY)
    {
        pthread_mutex_unlock(&s_audio_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (++s_audio_lease_generation == 0U)
    {
        ++s_audio_lease_generation;
    }
    s_audio_lease = (audio_service_lease_t)
    {
        .token = s_audio_lease_generation,
        .generation = s_audio_lease_generation,
    };
    s_audio_kind = kind;
    s_audio_state = AUDIO_SERVICE_STATE_RUNNING;
    *lease = s_audio_lease;
    pthread_mutex_unlock(&s_audio_mutex);
    return ESP_OK;
}

esp_err_t audio_service_release(audio_service_lease_t lease)
{
    pthread_mutex_lock(&s_audio_mutex);
    if (!_audio_lease_matches(lease))
    {
        pthread_mutex_unlock(&s_audio_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_audio_fail_next_release)
    {
        s_audio_fail_next_release = false;
        s_audio_state = AUDIO_SERVICE_STATE_ERROR;
        pthread_mutex_unlock(&s_audio_mutex);
        return ESP_FAIL;
    }
    s_audio_lease = (audio_service_lease_t)
    {
        0
    };
    s_audio_kind = AUDIO_SERVICE_SESSION_RECORD;
    s_audio_state = AUDIO_SERVICE_STATE_READY;
    pthread_mutex_unlock(&s_audio_mutex);
    return ESP_OK;
}

esp_err_t audio_service_write_leased(audio_service_lease_t lease, void *data,
                                     size_t bytes, size_t *written,
                                     uint32_t timeout_ms)
{
    /* Keep the fixture's transport pacing outside the ownership transaction. */
    (void)timeout_ms;
    if (written != NULL)
    {
        *written = 0U;
    }
    if (data == NULL || bytes == 0U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    (void)usleep(1000U);
    pthread_mutex_lock(&s_audio_mutex);
    if (!atomic_load(&s_audio_available) || !_audio_lease_matches(lease) ||
            s_audio_state != AUDIO_SERVICE_STATE_RUNNING)
    {
        pthread_mutex_unlock(&s_audio_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (written != NULL)
    {
        *written = bytes;
    }
    pthread_mutex_unlock(&s_audio_mutex);
    return ESP_OK;
}

esp_err_t audio_service_read_leased(audio_service_lease_t lease, void *data,
                                    size_t bytes, size_t *read,
                                    uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (read != NULL)
    {
        *read = 0U;
    }
    if (data == NULL || bytes == 0U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    (void)usleep(1000U);
    pthread_mutex_lock(&s_audio_mutex);
    if (!atomic_load(&s_audio_available) || !_audio_lease_matches(lease) ||
            s_audio_state != AUDIO_SERVICE_STATE_RUNNING ||
            s_audio_kind == AUDIO_SERVICE_SESSION_PLAYBACK)
    {
        pthread_mutex_unlock(&s_audio_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    memset(data, 0, bytes);
    if (bytes >= sizeof(int16_t))
    {
        const int16_t peak = (int16_t)atomic_load(&s_audio_read_peak);
        memcpy(data, &peak, sizeof(peak));
    }
    if (read != NULL)
    {
        *read = bytes;
    }
    atomic_fetch_add(&s_audio_read_count, 1U);
    pthread_mutex_unlock(&s_audio_mutex);
    return ESP_OK;
}

esp_err_t audio_service_set_volume(uint8_t percent)
{
    if (percent > 100U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    /* A service without an audio path rejects the request before it reaches the
     * codec, exactly like the real one when it is not initialized. */
    if (!atomic_load(&s_audio_available))
    {
        return ESP_ERR_INVALID_STATE;
    }
    atomic_fetch_add(&s_audio_set_volume_count, 1U);
    if (atomic_exchange(&s_audio_fail_next_volume, false))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_audio_volume, percent);
    if (atomic_exchange(&s_audio_fail_after_volume, false))
    {
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* Mirrors the real service: apply, then store once. The level stays applied
 * when the store fails, and nothing is stored when the audio path refuses. */
esp_err_t audio_service_set_volume_persisted(uint8_t percent)
{
    const esp_err_t applied = audio_service_set_volume(percent);
    if (applied != ESP_OK)
    {
        return applied;
    }
    atomic_store(&s_nv_volume, percent);
    atomic_store(&s_nv_volume_present, true);
    atomic_fetch_add(&s_nv_volume_set_count, 1U);
    return ESP_OK;
}

esp_err_t audio_service_get_volume(uint8_t *percent)
{
    if (percent == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_audio_available))
    {
        return ESP_ERR_INVALID_STATE;
    }
    *percent = (uint8_t)atomic_load(&s_audio_volume);
    return ESP_OK;
}

esp_err_t audio_service_set_mute(bool muted)
{
    if (atomic_exchange(&s_audio_fail_next_mute, false))
    {
        return ESP_FAIL;
    }
    atomic_store(&s_audio_muted, muted);
    return ESP_OK;
}

esp_err_t audio_service_get_mute(bool *muted)
{
    if (muted == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *muted = atomic_load(&s_audio_muted);
    return ESP_OK;
}

esp_err_t audio_service_set_pa(bool enabled)
{
    atomic_store(&s_audio_pa_enabled, enabled);
    return ESP_OK;
}

esp_err_t audio_service_get_pa(bool *enabled)
{
    if (enabled == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *enabled = atomic_load(&s_audio_pa_enabled);
    return ESP_OK;
}

esp_err_t app_manager_volume_read(const app_manager_control_center_ops_t *ops,
                                  uint8_t *percent, uint32_t *revision)
{
    *revision = s_volume_revision;
    return ops->get_volume(percent);
}

esp_err_t app_manager_volume_edit(const app_manager_control_center_ops_t *ops,
                                  uint32_t revision, uint8_t percent, bool commit)
{
    if (revision != s_volume_revision)
    {
        return ESP_ERR_INVALID_STATE;
    }
    return commit && ops->set_volume_persisted != NULL ?
           ops->set_volume_persisted(percent) : ops->set_volume(percent);
}

esp_err_t app_manager_control_brightness_read(app_manager_brightness_t *snapshot)
{
    snapshot->raw = s_brightness;
    snapshot->revision = s_brightness_revision;
    snapshot->pending = s_brightness_pending;
    return ESP_OK;
}

esp_err_t app_manager_control_brightness_edit(uint32_t revision, uint8_t raw, bool commit)
{
    if (revision != s_brightness_revision)
    {
        return ESP_ERR_INVALID_STATE;
    }
    s_panel_brightness = raw;
    if (commit)
    {
        s_brightness = raw;
        ++s_brightness_commits;
    }
    return ESP_OK;
}

void host_brightness_begin_external(uint8_t brightness)
{
    ++s_brightness_revision;
    s_brightness_pending = true;
    s_panel_brightness = brightness;
    ++s_brightness_commits;
}

void host_brightness_finish_external(void)
{
    assert(s_brightness_pending);
    s_brightness = s_panel_brightness;
    s_brightness_pending = false;
}

esp_err_t app_manager_screen_set_brightness(uint8_t brightness)
{
    host_brightness_begin_external(brightness);
    host_brightness_finish_external();
    return ESP_OK;
}

esp_err_t app_manager_screen_set_brightness_temp(uint8_t brightness)
{
    s_panel_brightness = brightness;
    return ESP_OK;
}

unsigned host_brightness_commits(void)
{
    return s_brightness_commits;
}

uint8_t host_panel_brightness(void)
{
    return s_panel_brightness;
}

uint8_t app_manager_screen_get_brightness(void)
{
    return s_brightness;
}

esp_err_t app_manager_screen_resume(void)
{
    if (s_screen_resume_failures > 0U)
    {
        s_screen_resume_failures--;
        return ESP_ERR_NO_MEM;
    }
    s_screen_resumed = true;
    return ESP_OK;
}

bool app_manager_screen_is_suspended(void)
{
    return !s_screen_resumed;
}

bool host_screen_is_resumed(void)
{
    return s_screen_resumed;
}

void host_power_reset_screen(void)
{
    s_screen_resumed = false;
}

void host_power_fail_screen_resume(unsigned count)
{
    s_screen_resume_failures = count;
}

bool app_manager_key_action_is_supported(app_manager_key_action_t action)
{
    if ((unsigned)action >= (unsigned)APP_MANAGER_KEY_ACTION_COUNT)
    {
        return false;
    }
    switch (action)
    {
    case APP_MANAGER_KEY_ACTION_VOLUME_UP:
    case APP_MANAGER_KEY_ACTION_VOLUME_DOWN:
    case APP_MANAGER_KEY_ACTION_MUTE_TOGGLE:
        return false;
    default:
        return true;
    }
}

esp_err_t app_manager_key_binding_get(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t *action)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT || action == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *action = s_key_bindings[key][gesture];
    return ESP_OK;
}

esp_err_t app_manager_key_binding_set(app_manager_key_t key,
                                      app_manager_key_gesture_t gesture,
                                      app_manager_key_action_t action)
{
    if (key < APP_MANAGER_KEY_HOME || key > APP_MANAGER_KEY_POWER ||
            gesture >= APP_MANAGER_KEY_GESTURE_COUNT ||
            action >= APP_MANAGER_KEY_ACTION_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!app_manager_key_action_is_supported(action))
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    s_key_bindings[key][gesture] = action;
    return ESP_OK;
}

esp_err_t app_manager_key_binding_reset_defaults(void)
{
    _host_key_bindings_reset();
    return ESP_OK;
}

uint32_t app_manager_control_prepare_power(void)
{
    return 1U;
}

bool app_manager_control_power_ready(uint32_t sequence)
{
    return sequence == 1U;
}

app_manager_pm_state_t app_manager_pm_get_state(void)
{
    return s_screen_resumed ? APP_MANAGER_PM_ACTIVE : APP_MANAGER_PM_SCREEN_OFF;
}

void app_manager_pm_hold_display(uint32_t duration_ms)
{
    atomic_store(&s_display_hold_ms, duration_ms);
}

uint32_t host_pm_display_hold_ms(void)
{
    return atomic_load(&s_display_hold_ms);
}

esp_err_t app_manager_pm_request_screen_off(void)
{
    return ESP_OK;
}

esp_err_t app_manager_pm_request_standby(void)
{
    return s_standby_supported ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

bool app_manager_pm_is_standby_supported(void)
{
    return s_standby_supported;
}

void host_motion_set_supported(bool supported)
{
    s_has_motion = supported;
    s_raise = true;
    s_flip = false;
}

esp_err_t app_manager_motion_get(bool *raise, bool *flip)
{
    if (raise)
    {
        *raise = s_raise;
    }
    if (flip)
    {
        *flip = s_flip;
    }
    return s_has_motion ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

esp_err_t app_manager_motion_set(bool raise, bool flip)
{
    assert(s_has_motion);
    s_raise = raise;
    s_flip = flip;
    return ESP_OK;
}

void host_haptics_set_supported(bool supported)
{
    atomic_store(&s_has_haptics, supported);
    atomic_store(&s_haptics_enabled, true);
    atomic_store(&s_strength, 2U);
    atomic_store(&s_feedback_count, 0U);
}

unsigned host_haptics_count(void)
{
    return atomic_load(&s_feedback_count);
}

esp_err_t app_manager_haptics_get(bool *enabled, uint8_t *strength)
{
    if (enabled)
    {
        *enabled = atomic_load(&s_haptics_enabled);
    }
    if (strength)
    {
        *strength = atomic_load(&s_strength);
    }
    return atomic_load(&s_has_haptics) ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

void app_manager_haptics_play(app_manager_haptic_t effect)
{
    if (atomic_load(&s_has_haptics) && atomic_load(&s_haptics_enabled) &&
            effect != APP_MANAGER_HAPTIC_STOP)
    {
        atomic_fetch_add(&s_feedback_count, 1U);
    }
}

esp_err_t app_manager_haptics_set(bool enabled, uint8_t strength)
{
    assert(atomic_load(&s_has_haptics) && strength >= 1U && strength <= 3U);
    atomic_store(&s_haptics_enabled, enabled);
    atomic_store(&s_strength, strength);
    app_manager_haptics_play(APP_MANAGER_HAPTIC_CONFIRM);
    return ESP_OK;
}

void host_pm_set_standby_supported(bool supported)
{
    s_standby_supported = supported;
}

int32_t app_manager_pm_get_timeout_ms(void)
{
    return s_screen_timeout_ms;
}

esp_err_t app_manager_pm_set_timeout_ms(int32_t timeout_ms)
{
    s_screen_timeout_ms = timeout_ms;
    return ESP_OK;
}

esp_err_t app_manager_pm_set_timeout_ms_async(int32_t timeout_ms)
{
    s_screen_timeout_ms = timeout_ms;
    return ESP_OK;
}

int32_t app_manager_pm_get_standby_delay_ms(void)
{
    return s_standby_supported ? s_standby_timeout_ms : -1;
}

esp_err_t app_manager_pm_set_standby_delay_ms(int32_t timeout_ms)
{
    if (!s_standby_supported)
    {
        return timeout_ms == -1 ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    }
    s_standby_timeout_ms = timeout_ms;
    return ESP_OK;
}

esp_err_t app_manager_pm_set_standby_delay_ms_async(int32_t timeout_ms)
{
    if (!s_standby_supported)
    {
        return timeout_ms == -1 ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
    }
    s_standby_timeout_ms = timeout_ms;
    return ESP_OK;
}

bool sd_storage_service_is_mounted(void)
{
    return atomic_load(&s_storage_available);
}

const char *sd_storage_service_get_mount_path(void)
{
    return "/sdcard";
}

/* Real file I/O and image decoding are exercised by camera-service and the simulator. */
uint32_t photo_service_generation(void)
{
    return sd_storage_service_is_mounted() ? 1U : 0U;
}

esp_err_t photo_service_save(photo_job_t **job, const uint16_t *pixels)
{
    (void)job;
    (void)pixels;
    return ESP_ERR_INVALID_STATE;
}

uint32_t photo_service_revision(void)
{
    return 1U;
}

esp_err_t photo_service_index(photo_job_t **job)
{
    (void)job;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t photo_service_relative_path(const char *name, char *path, size_t capacity)
{
    (void)name;
    (void)path;
    (void)capacity;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t photo_service_load(photo_job_t **job, const char *name,
                             uint32_t generation, uint32_t revision,
                             uint16_t max_width, uint16_t max_height)
{
    (void)job;
    (void)name;
    (void)generation;
    (void)revision;
    (void)max_width;
    (void)max_height;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t photo_service_load_exact(photo_job_t **job, const char *name,
                                   uint32_t generation, uint32_t revision,
                                   uint16_t width, uint16_t height)
{
    return photo_service_load(job, name, generation, revision, width, height);
}

const photo_result_t *photo_service_poll(const photo_job_t *job)
{
    (void)job;
    return NULL;
}

photo_job_t *photo_service_retain(photo_job_t *job)
{
    assert(job == NULL);
    return NULL;
}

void photo_service_release(photo_job_t **job)
{
    assert(*job == NULL);
}

esp_err_t esp_vfs_fat_info(const char *base_path, uint64_t *total_bytes,
                           uint64_t *free_bytes)
{
    if (base_path == NULL || strcmp(base_path, "/sdcard") != 0 ||
            total_bytes == NULL || free_bytes == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    *total_bytes = 32ULL * 1024ULL * 1024ULL * 1024ULL;
    *free_bytes = 24ULL * 1024ULL * 1024ULL * 1024ULL;
    return ESP_OK;
}

uint32_t esp_random(void)
{
    return atomic_fetch_add(&s_random_nonce, 0x9E3779B9U);
}

const esp_app_desc_t *esp_app_get_description(void)
{
    return &s_app_description;
}

static host_blob_slot_t *_host_blob_lookup(const char *key)
{
    for (size_t i = 0; i < sizeof(s_blobs) / sizeof(s_blobs[0]); ++i)
    {
        if (key != NULL && strcmp(key, s_blobs[i].key) == 0)
        {
            return &s_blobs[i];
        }
    }
    return NULL;
}

esp_err_t nv_storage_set_blob(const char *key, const void *data, size_t len)
{
    host_blob_slot_t *slot = _host_blob_lookup(key);
    if (slot == NULL || data == NULL || len > slot->capacity)
    {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(slot->data, data, len);
    slot->size = len;
    return ESP_OK;
}

esp_err_t nv_storage_erase_key(const char *key)
{
    if (key == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    host_blob_slot_t *slot = _host_blob_lookup(key);
    if (slot != NULL)
    {
        slot->size = 0U;
        memset(slot->data, 0, slot->capacity);
    }
    else if (strcmp(key, "volume") == 0)
    {
        atomic_store(&s_nv_volume_present, false);
    }
    else if (strcmp(key, "battery_v1") == 0)
    {
        atomic_store(&s_nv_battery_v1_present, false);
    }
    return ESP_OK;
}

esp_err_t nv_storage_set_u8(const char *key, uint8_t value)
{
    if (key == NULL || strcmp(key, "volume") != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    atomic_store(&s_nv_volume, value);
    atomic_store(&s_nv_volume_present, true);
    atomic_fetch_add(&s_nv_volume_set_count, 1U);
    return ESP_OK;
}

esp_err_t nv_storage_get_u8(const char *key, uint8_t *output)
{
    if (key == NULL || output == NULL || strcmp(key, "volume") != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_nv_volume_present))
    {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *output = (uint8_t)atomic_load(&s_nv_volume);
    return ESP_OK;
}

esp_err_t nv_storage_set_u32(const char *key, uint32_t value)
{
    if (key == NULL || strcmp(key, "battery_v1") != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    atomic_store(&s_nv_battery_v1, value);
    atomic_store(&s_nv_battery_v1_present, true);
    return ESP_OK;
}

esp_err_t nv_storage_get_u32(const char *key, uint32_t *output)
{
    if (key == NULL || output == NULL || strcmp(key, "battery_v1") != 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (!atomic_load(&s_nv_battery_v1_present))
    {
        return ESP_ERR_NVS_NOT_FOUND;
    }
    *output = (uint32_t)atomic_load(&s_nv_battery_v1);
    return ESP_OK;
}

bool host_nv_volume_present(void)
{
    return atomic_load(&s_nv_volume_present);
}

uint8_t host_nv_volume(void)
{
    return (uint8_t)atomic_load(&s_nv_volume);
}

unsigned host_nv_volume_set_count(void)
{
    return atomic_load(&s_nv_volume_set_count);
}

void host_nv_clear_volume(void)
{
    atomic_store(&s_nv_volume_present, false);
    atomic_store(&s_nv_volume_set_count, 0U);
}

esp_err_t nv_storage_get_blob(const char *key, void *out, size_t *size)
{
    host_blob_slot_t *slot = _host_blob_lookup(key);
    if (slot == NULL || out == NULL || size == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (slot->size == 0U)
    {
        return slot->missing_error;
    }
    if (*size < slot->size)
    {
        *size = slot->size;
        return slot->small_error;
    }
    memcpy(out, slot->data, slot->size);
    *size = slot->size;
    return ESP_OK;
}

const char *esp_err_to_name(esp_err_t error)
{
    switch (error)
    {
    case ESP_OK:
        return "ESP_OK";
    case ESP_FAIL:
        return "ESP_FAIL";
    case ESP_ERR_NO_MEM:
        return "ESP_ERR_NO_MEM";
    case ESP_ERR_INVALID_ARG:
        return "ESP_ERR_INVALID_ARG";
    case ESP_ERR_INVALID_STATE:
        return "ESP_ERR_INVALID_STATE";
    case ESP_ERR_INVALID_SIZE:
        return "ESP_ERR_INVALID_SIZE";
    case ESP_ERR_NOT_FOUND:
        return "ESP_ERR_NOT_FOUND";
    case ESP_ERR_NOT_SUPPORTED:
        return "ESP_ERR_NOT_SUPPORTED";
    case ESP_ERR_TIMEOUT:
        return "ESP_ERR_TIMEOUT";
    case ESP_ERR_NOT_FINISHED:
        return "ESP_ERR_NOT_FINISHED";
    default:
        return "ESP_ERR_UNKNOWN";
    }
}
