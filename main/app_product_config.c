#include "app_product_config.h"

#include "freertos/FreeRTOS.h"

#define APP_PRODUCT_IMU_TASK_PRIORITY         6U
#define APP_PRODUCT_SYSTEM_PM_TASK_PRIORITY   5U
#define APP_PRODUCT_APP_CONTROL_TASK_PRIORITY 5U
#define APP_PRODUCT_TIME_TASK_PRIORITY        4U
#define APP_PRODUCT_POWER_TASK_PRIORITY       4U
#define APP_PRODUCT_CONNECTIVITY_TASK_PRIORITY 4U
#define APP_PRODUCT_WIFI_TASK_PRIORITY        4U
#define APP_PRODUCT_DEVICE_LINK_TASK_PRIORITY 4U
#define APP_PRODUCT_WEATHER_TASK_PRIORITY      4U
#define APP_PRODUCT_MUSIC_TASK_PRIORITY       4U
/* Keep the decoder ahead of the LVGL worker during page transitions. */
#define APP_PRODUCT_MUSIC_AUDIO_PRIORITY      7U
#define APP_PRODUCT_CHORE_TASK_PRIORITY        4U

/* A user-opened Wi-Fi switch with no saved network keeps the radio available
 * for this long; without a completed connection it turns itself off again. */
#define APP_PRODUCT_WIFI_NO_PROFILE_WINDOW_MS  (5U * 60U * 1000U)

/* Recent-tasks keeps four resident Apps: Home plus three business slots.
 * The switcher renders descriptors and icons, not retained screen pixels. */
#define APP_PRODUCT_MAX_RESIDENT_APPS          4U

#define APP_PRODUCT_PRIORITY_VALID(priority) \
    ((priority) > 0U && (priority) < configMAX_PRIORITIES)

_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_IMU_TASK_PRIORITY),
               "invalid product IMU task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_SYSTEM_PM_TASK_PRIORITY),
               "invalid product system-PM task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_APP_CONTROL_TASK_PRIORITY),
               "invalid product app-control task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_TIME_TASK_PRIORITY),
               "invalid product time task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_POWER_TASK_PRIORITY),
               "invalid product power task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(
                   APP_PRODUCT_CONNECTIVITY_TASK_PRIORITY),
               "invalid product connectivity task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_WIFI_TASK_PRIORITY),
               "invalid product Wi-Fi task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(
                   APP_PRODUCT_DEVICE_LINK_TASK_PRIORITY),
               "invalid product device-link task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_WEATHER_TASK_PRIORITY),
               "invalid product weather task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_MUSIC_TASK_PRIORITY),
               "invalid product music task priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_MUSIC_AUDIO_PRIORITY),
               "invalid product music audio priority");
_Static_assert(APP_PRODUCT_PRIORITY_VALID(APP_PRODUCT_CHORE_TASK_PRIORITY),
               "invalid product chore task priority");

#if !defined(MT_PRODUCT_RADIO_ENABLED) || \
    !defined(MT_PRODUCT_RADIO_OPTIONAL) || \
    !defined(MT_PRODUCT_SYSTEM_PM_SUPPORTED) || \
    !defined(MT_PRODUCT_HOSTED_RADIO) || \
    !defined(MT_PRODUCT_DEVICE_PANEL) || \
    !defined(MT_PRODUCT_DEVICE_PLATFORM)
    #error "The selected MicroTech product must provide generated policy macros"
#endif

static const app_product_config_t s_product_config =
{
    .audio = {
        .stream = {
            .sample_rate_hz = 16000U,
            .bits_per_sample = 16U,
            .channels = 2U,
            .mclk_multiple = 384U,
        },
        /* 0..100 maps to -50..0 dB after board-specific PA compensation. */
        .volume_percent = 100U,
        .muted = false,
        .pa_enabled = true,
    },
    .sd = {
        .mount_path = MT_PRODUCT_INTERNAL_STORAGE ? "/media" : "/sdcard",
        .max_files = 5,
        .allocation_unit_size = 16U * 1024U,
    },
    .imu = {
        .sample_rate_hz = 100U,
        .task_priority = APP_PRODUCT_IMU_TASK_PRIORITY,
    },
    .power = {
        .poll_interval_ms = 5000U,
        .irq_poll_interval_ms = 100U,
        .task_priority = APP_PRODUCT_POWER_TASK_PRIORITY,
    },
    .time = {
        .timezone = "CST-8",
        .sntp_server = "pool.ntp.org",
        .task_priority = APP_PRODUCT_TIME_TASK_PRIORITY,
    },
    .weather = {
        .server_base_url = CONFIG_MAIN_WEATHER_SERVER_BASE_URL,
        .device_token = CONFIG_MAIN_WEATHER_DEVICE_TOKEN,
        .cache_directory = "/data",
        .task_priority = APP_PRODUCT_WEATHER_TASK_PRIORITY,
        .current_refresh_seconds = 20U * 60U,
        .alerts_refresh_seconds = 10U * 60U,
        .hourly_refresh_seconds = 60U * 60U,
        .daily_refresh_seconds = 4U * 60U * 60U,
        .manual_refresh_min_seconds = 60U,
        .allow_private_http = false,
    },
    .music = {
        .api_task_priority = APP_PRODUCT_MUSIC_TASK_PRIORITY,
        .audio_task_priority = APP_PRODUCT_MUSIC_AUDIO_PRIORITY,
        .default_quality = MUSIC_QUALITY_STANDARD,
    },
    .chore = {
        .task_priority = APP_PRODUCT_CHORE_TASK_PRIORITY,
        .warning_duration_ms = 500U,
    },
    .device_info = {
        .panel = MT_PRODUCT_DEVICE_PANEL,
        .platform = MT_PRODUCT_DEVICE_PLATFORM,
        .internal_storage = MT_PRODUCT_INTERNAL_STORAGE,
        .ai_key = MT_PRODUCT_AI_KEY,
    },
    .radio_enabled = MT_PRODUCT_RADIO_ENABLED,
    .radio_optional = MT_PRODUCT_RADIO_OPTIONAL,
    .system_pm_supported = MT_PRODUCT_SYSTEM_PM_SUPPORTED,
#if CONFIG_IDF_TARGET_ESP32S31
    .deep_sleep_after_ms = 30U * 60U * 1000U,
#endif
    .connectivity = {
        .task_priority = APP_PRODUCT_CONNECTIVITY_TASK_PRIORITY,
        .wifi_task_priority = APP_PRODUCT_WIFI_TASK_PRIORITY,
        .no_profile_radio_window_ms = APP_PRODUCT_WIFI_NO_PROFILE_WINDOW_MS,
        .recovery_window_ms = 5U * 60U * 1000U,
        .recovery_initial_delay_ms = 10000U,
        .recovery_max_delay_ms = 60000U,
    },
    .device_link = {
        .runtime_port = NULL,
        .task_priority = APP_PRODUCT_DEVICE_LINK_TASK_PRIORITY,
        .window_ms = DEVICE_LINK_SERVICE_WINDOW_MS,
        .recovery = {
            .authentication_timeout_ms = 30000U,
            .authentication_grace_ms = 5000U,
            .recovery_cooldown_ms = 120000U,
            .reconnect_cooldown_ms = 300000U,
        },
        .firmware_major = 0U,
        .firmware_minor = 1U,
        .firmware_patch = 0U,
    },
    .system_pm_task_priority = APP_PRODUCT_SYSTEM_PM_TASK_PRIORITY,
    .app_control_task_priority = APP_PRODUCT_APP_CONTROL_TASK_PRIORITY,
    .app_max_resident_apps = APP_PRODUCT_MAX_RESIDENT_APPS,
    .app_resident_policy = APP_MANAGER_RESIDENT_EVICT_OLDEST_BACKGROUND,
};

const app_product_config_t *app_product_config_get(void)
{
    return &s_product_config;
}
