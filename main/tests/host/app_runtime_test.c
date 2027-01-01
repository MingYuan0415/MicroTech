#include "app_runtime.h"

#include "app_manager.h"
#include "app_manager_config.h"
#include "apps_persistence.h"
#include "home_wallpaper.h"
#include "app_runtime_pm.h"
#include "app_runtime_power.h"
#include "app_storage.h"
#include "chore_service.h"
#include "connectivity_manager.h"
#include "audio_service.h"
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    #include "camera_service.h"
#endif
#include "ble_runtime.h"
#include "ble_revoke_journal.h"
#include "device_link_file.h"
#include "device_link_network.h"
#include "network_service.h"
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    #include "network_http.h"
#endif
#include "file_service.h"
#include "device_link_service.h"
#include "factory_reset_service.h"
#include "bsp_hal.h"
#include "event_bus.h"
#include "fs_storage/fs_storage.h"
#include "imu_service.h"
#include "music_service.h"
#include "network_runtime.h"
#include "p4_radio_runtime.h"
#include "nv_storage.h"
#include "power_service.h"
#include "battery_service.h"
#include "sd_storage_service.h"
#include "system_pm.h"
#include "time_service.h"
#include "weather_service.h"

#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TEST_EVENT_CAPACITY 256U

typedef enum
{
    TEST_EVENT_NONE = 0,
    TEST_EVENT_LOG_INIT,
    TEST_EVENT_NV_INIT,
    TEST_EVENT_FACTORY_RESET_INIT,
    TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING,
    TEST_EVENT_PHONE_CLEAR,
    TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE,
    TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE,
    TEST_EVENT_APPS_RESET_PERSISTED_STATE,
    TEST_EVENT_AUDIO_RESET_PERSISTED_STATE,
    TEST_EVENT_MUSIC_RESET_PERSISTED_STATE,
    TEST_EVENT_FS_INIT,
    TEST_EVENT_FS_WIPE_DATA,
    TEST_EVENT_APP_STORAGE_INIT,
    TEST_EVENT_EVENT_BUS_INIT,
    TEST_EVENT_BSP_INIT,
    TEST_EVENT_TIME_REGISTER_RTC,
    TEST_EVENT_TIME_INIT,
    TEST_EVENT_CHORE_INIT,
    TEST_EVENT_PM_BUILD_CONFIG,
    TEST_EVENT_SYSTEM_PM_INIT,
    TEST_EVENT_APP_MANAGER_INIT,
    TEST_EVENT_GET_UI_DISPATCH,
    TEST_EVENT_REGISTER_UI_DISPATCH,
    TEST_EVENT_REGISTER_WAKE_REQUESTER,
    TEST_EVENT_PM_PREPARE_POWER,
    TEST_EVENT_POWER_INIT,
    TEST_EVENT_CAMERA_INIT,
    TEST_EVENT_CAMERA_DEINIT,
    TEST_EVENT_POWER_SUBSCRIBE,
    TEST_EVENT_IMU_REGISTER,
    TEST_EVENT_IMU_INIT,
    TEST_EVENT_AUDIO_INIT,
    TEST_EVENT_SD_REGISTER,
    TEST_EVENT_SD_INIT,
    TEST_EVENT_NETWORK_INIT,
    TEST_EVENT_CONNECTIVITY_INIT,
    TEST_EVENT_CONNECTIVITY_SUBSCRIBE,
    TEST_EVENT_CONNECTIVITY_GET_STATUS,
    TEST_EVENT_TIME_NETWORK_READY,
    TEST_EVENT_BLE_INIT,
    TEST_EVENT_HOSTED_INIT,
    TEST_EVENT_FACTORY_RESET_COMPLETE,
    TEST_EVENT_DEVICE_LINK_RELEASE_GATE,
    TEST_EVENT_BUILTIN_DISCOVER,
    TEST_EVENT_APP_NAVIGATE,
    TEST_EVENT_DISPLAY_COMMIT,
    TEST_EVENT_SCREEN_COMMIT,
    TEST_EVENT_STARTUP_COMMIT,
    TEST_EVENT_SYSTEM_PM_CANCEL,
    TEST_EVENT_BLE_DEINIT,
    TEST_EVENT_CONNECTIVITY_DEINIT,
    TEST_EVENT_CONNECTIVITY_UNSUBSCRIBE,
    TEST_EVENT_SD_DEINIT,
    TEST_EVENT_AUDIO_DEINIT,
    TEST_EVENT_IMU_DEINIT,
    TEST_EVENT_POWER_UNSUBSCRIBE,
    TEST_EVENT_POWER_DEINIT,
    TEST_EVENT_UNREGISTER_WAKE_REQUESTER,
    TEST_EVENT_APP_MANAGER_DEINIT,
    TEST_EVENT_ABANDON_PENDING_UI,
    TEST_EVENT_UNREGISTER_UI_DISPATCH,
    TEST_EVENT_SYSTEM_PM_DEINIT,
    TEST_EVENT_CHORE_DEINIT,
    TEST_EVENT_TIME_DEINIT,
    TEST_EVENT_BSP_DEINIT,
    TEST_EVENT_APP_STORAGE_DEINIT,
    TEST_EVENT_FS_DEINIT,
    TEST_EVENT_FACTORY_RESET_DEINIT,
    TEST_EVENT_NV_DEINIT,
} test_event_t;

typedef struct test_runtime
{
    test_event_t events[TEST_EVENT_CAPACITY];
    size_t event_count;
    test_event_t failure_event;
    esp_err_t failure_result;
    test_event_t secondary_failure_event;
    esp_err_t secondary_failure_result;
    bsp_capabilities_t capabilities;
    bool network_ready;
    bool time_network_ready;
    bool required_apps_present;
    bool connectivity_participant;
    bool device_link_participant;
    bool file_handler_registered;
    bool imu_participant;
    bool camera_participant;
    bool audio_participant;
    bool time_participant;
    bool weather_participant;
    bool file_participant;
    bool weather_network_ready;
    bool factory_reset_marker_durable;
    factory_reset_service_config_t reset_config;
    unsigned restart_requests;
    bool revoke_pending;
    bool device_link_started_gated;
    uint32_t weather_generation;
    bool sd_mounted;
    uint32_t imu_sample_rate_hz;
    esp_err_t sd_mount_result;
    bool format_requested;
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    bool camera_ops_missing;
#endif
    sd_storage_service_mount_ops_t sd_mount_ops;
    imu_service_imu_ops_t imu_ops;
    connectivity_manager_state_t connectivity_state;
    event_bus_cb_t connectivity_callback;
    void *connectivity_callback_context;
    event_bus_cb_t time_callback;
    void *time_callback_context;
    event_bus_cb_t power_callback;
    void *power_callback_context;
    unsigned weather_time_notifications;
    bool power_snapshot_valid;
    power_info_t power_info;
    unsigned charging_update_count;
    app_manager_charging_info_t charging_info;
    app_manager_battery_ops_t battery_ops;
} test_runtime_t;

EVENT_BUS_DEFINE_ID(CONNECTIVITY_MANAGER_MSG);
EVENT_BUS_DEFINE_ID(POWER_SERVICE_MSG);

static test_runtime_t s_test;

extern bool g_host_onboarding_pending;
void host_file_service_reset(void);
void host_file_service_set_init_result(esp_err_t result);
bool host_file_service_is_initialized(void);
size_t host_file_service_deinit_count(void);
void host_music_service_fake_reset(void);
unsigned host_music_service_fake_time_ready_calls(void);
bool host_music_service_fake_last_time_ready(void);
void host_onboarding_set_pending(bool pending);

static const app_manager_app_desc_t s_required_apps[] =
{
    {
        .name = "home", .id = APP_MANAGER_ID_HOME, .root_page_id = "root",
    },
    {
        .name = "menu", .id = APP_MANAGER_ID_MENU, .root_page_id = "root",
    },
    {
        .name = "settings", .id = APP_MANAGER_ID_SETTINGS,
        .root_page_id = "root",
    },
    {
        .name = "setup", .id = APP_MANAGER_ID_SETUP, .root_page_id = "root",
    },
    {
        .name = "weather", .id = APP_MANAGER_ID_WEATHER,
        .root_page_id = "root",
    },
    {
        .name = "clock", .id = APP_MANAGER_ID_CLOCK, .root_page_id = "root",
    },
    {
        .name = "recorder", .id = APP_MANAGER_ID_RECORDER,
        .root_page_id = "root",
    },
    {
        .name = "files", .id = APP_MANAGER_ID_FILES,
        .root_page_id = "browse",
    },
    {
        .name = "level", .id = APP_MANAGER_ID_LEVEL, .root_page_id = "root",
    },
    {
        .name = "diagnostics", .id = APP_MANAGER_ID_DIAGNOSTICS,
        .root_page_id = "root",
    },
};

static void _test_record(test_event_t event)
{
    assert(s_test.event_count < TEST_EVENT_CAPACITY);
    s_test.events[s_test.event_count++] = event;
}

static esp_err_t _test_result(test_event_t event)
{
    _test_record(event);
    if (s_test.failure_event == event)
    {
        return s_test.failure_result;
    }
    return s_test.secondary_failure_event == event ?
           s_test.secondary_failure_result : ESP_OK;
}

static void _test_reset(void)
{
    memset(&s_test, 0, sizeof(s_test));
    s_test.capabilities = BSP_CAPABILITY_DISPLAY | BSP_CAPABILITY_TOUCH |
                          BSP_CAPABILITY_INPUT |
                          BSP_CAPABILITY_POWER | BSP_CAPABILITY_IMU |
                          BSP_CAPABILITY_AUDIO;
    s_test.capabilities |= MT_PRODUCT_INTERNAL_STORAGE ? BSP_CAPABILITY_NAND :
                           BSP_CAPABILITY_SD | BSP_CAPABILITY_RTC;
    s_test.network_ready = true;
    s_test.required_apps_present = true;
    s_test.connectivity_state = CONNECTIVITY_MANAGER_STATE_IP_READY;
    s_test.failure_result = ESP_FAIL;
    s_test.secondary_failure_result = ESP_FAIL;
    s_test.sd_mounted = true;
    s_test.sd_mount_result = ESP_OK;
    host_file_service_reset();
    host_music_service_fake_reset();
}

static void _test_clear_events(void)
{
    s_test.event_count = 0;
}

static bool _test_event_seen(test_event_t event)
{
    bool seen = false;
    for (size_t index = 0; index < s_test.event_count; ++index)
    {
        if (s_test.events[index] == event)
        {
            seen = true;
            break;
        }
    }
    return seen;
}

static size_t _test_event_index(test_event_t event)
{
    for (size_t index = 0; index < s_test.event_count; ++index)
    {
        if (s_test.events[index] == event)
        {
            return index;
        }
    }
    return SIZE_MAX;
}

static void _test_expect_events(const test_event_t *expected, size_t count)
{
    assert(s_test.event_count == count);
    for (size_t index = 0; index < count; ++index)
    {
        assert(s_test.events[index] == expected[index]);
    }
}

static bool _test_rtc_available(void)
{
    return true;
}

static esp_err_t _test_rtc_read(struct tm *timeinfo)
{
    (void)timeinfo;
    return ESP_OK;
}

static esp_err_t _test_rtc_write(const struct tm *timeinfo)
{
    (void)timeinfo;
    return ESP_OK;
}

static esp_err_t _test_rtc_alarm_configure(
    const bsp_rtc_alarm_config_t *config)
{
    assert(config != NULL);
    return ESP_OK;
}

static esp_err_t _test_rtc_alarm_disable(void)
{
    return ESP_OK;
}

static esp_err_t _test_rtc_alarm_get_status(bsp_rtc_alarm_status_t *status)
{
    assert(status != NULL);
    memset(status, 0, sizeof(*status));
    return ESP_OK;
}

static esp_err_t _test_rtc_alarm_clear(void)
{
    return ESP_OK;
}

static esp_err_t _test_rtc_alarm_poll_interrupt(bool *active)
{
    assert(active != NULL);
    *active = false;
    return ESP_OK;
}

static bool _test_screen_available(void)
{
    return true;
}

static esp_err_t _test_screen_operation(void)
{
    return ESP_OK;
}

static esp_err_t _test_screen_commit(void)
{
    return _test_result(TEST_EVENT_SCREEN_COMMIT);
}

static bool _test_screen_state(void)
{
    return false;
}

static esp_err_t _test_set_brightness(uint8_t brightness)
{
    (void)brightness;
    return ESP_OK;
}

static uint8_t _test_get_brightness(void)
{
    return 50U;
}

static esp_err_t _test_set_enabled(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

static const bsp_rtc_ops_t s_rtc_ops =
{
    .is_available = _test_rtc_available,
    .read = _test_rtc_read,
    .write = _test_rtc_write,
    .alarm_configure = _test_rtc_alarm_configure,
    .alarm_disable = _test_rtc_alarm_disable,
    .alarm_get_status = _test_rtc_alarm_get_status,
    .alarm_clear = _test_rtc_alarm_clear,
    .alarm_poll_interrupt = _test_rtc_alarm_poll_interrupt,
};

static const bsp_screen_ops_t s_screen_ops =
{
    .is_available = _test_screen_available,
    .suspend = _test_screen_operation,
    .resume_prepare = _test_screen_operation,
    .resume_commit = _test_screen_commit,
    .is_suspended = _test_screen_state,
    .is_suspend_committed = _test_screen_state,
    .set_brightness = _test_set_brightness,
    .set_brightness_temp = _test_set_brightness,
    .get_brightness = _test_get_brightness,
    .set_enabled = _test_set_enabled,
    .set_power = _test_set_enabled,
};

static bool _test_imu_available(void)
{
    return true;
}

static esp_err_t _test_imu_read(bsp_imu_sample_t *sample)
{
    assert(sample != NULL);
    memset(sample, 0, sizeof(*sample));
    return ESP_OK;
}

static esp_err_t _test_imu_configure(uint32_t sample_rate_hz)
{
    s_test.imu_sample_rate_hz = sample_rate_hz;
    return ESP_OK;
}

static esp_err_t _test_imu_set_enabled(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

static bool _test_imu_data_ready(void)
{
    return true;
}

static esp_err_t _test_imu_interrupt_level(bool *active)
{
    assert(active != NULL);
    *active = false;
    return ESP_OK;
}

static const bsp_imu_ops_t s_imu_ops =
{
    .is_available = _test_imu_available,
    .configure = _test_imu_configure,
    .read = _test_imu_read,
    .set_enabled = _test_imu_set_enabled,
    .get_data_ready = _test_imu_data_ready,
    .get_interrupt_level = _test_imu_interrupt_level,
};

static bool _test_sd_available(void)
{
    return true;
}

static esp_err_t _test_sd_mount(const bsp_sd_config_t *config)
{
    assert(config != NULL);
    assert(strcmp(config->mount_point, MT_PRODUCT_INTERNAL_STORAGE ? "/media" : "/sdcard") == 0);
    s_test.format_requested = config->format_if_mount_failed;
    s_test.sd_mounted = s_test.sd_mount_result == ESP_OK;
    return s_test.sd_mount_result;
}

static esp_err_t _test_sd_unmount(void)
{
    s_test.sd_mounted = false;
    return ESP_OK;
}

static bool _test_sd_mounted(void)
{
    return s_test.sd_mounted;
}

static const char *_test_sd_mount_point(void)
{
    return MT_PRODUCT_INTERNAL_STORAGE ? "/media" : "/sdcard";
}

static const bsp_sd_ops_t s_sd_ops =
{
    .is_available = _test_sd_available,
    .mount = _test_sd_mount,
    .unmount = _test_sd_unmount,
    .is_mounted = _test_sd_mounted,
    .get_mount_point = _test_sd_mount_point,
};

static const bsp_display_port_t s_display_port;

static esp_err_t _test_ui_dispatch(void (*callback)(void *), void *argument)
{
    (void)callback;
    (void)argument;
    return ESP_OK;
}

const char *esp_err_to_name(esp_err_t code)
{
    (void)code;
    return "host error";
}

void test_log_write(const char *level, const char *tag, const char *format, ...)
{
    (void)level;
    (void)tag;
    (void)format;
    va_list arguments;
    va_start(arguments, format);
    va_end(arguments);
}

esp_err_t mt_log_init(void)
{
    return _test_result(TEST_EVENT_LOG_INIT);
}

esp_err_t nv_storage_init(void)
{
    return _test_result(TEST_EVENT_NV_INIT);
}

esp_err_t nv_storage_deinit(void)
{
    return _test_result(TEST_EVENT_NV_DEINIT);
}

esp_err_t app_manager_factory_reset_persisted_state(void)
{
    return _test_result(TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE);
}

esp_err_t apps_factory_reset_persisted_state(void)
{
    return _test_result(TEST_EVENT_APPS_RESET_PERSISTED_STATE);
}

esp_err_t fs_storage_init(void)
{
    return _test_result(TEST_EVENT_FS_INIT);
}

esp_err_t fs_storage_deinit(void)
{
    return _test_result(TEST_EVENT_FS_DEINIT);
}

bool fs_storage_is_initialized(void)
{
    return true;
}

esp_err_t fs_storage_wipe_data(void)
{
    return _test_result(TEST_EVENT_FS_WIPE_DATA);
}

esp_err_t app_storage_init(const char *root_directory)
{
    assert(root_directory != NULL);
    assert(strcmp(root_directory, "/data/apps") == 0);
    return _test_result(TEST_EVENT_APP_STORAGE_INIT);
}

esp_err_t app_storage_deinit(void)
{
    return _test_result(TEST_EVENT_APP_STORAGE_DEINIT);
}

esp_err_t event_bus_init(void)
{
    return _test_result(TEST_EVENT_EVENT_BUS_INIT);
}

esp_err_t event_bus_register_ui_dispatch(event_bus_ui_dispatch_fn dispatch,
        uint32_t queue_depth)
{
    assert(dispatch == _test_ui_dispatch);
    assert(queue_depth > 0U);
    return _test_result(TEST_EVENT_REGISTER_UI_DISPATCH);
}

esp_err_t event_bus_abandon_pending_ui(void)
{
    return _test_result(TEST_EVENT_ABANDON_PENDING_UI);
}

esp_err_t event_bus_unregister_ui_dispatch(
    event_bus_ui_dispatch_fn expected_dispatch)
{
    assert(expected_dispatch == _test_ui_dispatch);
    return _test_result(TEST_EVENT_UNREGISTER_UI_DISPATCH);
}

esp_err_t event_bus_register_wake_requester(
    event_bus_wake_request_fn request_wake)
{
    assert(request_wake == app_manager_pm_notify_user_activity);
    return _test_result(TEST_EVENT_REGISTER_WAKE_REQUESTER);
}

esp_err_t event_bus_unregister_wake_requester(
    event_bus_wake_request_fn expected_request_wake)
{
    assert(expected_request_wake == app_manager_pm_notify_user_activity);
    return _test_result(TEST_EVENT_UNREGISTER_WAKE_REQUESTER);
}

esp_err_t event_bus_subscribe(event_bus_msg_id_t msg_id, uint32_t sub_type,
                              event_bus_cb_t callback, void *user_data,
                              event_bus_dispatch_context_t context,
                              event_bus_sub_handle_t *out_handle)
{
    if (msg_id == TIME_SERVICE_MSG)
    {
        assert(sub_type == TIME_SERVICE_MSG_SUB_TYPE_QUALITY);
        assert(callback != NULL);
        assert(context == EVENT_BUS_DISPATCH_PUBLISHER);
        assert(out_handle != NULL);
        s_test.time_callback = callback;
        s_test.time_callback_context = user_data;
        *out_handle = 2U;
        return ESP_OK;
    }
    if (msg_id == POWER_SERVICE_MSG)
    {
        assert(sub_type == POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE);
        assert(callback != NULL);
        assert(context == EVENT_BUS_DISPATCH_PUBLISHER);
        assert(out_handle != NULL);
        const esp_err_t result = _test_result(TEST_EVENT_POWER_SUBSCRIBE);
        if (result == ESP_OK)
        {
            s_test.power_callback = callback;
            s_test.power_callback_context = user_data;
            *out_handle = 3U;
        }
        return result;
    }
    assert(msg_id == CONNECTIVITY_MANAGER_MSG);
    assert(sub_type ==
           CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT);
    assert(callback != NULL);
    assert(context == EVENT_BUS_DISPATCH_PUBLISHER);
    assert(out_handle != NULL);
    const esp_err_t result = _test_result(TEST_EVENT_CONNECTIVITY_SUBSCRIBE);
    if (result == ESP_OK)
    {
        s_test.connectivity_callback = callback;
        s_test.connectivity_callback_context = user_data;
        *out_handle = 1U;
    }
    return result;
}

esp_err_t event_bus_unsubscribe_sync(event_bus_sub_handle_t handle,
                                     uint32_t timeout_ms)
{
    if (handle == 2U)
    {
        assert(timeout_ms > 0U);
        s_test.time_callback = NULL;
        s_test.time_callback_context = NULL;
        return ESP_OK;
    }
    if (handle == 3U)
    {
        assert(timeout_ms > 0U);
        return _test_result(TEST_EVENT_POWER_UNSUBSCRIBE);
    }
    assert(handle == 1U);
    assert(timeout_ms > 0U);
    const esp_err_t result = _test_result(
                                 TEST_EVENT_CONNECTIVITY_UNSUBSCRIBE);
    if (result == ESP_OK)
    {
        s_test.connectivity_callback = NULL;
        s_test.connectivity_callback_context = NULL;
    }
    return result;
}

esp_err_t event_bus_unsubscribe(event_bus_sub_handle_t handle)
{
    assert(handle == 1U);
    const esp_err_t result = _test_result(
                                 TEST_EVENT_CONNECTIVITY_UNSUBSCRIBE);
    if (result == ESP_OK)
    {
        s_test.connectivity_callback = NULL;
        s_test.connectivity_callback_context = NULL;
    }
    return result;
}

esp_err_t bsp_init(void)
{
    return _test_result(TEST_EVENT_BSP_INIT);
}

static bool s_fake_display_leased;

esp_err_t bsp_deinit(void)
{
    assert(!s_fake_display_leased);
    return _test_result(TEST_EVENT_BSP_DEINIT);
}

bsp_capabilities_t bsp_get_capabilities(void)
{
    return s_test.capabilities;
}

const bsp_rtc_ops_t *bsp_hal_get_rtc(void)
{
    return &s_rtc_ops;
}

const bsp_screen_ops_t *bsp_hal_get_screen(void)
{
    return &s_screen_ops;
}

const bsp_imu_ops_t *bsp_hal_get_imu(void)
{
    return &s_imu_ops;
}

const bsp_media_ops_t *bsp_hal_get_media(void)
{
    return &s_sd_ops;
}

#if defined(MT_PRODUCT_HAS_CAMERA_APP)
static bool _test_camera_available(void)
{
    return true;
}

static esp_err_t _test_camera_start(void)
{
    return ESP_OK;
}

static esp_err_t _test_camera_stop(void)
{
    return ESP_OK;
}

static esp_err_t _test_camera_acquire_frame(bsp_camera_frame_t *frame,
        uint32_t timeout_ms)
{
    (void)frame;
    (void)timeout_ms;
    return ESP_OK;
}

static esp_err_t _test_camera_release_frame(bsp_camera_frame_t *frame)
{
    (void)frame;
    return ESP_OK;
}

static const bsp_camera_ops_t s_camera_ops =
{
    .is_available = _test_camera_available,
    .start = _test_camera_start,
    .stop = _test_camera_stop,
    .acquire_frame = _test_camera_acquire_frame,
    .release_frame = _test_camera_release_frame,
};

const bsp_camera_ops_t *bsp_hal_get_camera(void)
{
    return s_test.camera_ops_missing ? NULL : &s_camera_ops;
}

esp_err_t camera_service_init(const struct bsp_camera_ops *ops)
{
    assert(ops == &s_camera_ops);
    return _test_result(TEST_EVENT_CAMERA_INIT);
}

esp_err_t camera_service_deinit(void)
{
    return _test_result(TEST_EVENT_CAMERA_DEINIT);
}
#endif

const bsp_display_port_t *bsp_display_get_port(void)
{
    return &s_display_port;
}

esp_err_t bsp_display_acquire(const char *owner, bsp_display_lease_t *lease)
{
    assert(lease != NULL);
    assert(!s_fake_display_leased);
    lease->id = 1U;
    lease->owner = owner;
    s_fake_display_leased = true;
    return ESP_OK;
}

esp_err_t bsp_display_release(const bsp_display_lease_t *lease)
{
    assert(lease != NULL);
    assert(lease->id != 0U);
    s_fake_display_leased = false;
    return ESP_OK;
}

esp_err_t bsp_display_release_and_deinit(const bsp_display_lease_t *lease)
{
    assert(lease != NULL);
    assert(lease->id != 0U);
    s_fake_display_leased = false;
    return _test_result(TEST_EVENT_BSP_DEINIT);
}

bool bsp_display_is_leased(void)
{
    return s_fake_display_leased;
}

esp_err_t time_service_register_rtc_ops(const time_service_rtc_ops_t *ops)
{
    assert(ops != NULL);
    assert(ops->alarm_configure != NULL);
    assert(ops->alarm_disable != NULL);
    assert(ops->alarm_get_status != NULL);
    assert(ops->alarm_clear != NULL);
    assert(ops->alarm_poll_interrupt != NULL);
    return _test_result(TEST_EVENT_TIME_REGISTER_RTC);
}

esp_err_t time_service_init(const time_service_config_t *config)
{
    assert(config != NULL);
    assert(strcmp(config->timezone, "CST-8") == 0);
    assert(strcmp(config->sntp_server, "pool.ntp.org") == 0);
    assert(config->task_priority == 4U);
    return _test_result(TEST_EVENT_TIME_INIT);
}

esp_err_t time_service_deinit(void)
{
    return _test_result(TEST_EVENT_TIME_DEINIT);
}

esp_err_t time_service_set_network_ready(bool ready)
{
    s_test.time_network_ready = ready;
    return _test_result(TEST_EVENT_TIME_NETWORK_READY);
}

esp_err_t chore_service_init(const chore_service_config_t *config)
{
    assert(config != NULL);
    assert(config->task_priority == 4U);
    assert(config->warning_duration_ms == 500U);
    return _test_result(TEST_EVENT_CHORE_INIT);
}

esp_err_t chore_service_deinit(uint32_t timeout_ms)
{
    assert(timeout_ms == CHORE_SERVICE_WAIT_FOREVER);
    return _test_result(TEST_EVENT_CHORE_DEINIT);
}

esp_err_t ble_revoke_journal_begin(void)
{
    s_test.revoke_pending = true;
    return ESP_OK;
}

esp_err_t ble_revoke_journal_pending(bool *pending)
{
    *pending = s_test.revoke_pending;
    return ESP_OK;
}

esp_err_t weather_service_set_phone_location(bool set, int16_t lat, int16_t lon)
{
    assert(!set && lat == 0 && lon == 0);
    return _test_result(TEST_EVENT_PHONE_CLEAR);
}

void ble_runtime_set_weather_location_handler(ble_runtime_weather_location_fn_t handler)
{
    assert(handler == weather_service_set_phone_location);
}

esp_err_t weather_service_init(const weather_service_config_t *config)
{
    assert(config != NULL);
    assert(strcmp(config->server_base_url,
                  "https://weather.example.com") == 0);
    assert(strcmp(config->device_token, "example-device-token") == 0);
    assert(strcmp(config->cache_directory, "/data") == 0);
    assert(config->task_priority == 4U);
    assert(config->current_refresh_seconds == 1200U);
    assert(config->alerts_refresh_seconds == 600U);
    assert(config->hourly_refresh_seconds == 3600U);
    assert(config->daily_refresh_seconds == 14400U);
    assert(config->manual_refresh_min_seconds == 60U);
    assert(!config->allow_private_http);
    return ESP_OK;
}

esp_err_t weather_service_deinit(uint32_t timeout_ms)
{
    assert(timeout_ms == WEATHER_SERVICE_WAIT_FOREVER);
    return ESP_OK;
}

esp_err_t weather_service_set_network_ready(bool ready,
        uint32_t route_generation)
{
    s_test.weather_network_ready = ready;
    s_test.weather_generation = route_generation;
    return ESP_OK;
}

esp_err_t weather_service_notify_time_changed(void)
{
    ++s_test.weather_time_notifications;
    return ESP_OK;
}

esp_err_t app_runtime_pm_build_system_config(system_pm_config_t *config,
        bool system_pm_supported)
{
    assert(config != NULL);
    (void)system_pm_supported;
    memset(config, 0, sizeof(*config));
    return _test_result(TEST_EVENT_PM_BUILD_CONFIG);
}

app_manager_input_ops_t app_runtime_pm_get_input_ops(void)
{
    return (app_manager_input_ops_t)
    {
        0
    };
}

static esp_err_t _test_standby_request(void)
{
    return ESP_OK;
}

static esp_err_t _test_standby_cancel(void)
{
    return ESP_OK;
}

static bool _test_standby_allowed(void)
{
    return true;
}

app_manager_pm_callbacks_t app_runtime_pm_get_callbacks(void)
{
    return (app_manager_pm_callbacks_t)
    {
        0
    };
}

app_manager_standby_ops_t app_runtime_pm_get_standby_ops(void)
{
    return (app_manager_standby_ops_t)
    {
        .request_standby = _test_standby_request,
        .cancel_standby = _test_standby_cancel,
        .is_standby_allowed = _test_standby_allowed,
    };
}

esp_err_t app_runtime_pm_prepare_power(bsp_capabilities_t capabilities)
{
    assert(capabilities == s_test.capabilities);
    return _test_result(TEST_EVENT_PM_PREPARE_POWER);
}

void app_runtime_pm_reset(void)
{
}

static esp_err_t _test_power_request(app_manager_power_action_t action, uint32_t timeout_ms)
{
    assert(action == APP_MANAGER_POWER_RESTART && timeout_ms > 0U);
    ++s_test.restart_requests;
    return ESP_ERR_INVALID_STATE;
}

app_manager_power_ops_t app_runtime_power_get_ops(void)
{
    return (app_manager_power_ops_t)
    {
        .request = _test_power_request,
    };
}

void app_runtime_power_open(bool recorder, bool music, bool sd)
{
    (void)recorder;
    (void)music;
    (void)sd;
}

void app_runtime_power_close(void)
{
}

void app_runtime_pm_close_admission(void)
{
}

void app_runtime_pm_open_admission(void)
{
}

void app_runtime_pm_clear_power(void)
{
}

void app_runtime_pm_set_connectivity_participant(bool enabled)
{
    s_test.connectivity_participant = enabled;
}

void app_runtime_pm_set_camera_participant(bool enabled)
{
    s_test.camera_participant = enabled;
}

void app_runtime_pm_set_imu_participant(bool enabled)
{
    s_test.imu_participant = enabled;
}

void app_runtime_pm_set_audio_participant(bool enabled)
{
    s_test.audio_participant = enabled;
}

void app_runtime_pm_set_battery_participant(bool enabled)
{
    (void)enabled;
}

void app_runtime_pm_set_time_participant(bool enabled)
{
    s_test.time_participant = enabled;
}

void app_runtime_pm_set_weather_participant(bool enabled)
{
    s_test.weather_participant = enabled;
}

void app_runtime_pm_set_file_participant(bool enabled)
{
    s_test.file_participant = enabled;
}

void app_runtime_pm_detach_bsp(void)
{
}

esp_err_t system_pm_init(const system_pm_config_t *config)
{
    assert(config != NULL);
    assert(config->task_priority == 5U);
    return _test_result(TEST_EVENT_SYSTEM_PM_INIT);
}

esp_err_t system_pm_deinit(void)
{
    return _test_result(TEST_EVENT_SYSTEM_PM_DEINIT);
}

esp_err_t system_pm_cancel_standby(void)
{
    return _test_result(TEST_EVENT_SYSTEM_PM_CANCEL);
}

esp_err_t app_manager_init(const struct app_manager_config *config)
{
    assert(config != NULL);
    const app_manager_config_t *app_config = config;
    s_test.battery_ops = app_config->battery_ops;
    assert(app_config->max_resident_apps == 4U);
    assert(app_config->resident_policy ==
           APP_MANAGER_RESIDENT_EVICT_OLDEST_BACKGROUND);
    assert(app_config->app_forward_transition.effect ==
           APP_MANAGER_TRANSITION_FADE);
    assert(app_config->app_back_transition.effect ==
           APP_MANAGER_TRANSITION_FADE);
    assert(app_config->page_forward_transition.effect ==
           APP_MANAGER_TRANSITION_PUSH_LEFT);
    assert(app_config->page_back_transition.effect ==
           APP_MANAGER_TRANSITION_PUSH_RIGHT);
    assert(app_config->app_forward_transition.duration_ms ==
           APP_MANAGER_TRANSITION_DEFAULT_DURATION_MS);
    assert(app_config->control_task_priority == 5U);
    assert(app_config->resource_file_count == 1U);
    assert(app_config->resource_checksum == 0x4303U);
    assert(app_config->image_resources == NULL);
    assert(app_config->image_resource_count == 0U);
    assert(app_config->image_resource_count == 0U);
    assert(app_config->device_info.ai_key == (MT_PRODUCT_AI_KEY != 0));
    assert(app_config->device_info.internal_storage == (MT_PRODUCT_INTERNAL_STORAGE != 0));
    if (MT_PRODUCT_INTERNAL_STORAGE)
    {
        assert(app_config->standby_supported);
        assert(app_config->device_info.ai_key);
    }
    assert(app_config->standby_supported == (MT_PRODUCT_SYSTEM_PM_SUPPORTED != 0));
    assert((app_config->standby_ops.request_standby != NULL) == app_config->standby_supported);
    assert((app_config->standby_ops.cancel_standby != NULL) == app_config->standby_supported);
    return _test_result(TEST_EVENT_APP_MANAGER_INIT);
}

esp_err_t app_manager_deinit(void)
{
    return _test_result(TEST_EVENT_APP_MANAGER_DEINIT);
}

esp_err_t app_manager_get_ui_dispatch_fn(app_manager_ui_dispatch_fn *output)
{
    esp_err_t result = _test_result(TEST_EVENT_GET_UI_DISPATCH);
    if (result == ESP_OK)
    {
        *output = _test_ui_dispatch;
    }
    return result;
}

esp_err_t app_manager_pm_notify_user_activity(void)
{
    return ESP_OK;
}

int app_manager_builtin_discover(void)
{
    _test_record(TEST_EVENT_BUILTIN_DISCOVER);
    return (int)(sizeof(s_required_apps) / sizeof(s_required_apps[0]));
}

const app_manager_app_desc_t *app_manager_builtin_list_open(void)
{
    return s_test.required_apps_present ? &s_required_apps[0] : NULL;
}

bool app_manager_builtin_has_app(const char *app_id)
{
    if (!s_test.required_apps_present || app_id == NULL)
    {
        return false;
    }
    for (size_t index = 0U;
            index < sizeof(s_required_apps) / sizeof(s_required_apps[0]);
            ++index)
    {
        if (s_required_apps[index].id != NULL &&
                strcmp(s_required_apps[index].id, app_id) == 0)
        {
            return true;
        }
    }
    return false;
}

const app_manager_app_desc_t *app_manager_builtin_list_get_next(
    const app_manager_app_desc_t *previous)
{
    const app_manager_app_desc_t *next = previous + 1;
    const app_manager_app_desc_t *limit =
        &s_required_apps[sizeof(s_required_apps) / sizeof(s_required_apps[0])];
    return next < limit ? next : NULL;
}

esp_err_t app_manager_navigate(const app_manager_nav_request_t *request,
                               uint32_t timeout_ms)
{
    assert(request != NULL);
    assert(request->operation == (g_host_onboarding_pending ?
                                  APP_MANAGER_NAV_OP_START_EXCLUSIVE : APP_MANAGER_NAV_OP_RUN));
    assert(strcmp(request->app_id, g_host_onboarding_pending ?
                  APP_MANAGER_ID_SETUP : APP_MANAGER_ID_HOME) == 0);
    assert(request->transition.effect == APP_MANAGER_TRANSITION_NONE);
    assert(timeout_ms == UINT32_MAX);
    return _test_result(TEST_EVENT_APP_NAVIGATE);
}

esp_err_t app_manager_display_commit_initial(void)
{
    esp_err_t result = _test_result(TEST_EVENT_DISPLAY_COMMIT);
    if (result == ESP_OK)
    {
        result = _test_result(TEST_EVENT_SCREEN_COMMIT);
    }
    return result;
}

esp_err_t app_manager_startup_commit(void)
{
    return _test_result(TEST_EVENT_STARTUP_COMMIT);
}

void app_manager_haptics_play(app_manager_haptic_t effect)
{
    assert(effect == APP_MANAGER_HAPTIC_ALERT);
}

bool power_service_haptic_busy(void)
{
    return false;
}

esp_err_t power_service_haptic_request(power_haptic_t effect, uint8_t strength)
{
    assert(effect <= POWER_HAPTIC_ALERT && strength <= 3U);
    return ESP_OK;
}

esp_err_t battery_service_init(void)
{
    return ESP_OK;
}

esp_err_t battery_service_deinit(void)
{
    return ESP_OK;
}

esp_err_t battery_service_reset_preferences(void)
{
    return ESP_OK;
}

void battery_service_observe(const power_service_snapshot_t *sample)
{
    (void)sample;
}

void battery_service_foreground(const char *app_id)
{
    (void)app_id;
}

void battery_service_time_changed(void)
{
}

esp_err_t battery_service_status(battery_status_t *status)
{
    *status = (battery_status_t)
    {
        0
    };
    return ESP_OK;
}

void battery_service_ack(battery_alert_t alert)
{
    (void)alert;
}

esp_err_t power_service_get_gauge(power_gauge_snapshot_t *gauge)
{
    *gauge = (power_gauge_snapshot_t)
    {
        .supported = true,
        .values = {[POWER_GAUGE_FULL_MIN] = 41},
        .valid_mask = 1U << POWER_GAUGE_FULL_MIN,
    };
    return ESP_OK;
}

esp_err_t power_service_init(const power_service_config_t *config)
{
    assert(config != NULL);
    assert(config->observe == battery_service_observe);
    assert(config->poll_interval_ms == 5000U);
    assert(config->irq_poll_interval_ms == 100U);
    assert(config->task_priority == 4U);
    return _test_result(TEST_EVENT_POWER_INIT);
}

esp_err_t power_service_deinit(void)
{
    return _test_result(TEST_EVENT_POWER_DEINIT);
}

esp_err_t power_service_get_snapshot(power_service_snapshot_t *snapshot)
{
    if (snapshot == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    memset(snapshot, 0, sizeof(*snapshot));
    if (!s_test.power_snapshot_valid)
    {
        return ESP_ERR_INVALID_STATE;
    }
    snapshot->info = s_test.power_info;
    snapshot->valid = true;
    return ESP_OK;
}

esp_err_t app_manager_charging_update(
    const app_manager_charging_info_t *info)
{
    assert(info != NULL);
    s_test.charging_info = *info;
    s_test.charging_update_count++;
    return ESP_OK;
}

esp_err_t imu_service_register_imu_ops(const imu_service_imu_ops_t *ops)
{
    assert(ops != NULL);
    assert(ops->is_available != NULL);
    assert(ops->configure != NULL);
    assert(ops->read != NULL);
    assert(ops->set_enabled != NULL);
    assert(ops->poll_interrupt != NULL);
    const esp_err_t result = _test_result(TEST_EVENT_IMU_REGISTER);
    if (result == ESP_OK)
    {
        s_test.imu_ops = *ops;
    }
    return result;
}

esp_err_t imu_service_init(const imu_service_config_t *config)
{
    assert(config != NULL);
    assert(config->sample_rate_hz == 100U);
    assert(config->task_priority == 6U);
    esp_err_t result = _test_result(TEST_EVENT_IMU_INIT);
    if (result == ESP_OK && s_test.imu_ops.configure != NULL)
    {
        result = s_test.imu_ops.configure(config->sample_rate_hz);
    }
    return result;
}

esp_err_t imu_service_deinit(void)
{
    esp_err_t result = _test_result(TEST_EVENT_IMU_DEINIT);
    if (result == ESP_OK && s_test.imu_ops.set_enabled != NULL)
    {
        result = s_test.imu_ops.set_enabled(false);
    }
    return result;
}

esp_err_t audio_service_init(const audio_service_init_config_t *config)
{
    assert(config != NULL);
    assert(config->stream.sample_rate_hz == 16000U);
    assert(config->stream.bits_per_sample == 16U);
    assert(config->stream.channels == 2U);
    assert(config->stream.mclk_multiple == 384U);
    /* Product config runs the codec at unity: 0..100 maps to -50..0 dB. */
    assert(config->volume_percent == 100U);
    assert(!config->muted);
    assert(config->pa_enabled);
    return _test_result(TEST_EVENT_AUDIO_INIT);
}

esp_err_t audio_service_deinit(void)
{
    return _test_result(TEST_EVENT_AUDIO_DEINIT);
}

esp_err_t audio_service_get_volume(uint8_t *percent)
{
    assert(percent != NULL);
    *percent = 60U;
    return ESP_OK;
}

esp_err_t audio_service_set_volume(uint8_t percent)
{
    assert(percent <= 100U);
    return ESP_OK;
}

esp_err_t audio_service_set_volume_persisted(uint8_t percent)
{
    assert(percent <= 100U);
    return ESP_OK;
}

esp_err_t audio_service_get_mute(bool *muted)
{
    *muted = false;
    return ESP_OK;
}

esp_err_t audio_service_set_mute(bool muted)
{
    (void)muted;
    return ESP_OK;
}

esp_err_t audio_service_restore_volume(void)
{
    return ESP_OK;
}

esp_err_t audio_service_reset_persisted_state(void)
{
    return _test_result(TEST_EVENT_AUDIO_RESET_PERSISTED_STATE);
}

esp_err_t music_service_reset_persisted_state(void)
{
    assert(s_test.factory_reset_marker_durable);
    return _test_result(TEST_EVENT_MUSIC_RESET_PERSISTED_STATE);
}

esp_err_t sd_storage_service_register_mount_ops(
    const sd_storage_service_mount_ops_t *ops)
{
    assert(ops != NULL);
    assert(ops->context == &s_sd_ops);
    assert(ops->mount != NULL);
    assert(ops->unmount != NULL);
    assert(ops->is_mounted != NULL);
    esp_err_t result = _test_result(TEST_EVENT_SD_REGISTER);
    if (result == ESP_OK)
    {
        s_test.sd_mount_ops = *ops;
    }
    return result;
}

esp_err_t sd_storage_service_init(const sd_storage_service_config_t *config)
{
    assert(config != NULL);
    assert(strcmp(config->mount_path, _test_sd_mount_point()) == 0);
    assert(config->max_files == 5);
    assert(config->allocation_unit_size == 16U * 1024U);
    return _test_result(TEST_EVENT_SD_INIT);
}

esp_err_t sd_storage_service_deinit(void)
{
    return _test_result(TEST_EVENT_SD_DEINIT);
}

esp_err_t network_runtime_init(void)
{
    return _test_result(TEST_EVENT_NETWORK_INIT);
}

bool network_runtime_is_ready(void)
{
    return s_test.network_ready;
}

network_runtime_status_t network_runtime_get_status(void)
{
    return (network_runtime_status_t)
    {
        .ready = s_test.network_ready,
    };
}

esp_err_t connectivity_manager_init(
    const connectivity_manager_config_t *config)
{
    assert(config != NULL);
    assert(config->task_priority == 4U);
    assert(config->wifi_task_priority == 4U);
    return _test_result(TEST_EVENT_CONNECTIVITY_INIT);
}

esp_err_t connectivity_manager_clear_persisted_profile(void)
{
    return _test_result(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE);
}

esp_err_t connectivity_manager_deinit(uint32_t timeout_ms)
{
    assert(timeout_ms == CONNECTIVITY_MANAGER_WAIT_FOREVER);
    return _test_result(TEST_EVENT_CONNECTIVITY_DEINIT);
}

esp_err_t connectivity_manager_request_wifi_disable(
    connectivity_manager_operation_id_t *out_operation_id)
{
    assert(out_operation_id != NULL);
    *out_operation_id = 1U;
    return ESP_OK;
}

esp_err_t connectivity_manager_request_wifi_power_on(
    connectivity_manager_operation_id_t *out_operation_id)
{
    assert(out_operation_id != NULL);
    *out_operation_id = 1U;
    return ESP_OK;
}

esp_err_t connectivity_manager_request_wifi_enable(
    connectivity_manager_operation_id_t *out_operation_id)
{
    assert(out_operation_id != NULL);
    *out_operation_id = 1U;
    return ESP_OK;
}

esp_err_t connectivity_manager_request_scan(
    connectivity_manager_operation_id_t *out_operation_id)
{
    assert(out_operation_id != NULL);
    *out_operation_id = 1U;
    return ESP_OK;
}

esp_err_t connectivity_manager_get_status(
    connectivity_manager_status_snapshot_t *snapshot)
{
    assert(snapshot != NULL);
    const esp_err_t result = _test_result(
                                 TEST_EVENT_CONNECTIVITY_GET_STATUS);
    if (result == ESP_OK)
    {
        memset(snapshot, 0, sizeof(*snapshot));
        snapshot->state = s_test.connectivity_state;
        snapshot->ipv4_address = s_test.connectivity_state ==
                                 CONNECTIVITY_MANAGER_STATE_IP_READY ?
                                 UINT32_C(0x0102a8c0) : 0U;
        snapshot->available = true;
        snapshot->radio_available = true;
    }
    return result;
}

static const ble_runtime_host_port_t s_test_runtime_port =
{
    .init = NULL,
    .start = NULL,
    .stop = NULL,
    .deinit = NULL,
};

const ble_runtime_host_port_t *ble_runtime_port_get(void)
{
    return &s_test_runtime_port;
}

static void (*s_file_activity)(bool);

bsp_display_metrics_t bsp_display_get_metrics(void)
{
    return (bsp_display_metrics_t)
    {
        .width = 368, .height = 448
    };
}

esp_err_t home_wallpaper_get(bool *active, char filename[HOME_WALLPAPER_BYTES])
{
    *active = false;
    filename[0] = 0;
    return ESP_OK;
}

esp_err_t home_wallpaper_set(const char *filename, uint32_t generation, uint32_t revision,
                             uint16_t width, uint16_t height)
{
    assert(filename && width == 368 && height == 448);
    assert(!filename[0] || (generation && revision));
    return ESP_OK;
}

esp_err_t device_link_file_register(const device_link_file_config_t *config)
{
    assert(host_file_service_is_initialized());
    assert((config != NULL) != s_test.file_handler_registered);
    assert(!config || (config->wallpaper_info && config->wallpaper_apply));
    s_test.file_handler_registered = config != NULL;
    s_file_activity = config ? config->activity : NULL;
    return ESP_OK;
}

esp_err_t file_service_get_snapshot(file_service_snapshot_t *snapshot)
{
    assert(host_file_service_is_initialized());
    *snapshot = (file_service_snapshot_t)
    {
        .volume = FILE_SERVICE_VOLUME_READY,
        .generation = 1,
    };
    return ESP_OK;
}

esp_err_t file_service_request_storage(file_service_storage_action_t action,
                                       uint32_t generation, file_service_result_t *result)
{
    assert(action == FILE_SERVICE_STORAGE_REFRESH_SPACE && generation == 1);
    assert(result == NULL);
    return ESP_OK;
}

static void (*s_phone)(bool, bool);
static void (*s_sync)(uint64_t);
static uint8_t s_route;
static uint64_t s_phone_utc;
static bool s_early_sharing;

#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
static void (*s_diagnostic)(uint8_t, uint32_t);
static unsigned s_probes;

esp_err_t music_service_diagnostic(uint32_t kbps)
{
    (void)kbps;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t time_service_get_last_rtc_error(void)
{
    return ESP_OK;
}

void network_http_diagnostic_stop(void)
{
    assert(s_phone);
    s_probes |= 32U;
}

bool network_http_diagnostic(uint8_t id, uint32_t param)
{
    assert(id == 1U && param == 2U);
    s_probes |= 1U;
    return true;
}

esp_err_t weather_service_request_refresh(void)
{
    s_probes |= 2U;
    return ESP_OK;
}

esp_err_t weather_service_get_status(weather_service_status_snapshot_t *status)
{
    (void)status;
    s_probes |= 4U;
    return ESP_OK;
}

esp_err_t music_service_get_status(music_service_status_t *status)
{
    (void)status;
    s_probes |= 8U;
    return ESP_OK;
}

esp_err_t connectivity_manager_resume(uint32_t timeout_ms)
{
    assert(timeout_ms > 0);
    s_probes |= 16U;
    return ESP_OK;
}
#endif

esp_err_t dln_start(void (*state)(bool, bool), void (*sync_time)(uint64_t),
                    void (*diagnostic)(uint8_t, uint32_t))
{
    assert(!s_phone);
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    assert(diagnostic);
    s_diagnostic = diagnostic;
    s_probes = 0U;
#else
    assert(!diagnostic);
#endif
    s_phone = state;
    s_sync = sync_time;
    s_phone_utc = 0U;
    return ESP_OK;
}

void dln_set_route(uint8_t route)
{
    s_route = route;
}

void dln_stop(void)
{
    assert(s_phone && !s_test.device_link_participant);
    s_phone = NULL;
    s_sync = NULL;
}

esp_err_t time_service_set_phone_utc(uint64_t epoch_ms)
{
    s_phone_utc = epoch_ms;
    return ESP_OK;
}

bool app_manager_screen_is_suspended(void)
{
    return false;
}

bool app_page_is_actived(const char *app_id, const char *page_id)
{
    (void)app_id;
    (void)page_id;
    return false;
}

const char *app_manager_get_active_app_id(void)
{
    return APP_MANAGER_ID_HOME;
}

esp_err_t device_link_service_init(
    const device_link_service_config_t *config)
{
    assert(config != NULL);
    assert(s_test.file_handler_registered == host_file_service_is_initialized());
    assert(s_phone && s_sync);
    if (s_early_sharing)
    {
        s_phone(true, false);
        s_sync(UINT64_C(1760000000000));
        assert(s_phone_utc == 0U);
    }
    assert(config->runtime_port == &s_test_runtime_port);
    assert(config->task_priority == 4U);
    assert(config->window_ms == 120000U);
    assert(config->firmware_major == 0U);
    assert(config->firmware_minor == 1U);
    assert(config->firmware_patch == 0U);
    assert(config->startup_mode ==
           (s_test.factory_reset_marker_durable ?
            DEVICE_LINK_SERVICE_STARTUP_FACTORY_RESET_GATED :
            DEVICE_LINK_SERVICE_STARTUP_NORMAL));
    s_test.device_link_started_gated = config->startup_mode ==
                                       DEVICE_LINK_SERVICE_STARTUP_FACTORY_RESET_GATED;
    return _test_result(TEST_EVENT_BLE_INIT);
}

esp_err_t device_link_service_get_status(
    device_link_service_status_t *status)
{
    assert(status != NULL);
    memset(status, 0, sizeof(*status));
    return ESP_OK;
}

esp_err_t device_link_service_set_enabled(bool enabled, uint32_t timeout_ms)
{
    assert(!enabled);
    assert(timeout_ms == 0U);
    return ESP_OK;
}

esp_err_t device_link_service_release_startup_gate(void)
{
    assert(s_test.device_link_started_gated);
    assert(!s_test.factory_reset_marker_durable);
    _test_record(TEST_EVENT_DEVICE_LINK_RELEASE_GATE);
    return ESP_OK;
}

esp_err_t device_link_service_deinit(uint32_t timeout_ms)
{
    assert(timeout_ms == DEVICE_LINK_SERVICE_WAIT_FOREVER);
    return _test_result(TEST_EVENT_BLE_DEINIT);
}

void app_runtime_pm_set_device_link_participant(bool enabled)
{
    s_test.device_link_participant = enabled;
}

esp_err_t factory_reset_service_init(
    const factory_reset_service_config_t *config)
{
    assert(config != NULL);
    assert(config->restart != NULL);
    s_test.reset_config = *config;
    return _test_result(TEST_EVENT_FACTORY_RESET_INIT);
}

esp_err_t factory_reset_service_deinit(void)
{
    return _test_result(TEST_EVENT_FACTORY_RESET_DEINIT);
}

esp_err_t factory_reset_service_recovery_pending(bool *pending)
{
    assert(pending != NULL);
    const esp_err_t result = _test_result(
                                 TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING);

    if (result == ESP_OK)
    {
        *pending = s_test.factory_reset_marker_durable;
    }
    return result;
}

esp_err_t factory_reset_service_complete_recovery(void)
{
    assert(s_test.factory_reset_marker_durable);
    const esp_err_t result = _test_result(TEST_EVENT_FACTORY_RESET_COMPLETE);

    if (result == ESP_OK)
    {
        s_test.factory_reset_marker_durable = false;
    }
    return result;
}

static void _test_successful_lifecycle(void)
{
    static const test_event_t expected[] =
    {
        TEST_EVENT_LOG_INIT,
        TEST_EVENT_NV_INIT,
        TEST_EVENT_FACTORY_RESET_INIT,
        TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING,
        TEST_EVENT_FS_INIT,
        TEST_EVENT_APP_STORAGE_INIT,
        TEST_EVENT_EVENT_BUS_INIT,
        TEST_EVENT_BLE_INIT,
        TEST_EVENT_BSP_INIT,
#if !MT_PRODUCT_INTERNAL_STORAGE
        TEST_EVENT_TIME_REGISTER_RTC,
#endif
        TEST_EVENT_TIME_INIT,
        TEST_EVENT_CHORE_INIT,
        TEST_EVENT_PM_BUILD_CONFIG,
        TEST_EVENT_SYSTEM_PM_INIT,
        TEST_EVENT_APP_MANAGER_INIT,
        TEST_EVENT_GET_UI_DISPATCH,
        TEST_EVENT_REGISTER_UI_DISPATCH,
        TEST_EVENT_REGISTER_WAKE_REQUESTER,
        TEST_EVENT_PM_PREPARE_POWER,
        TEST_EVENT_POWER_INIT,
        TEST_EVENT_IMU_REGISTER,
        TEST_EVENT_IMU_INIT,
        TEST_EVENT_AUDIO_INIT,
        TEST_EVENT_SD_REGISTER,
        TEST_EVENT_SD_INIT,
        TEST_EVENT_NETWORK_INIT,
        TEST_EVENT_CONNECTIVITY_INIT,
        TEST_EVENT_CONNECTIVITY_SUBSCRIBE,
        TEST_EVENT_CONNECTIVITY_GET_STATUS,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_BUILTIN_DISCOVER,
        TEST_EVENT_APP_NAVIGATE,
        TEST_EVENT_DISPLAY_COMMIT,
        TEST_EVENT_SCREEN_COMMIT,
        TEST_EVENT_STARTUP_COMMIT,
        TEST_EVENT_POWER_SUBSCRIBE,
        TEST_EVENT_CONNECTIVITY_GET_STATUS,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_POWER_UNSUBSCRIBE,
        TEST_EVENT_UNREGISTER_WAKE_REQUESTER,
        TEST_EVENT_APP_MANAGER_DEINIT,
        TEST_EVENT_ABANDON_PENDING_UI,
        TEST_EVENT_UNREGISTER_UI_DISPATCH,
        TEST_EVENT_SYSTEM_PM_CANCEL,
        TEST_EVENT_SYSTEM_PM_DEINIT,
        TEST_EVENT_BLE_DEINIT,
        TEST_EVENT_CONNECTIVITY_DEINIT,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_CONNECTIVITY_UNSUBSCRIBE,
        TEST_EVENT_SD_DEINIT,
        TEST_EVENT_AUDIO_DEINIT,
        TEST_EVENT_IMU_DEINIT,
        TEST_EVENT_POWER_DEINIT,
        TEST_EVENT_CHORE_DEINIT,
        TEST_EVENT_TIME_DEINIT,
        TEST_EVENT_BSP_DEINIT,
        TEST_EVENT_APP_STORAGE_DEINIT,
        TEST_EVENT_FS_DEINIT,
        TEST_EVENT_FACTORY_RESET_DEINIT,
        TEST_EVENT_NV_DEINIT,
    };

    _test_reset();
    const esp_err_t start_result = app_runtime_start();
    assert(start_result == ESP_OK);
    assert(app_runtime_is_running());
    assert(!_test_event_seen(TEST_EVENT_MUSIC_RESET_PERSISTED_STATE));
    assert(s_test.connectivity_participant);
    assert(s_test.device_link_participant);
    assert(s_test.imu_participant);
    assert(s_test.audio_participant);
    assert(s_test.time_participant);
    assert(s_test.weather_participant);
    assert(s_test.time_network_ready);
    assert(s_test.weather_network_ready);
    assert(s_test.weather_generation == network_service_get_status().generation);
    assert(s_test.imu_sample_rate_hz == 100U);
    assert(s_test.connectivity_callback != NULL);
    connectivity_manager_status_snapshot_t status =
    {
        .state = CONNECTIVITY_MANAGER_STATE_IDLE,
    };
    s_test.connectivity_callback(
        CONNECTIVITY_MANAGER_MSG,
        CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
        &status, sizeof(status), s_test.connectivity_callback_context);
    assert(!s_test.time_network_ready);
    assert(!s_test.weather_network_ready);
    s_phone(true, true);
    assert(s_route == NETWORK_ROUTE_PHONE && s_test.weather_network_ready);
#if CONFIG_BT_NIMBLE_L2CAP_COC_MAX_NUM < 2 && CONFIG_BT_BLE_L2CAP_COC_MAX_CHAN < 2
    assert(s_file_activity);
    s_file_activity(true);
    assert(!s_test.weather_network_ready && s_route == NETWORK_ROUTE_PHONE);
    s_file_activity(false);
    assert(s_test.weather_network_ready);
#endif
    assert(!s_test.time_network_ready);
    s_sync(UINT64_C(1760000000000));
    assert(s_phone_utc == UINT64_C(1760000000000));
    status.state = CONNECTIVITY_MANAGER_STATE_IP_READY;
    status.ipv4_address = UINT32_C(0x0102a8c0);
    s_test.connectivity_callback(
        CONNECTIVITY_MANAGER_MSG,
        CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
        &status, sizeof(status), s_test.connectivity_callback_context);
    assert(s_test.time_network_ready);
    assert(s_route == NETWORK_ROUTE_WIFI && s_test.weather_network_ready);
    s_sync(UINT64_C(1760000010000));
    assert(s_phone_utc == UINT64_C(1760000000000));
    status.ipv4_address = 0U;
    s_test.connectivity_callback(
        CONNECTIVITY_MANAGER_MSG,
        CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
        &status, sizeof(status), s_test.connectivity_callback_context);
    assert(s_route == NETWORK_ROUTE_PHONE && s_phone_utc == UINT64_C(1760000010000));
    status.ipv4_address = UINT32_C(0x0102a8c0);
    status.state = CONNECTIVITY_MANAGER_STATE_SCANNING;
    s_test.connectivity_callback(
        CONNECTIVITY_MANAGER_MSG,
        CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
        &status, sizeof(status), s_test.connectivity_callback_context);
    assert(s_test.time_network_ready);
    size_t event_count = s_test.event_count;
    assert(app_runtime_start() == ESP_OK);
    assert(s_test.event_count == event_count);
    assert(s_test.restart_requests == 0U);
    s_test.reset_config.restart(s_test.reset_config.restart_context);
    assert(s_test.restart_requests == 1U && app_runtime_is_running());
    assert(app_runtime_stop() == ESP_OK);
    assert(!app_runtime_is_running());
    assert(!s_test.connectivity_participant);
    assert(!s_test.device_link_participant);
    assert(!s_test.imu_participant);
    assert(!s_test.audio_participant);
    assert(!s_test.time_participant);
    assert(!s_test.weather_participant);
    assert(!s_test.time_network_ready);
    _test_expect_events(expected, sizeof(expected) / sizeof(expected[0]));
    event_count = s_test.event_count;
    assert(app_runtime_stop() == ESP_OK);
    assert(s_test.event_count == event_count);
}

static void _test_charging_boot_snapshot(void)
{
    _test_reset();
    s_test.power_snapshot_valid = true;
    s_test.power_info =
        (power_info_t)
    {
        .battery_voltage_mv = 4020,
        .battery_percent = 42,
        .is_charging = true,
        .is_vbus_connected = true,
    };
    assert(app_runtime_start() == ESP_OK);
    assert(s_test.charging_update_count == 1U);
    assert(s_test.charging_info.valid);
    assert(s_test.charging_info.is_charging);
    assert(s_test.charging_info.battery_percent == 42);
    assert(s_test.battery_ops.peek().full_minutes == 41);

    /* Exercise the production event-bus callback, not only the one-shot
     * startup snapshot read. */
    assert(s_test.power_callback != NULL);
    power_service_snapshot_t snapshot =
    {
        .info = s_test.power_info,
        .valid = true,
    };
    s_test.power_callback(POWER_SERVICE_MSG,
                          POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE,
                          &snapshot, sizeof(snapshot),
                          s_test.power_callback_context);
    assert(s_test.charging_update_count == 2U);
    assert(s_test.charging_info.is_charging);
    assert(s_test.charging_info.battery_percent == 42);
    assert(s_test.battery_ops.peek().full_minutes == 41);

    snapshot.valid = false;
    s_test.power_callback(POWER_SERVICE_MSG,
                          POWER_SERVICE_MSG_SUB_TYPE_SNAPSHOT_UPDATE,
                          &snapshot, sizeof(snapshot),
                          s_test.power_callback_context);
    assert(s_test.charging_update_count == 2U);
    assert(app_runtime_stop() == ESP_OK);
}

static void _test_onboarding_start_order(void)
{
    _test_reset();
    host_onboarding_set_pending(true);
    assert(app_runtime_start() == ESP_OK);
    const size_t connectivity_index =
        _test_event_index(TEST_EVENT_CONNECTIVITY_INIT);
    const size_t navigate_index = _test_event_index(TEST_EVENT_APP_NAVIGATE);
    assert(connectivity_index < navigate_index);
    assert(app_runtime_stop() == ESP_OK);
    host_onboarding_set_pending(false);
}

static void _test_fatal_start_failures(void)
{
    static const test_event_t fatal_events[] =
    {
        TEST_EVENT_LOG_INIT,
        TEST_EVENT_NV_INIT,
        TEST_EVENT_FACTORY_RESET_INIT,
        TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING,
        TEST_EVENT_FS_INIT,
        TEST_EVENT_APP_STORAGE_INIT,
        TEST_EVENT_EVENT_BUS_INIT,
        TEST_EVENT_BLE_INIT,
        TEST_EVENT_BSP_INIT,
#if !MT_PRODUCT_INTERNAL_STORAGE
        TEST_EVENT_TIME_REGISTER_RTC,
#endif
        TEST_EVENT_TIME_INIT,
        TEST_EVENT_CHORE_INIT,
        TEST_EVENT_PM_BUILD_CONFIG,
        TEST_EVENT_SYSTEM_PM_INIT,
        TEST_EVENT_APP_MANAGER_INIT,
        TEST_EVENT_GET_UI_DISPATCH,
        TEST_EVENT_REGISTER_UI_DISPATCH,
        TEST_EVENT_REGISTER_WAKE_REQUESTER,
        TEST_EVENT_PM_PREPARE_POWER,
        TEST_EVENT_POWER_INIT,
        TEST_EVENT_IMU_REGISTER,
        TEST_EVENT_SD_REGISTER,
        TEST_EVENT_CONNECTIVITY_SUBSCRIBE,
        TEST_EVENT_CONNECTIVITY_GET_STATUS,
        TEST_EVENT_APP_NAVIGATE,
        TEST_EVENT_DISPLAY_COMMIT,
        TEST_EVENT_SCREEN_COMMIT,
        TEST_EVENT_STARTUP_COMMIT,
    };

    for (size_t index = 0;
            index < sizeof(fatal_events) / sizeof(fatal_events[0]); ++index)
    {
        _test_reset();
        s_test.failure_event = fatal_events[index];
        assert(app_runtime_start() == ESP_FAIL);
        assert(!app_runtime_is_running());
        size_t event_count = s_test.event_count;
        assert(app_runtime_stop() == ESP_OK);
        assert(s_test.event_count == event_count);
    }
}

static void _test_factory_reset_recovery_order(void)
{
    _test_reset();
    s_test.factory_reset_marker_durable = true;
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(_test_event_seen(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE));
    assert(_test_event_seen(TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE));
    assert(_test_event_seen(TEST_EVENT_APPS_RESET_PERSISTED_STATE));
    assert(_test_event_seen(TEST_EVENT_FS_WIPE_DATA));
    assert(_test_event_seen(TEST_EVENT_FACTORY_RESET_COMPLETE));
    assert(_test_event_seen(TEST_EVENT_DEVICE_LINK_RELEASE_GATE));
    assert(_test_event_index(TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING) <
           _test_event_index(TEST_EVENT_PHONE_CLEAR));
    assert(_test_event_index(TEST_EVENT_PHONE_CLEAR) <
           _test_event_index(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE));
    assert(_test_event_index(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE) <
           _test_event_index(TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE));
    assert(_test_event_index(TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE) <
           _test_event_index(TEST_EVENT_APPS_RESET_PERSISTED_STATE));
    assert(_test_event_index(TEST_EVENT_APPS_RESET_PERSISTED_STATE) <
           _test_event_index(TEST_EVENT_AUDIO_RESET_PERSISTED_STATE));
    assert(_test_event_index(TEST_EVENT_AUDIO_RESET_PERSISTED_STATE) <
           _test_event_index(TEST_EVENT_MUSIC_RESET_PERSISTED_STATE));
    assert(_test_event_index(TEST_EVENT_MUSIC_RESET_PERSISTED_STATE) <
           _test_event_index(TEST_EVENT_FS_INIT));
    assert(_test_event_index(TEST_EVENT_FS_INIT) <
           _test_event_index(TEST_EVENT_FS_WIPE_DATA));
    assert(_test_event_index(TEST_EVENT_FS_WIPE_DATA) <
           _test_event_index(TEST_EVENT_APP_STORAGE_INIT));
    assert(_test_event_index(TEST_EVENT_APP_STORAGE_INIT) <
           _test_event_index(TEST_EVENT_BLE_INIT));
    assert(_test_event_index(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE) <
           _test_event_index(TEST_EVENT_BLE_INIT));
    assert(_test_event_index(TEST_EVENT_BLE_INIT) <
           _test_event_index(TEST_EVENT_FACTORY_RESET_COMPLETE));
    assert(_test_event_index(TEST_EVENT_FACTORY_RESET_COMPLETE) <
           _test_event_index(TEST_EVENT_DEVICE_LINK_RELEASE_GATE));
    assert(_test_event_index(TEST_EVENT_DEVICE_LINK_RELEASE_GATE) <
           _test_event_index(TEST_EVENT_BSP_INIT));
    assert(_test_event_index(TEST_EVENT_BSP_INIT) <
           _test_event_index(TEST_EVENT_NETWORK_INIT));
    assert(!s_test.factory_reset_marker_durable);
    assert(app_runtime_stop() == ESP_OK);

    static const test_event_t fail_closed_boundaries[] =
    {
        TEST_EVENT_FACTORY_RESET_INIT,
        TEST_EVENT_FACTORY_RESET_RECOVERY_PENDING,
        TEST_EVENT_PHONE_CLEAR,
        TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE,
        TEST_EVENT_APP_MANAGER_RESET_PERSISTED_STATE,
        TEST_EVENT_APPS_RESET_PERSISTED_STATE,
        TEST_EVENT_AUDIO_RESET_PERSISTED_STATE,
        TEST_EVENT_MUSIC_RESET_PERSISTED_STATE,
        TEST_EVENT_FS_WIPE_DATA,
        TEST_EVENT_BLE_INIT,
        TEST_EVENT_FACTORY_RESET_COMPLETE,
    };

    for (size_t index = 0;
            index < sizeof(fail_closed_boundaries) /
            sizeof(fail_closed_boundaries[0]); ++index)
    {
        _test_reset();
        s_test.factory_reset_marker_durable = true;
        s_test.failure_event = fail_closed_boundaries[index];
        assert(app_runtime_start() == ESP_FAIL);
        assert(!app_runtime_is_running());
        assert(!_test_event_seen(TEST_EVENT_BSP_INIT));
        assert(!_test_event_seen(TEST_EVENT_NETWORK_INIT));
        assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_INIT));
        if (s_test.failure_event != TEST_EVENT_BLE_INIT &&
                s_test.failure_event != TEST_EVENT_FACTORY_RESET_COMPLETE)
        {
            assert(!_test_event_seen(TEST_EVENT_BLE_INIT));
            if (s_test.failure_event != TEST_EVENT_FS_WIPE_DATA)
            {
                assert(!_test_event_seen(TEST_EVENT_FS_INIT));
            }
        }
        if (fail_closed_boundaries[index] ==
                TEST_EVENT_FACTORY_RESET_COMPLETE)
        {
            assert(!_test_event_seen(TEST_EVENT_DEVICE_LINK_RELEASE_GATE));
        }
        assert(s_test.factory_reset_marker_durable);
        assert(app_runtime_stop() == ESP_OK);

        _test_clear_events();
        s_test.failure_event = TEST_EVENT_NONE;
        s_test.device_link_started_gated = false;
        assert(app_runtime_start() == ESP_OK);
        assert(_test_event_seen(TEST_EVENT_CONNECTIVITY_CLEAR_PROFILE));
        assert(_test_event_seen(TEST_EVENT_MUSIC_RESET_PERSISTED_STATE));
        assert(_test_event_seen(TEST_EVENT_FACTORY_RESET_COMPLETE));
        assert(_test_event_seen(TEST_EVENT_DEVICE_LINK_RELEASE_GATE));
        assert(!s_test.factory_reset_marker_durable);
        assert(app_runtime_stop() == ESP_OK);
    }

}

static void _test_cleanup_retry_before_restart(void)
{
    static const test_event_t first_cleanup[] =
    {
        TEST_EVENT_POWER_UNSUBSCRIBE,
        TEST_EVENT_UNREGISTER_WAKE_REQUESTER,
        TEST_EVENT_APP_MANAGER_DEINIT,
        TEST_EVENT_ABANDON_PENDING_UI,
        TEST_EVENT_UNREGISTER_UI_DISPATCH,
        TEST_EVENT_SYSTEM_PM_CANCEL,
        TEST_EVENT_SYSTEM_PM_DEINIT,
        TEST_EVENT_BLE_DEINIT,
        TEST_EVENT_CONNECTIVITY_DEINIT,
    };

    _test_reset();
    assert(app_runtime_start() == ESP_OK);
    _test_clear_events();
    s_test.failure_event = TEST_EVENT_CONNECTIVITY_DEINIT;
    assert(app_runtime_stop() == ESP_FAIL);
    assert(!app_runtime_is_running());
    _test_expect_events(first_cleanup,
                        sizeof(first_cleanup) / sizeof(first_cleanup[0]));

    _test_clear_events();
    s_test.failure_event = TEST_EVENT_NONE;
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(s_test.events[0] == TEST_EVENT_CONNECTIVITY_DEINIT);
    assert(_test_event_seen(TEST_EVENT_LOG_INIT));
    assert(app_runtime_stop() == ESP_OK);
}

static void _test_every_cleanup_failure_is_retryable(void)
{
    static const test_event_t cleanup_events[] =
    {
        TEST_EVENT_SYSTEM_PM_CANCEL,
        TEST_EVENT_SYSTEM_PM_DEINIT,
        TEST_EVENT_CONNECTIVITY_DEINIT,
        TEST_EVENT_TIME_NETWORK_READY,
        TEST_EVENT_CONNECTIVITY_UNSUBSCRIBE,
        TEST_EVENT_SD_DEINIT,
        TEST_EVENT_AUDIO_DEINIT,
        TEST_EVENT_IMU_DEINIT,
        TEST_EVENT_POWER_DEINIT,
        TEST_EVENT_CHORE_DEINIT,
        TEST_EVENT_TIME_DEINIT,
        TEST_EVENT_BSP_DEINIT,
        TEST_EVENT_APP_STORAGE_DEINIT,
        TEST_EVENT_FS_DEINIT,
        TEST_EVENT_FACTORY_RESET_DEINIT,
        TEST_EVENT_NV_DEINIT,
    };

    for (size_t index = 0;
            index < sizeof(cleanup_events) / sizeof(cleanup_events[0]); ++index)
    {
        _test_reset();
        assert(app_runtime_start() == ESP_OK);
        _test_clear_events();
        s_test.failure_event = cleanup_events[index];
        assert(app_runtime_stop() == ESP_FAIL);
        assert(!app_runtime_is_running());
        assert(_test_event_seen(cleanup_events[index]));

        _test_clear_events();
        s_test.failure_event = TEST_EVENT_NONE;
        assert(app_runtime_stop() == ESP_OK);
        assert(!app_runtime_is_running());
        if (cleanup_events[index] != TEST_EVENT_SYSTEM_PM_CANCEL)
        {
            assert(!_test_event_seen(TEST_EVENT_SYSTEM_PM_CANCEL));
        }
    }
}

static void _test_degradable_hardware_failures(void)
{
    static const struct
    {
        test_event_t init_event;
        test_event_t deinit_event;
    } cases[] =
    {
        {TEST_EVENT_IMU_INIT, TEST_EVENT_IMU_DEINIT},
        {TEST_EVENT_AUDIO_INIT, TEST_EVENT_AUDIO_DEINIT},
    };

    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        _test_reset();
        s_test.failure_event = cases[index].init_event;
        assert(app_runtime_start() == ESP_OK);
        assert(app_runtime_is_running());
        assert(_test_event_seen(cases[index].deinit_event));

        _test_clear_events();
        s_test.failure_event = TEST_EVENT_NONE;
        assert(app_runtime_stop() == ESP_OK);
        assert(!_test_event_seen(cases[index].deinit_event));
    }

    /* A failed mount keeps the service, adapter and cleanup obligations alive
     * so Settings can retry; teardown is deferred until runtime stop. */
    _test_reset();
    s_test.failure_event = TEST_EVENT_SD_INIT;
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(!_test_event_seen(TEST_EVENT_SD_DEINIT));
    _test_clear_events();
    s_test.failure_event = TEST_EVENT_NONE;
    assert(app_runtime_stop() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_SD_DEINIT));
}

static void _test_file_init_failure_is_degradable(void)
{
    _test_reset();
    host_file_service_set_init_result(ESP_ERR_NO_MEM);
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(!s_test.file_participant);
    assert(!host_file_service_is_initialized());
    assert(host_file_service_deinit_count() == 0U);

    _test_clear_events();
    assert(app_runtime_stop() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_SD_DEINIT));
    assert(_test_event_seen(TEST_EVENT_BSP_DEINIT));
    assert(host_file_service_deinit_count() == 0U);

    host_file_service_set_init_result(ESP_OK);
    _test_clear_events();
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(s_test.file_participant);
    assert(host_file_service_is_initialized());
    assert(app_runtime_stop() == ESP_OK);
    assert(!s_test.file_handler_registered);
    assert(host_file_service_deinit_count() == 1U);
}

static void _test_imu_init_cleanup_retry_keeps_bridge(void)
{
    _test_reset();
    s_test.failure_event = TEST_EVENT_IMU_INIT;
    s_test.secondary_failure_event = TEST_EVENT_IMU_DEINIT;
    assert(app_runtime_start() == ESP_FAIL);
    assert(!app_runtime_is_running());
    assert(_test_event_seen(TEST_EVENT_IMU_DEINIT));

    _test_clear_events();
    s_test.secondary_failure_event = TEST_EVENT_NONE;
    assert(app_runtime_stop() == ESP_OK);
    assert(!app_runtime_is_running());
    assert(_test_event_seen(TEST_EVENT_IMU_DEINIT));
}

static void _test_sd_mount_error_exposes_cleanup_handle(void)
{
    _test_reset();
    assert(app_runtime_start() == ESP_OK);
    assert(s_test.sd_mount_ops.mount != NULL);
    assert(s_test.sd_mount_ops.unmount != NULL);
    assert(s_test.sd_mount_ops.is_mounted != NULL);

    const sd_storage_service_config_t config =
    {
        .mount_path = _test_sd_mount_point(),
        .max_files = 5,
        .allocation_unit_size = 16U * 1024U,
    };
    s_test.sd_mount_result = ESP_FAIL;
    void *handle = NULL;
    assert(s_test.sd_mount_ops.mount(s_test.sd_mount_ops.context,
                                     &config,
                                     SD_STORAGE_SERVICE_MOUNT_NORMAL,
                                     &handle) == ESP_FAIL);
    assert(!s_test.format_requested);
    assert(handle == &s_sd_ops);
    assert(!s_test.sd_mount_ops.is_mounted(s_test.sd_mount_ops.context,
                                           handle));
    assert(s_test.sd_mount_ops.unmount(s_test.sd_mount_ops.context,
                                       handle) == ESP_OK);

    /* A failed NAND refresh can be retried through the normal mount path. */
    s_test.sd_mount_result = ESP_OK;
    handle = NULL;
    assert(s_test.sd_mount_ops.mount(s_test.sd_mount_ops.context, &config,
                                     SD_STORAGE_SERVICE_MOUNT_NORMAL, &handle) == ESP_OK);
    assert(!s_test.format_requested);
    assert(s_test.sd_mount_ops.is_mounted(s_test.sd_mount_ops.context, handle));
    assert(s_test.sd_mount_ops.unmount(s_test.sd_mount_ops.context, handle) == ESP_OK);

    s_test.sd_mount_result = ESP_FAIL;
    assert(s_test.sd_mount_ops.mount(s_test.sd_mount_ops.context, &config,
                                     SD_STORAGE_SERVICE_MOUNT_RECOVER_FORMAT, &handle) == ESP_FAIL);
    assert(s_test.format_requested);
    assert(s_test.sd_mount_ops.unmount(s_test.sd_mount_ops.context, handle) == ESP_OK);
    assert(app_runtime_stop() == ESP_OK);
}

static void _test_degradable_connectivity_failures(void)
{
    _test_reset();
    s_test.failure_event = TEST_EVENT_NETWORK_INIT;
    s_test.network_ready = false;
    assert(app_runtime_start() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_INIT));
    assert(_test_event_seen(TEST_EVENT_BLE_INIT));
    _test_clear_events();
    assert(app_runtime_stop() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_DEINIT));

    _test_reset();
    s_test.failure_event = TEST_EVENT_CONNECTIVITY_INIT;
    assert(app_runtime_start() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_BLE_INIT));
    _test_clear_events();
    assert(app_runtime_stop() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_DEINIT));
}

static void _publish_time_quality(event_bus_cb_t callback, void *context,
                                  time_service_quality_t quality)
{
    assert(callback != NULL);
    callback(TIME_SERVICE_MSG, TIME_SERVICE_MSG_SUB_TYPE_QUALITY,
             &quality, sizeof(quality), context);
}

static void _test_time_quality_fanout(void)
{
    _test_reset();
    assert(app_runtime_start() == ESP_OK);
    assert(s_test.time_callback != NULL);
    assert(s_test.weather_participant);

    const event_bus_cb_t callback = s_test.time_callback;
    void *const callback_context = s_test.time_callback_context;
    _publish_time_quality(callback, callback_context,
                          TIME_SERVICE_QUALITY_NTP);
    assert(s_test.weather_time_notifications == 1U);
    assert(host_music_service_fake_time_ready_calls() == 1U);
    assert(host_music_service_fake_last_time_ready());

    _publish_time_quality(callback, callback_context,
                          TIME_SERVICE_QUALITY_INVALID);
    assert(s_test.weather_time_notifications == 2U);
    assert(host_music_service_fake_time_ready_calls() == 2U);
    assert(!host_music_service_fake_last_time_ready());

    assert(app_runtime_stop() == ESP_OK);
    assert(s_test.time_callback == NULL);
    _publish_time_quality(callback, callback_context,
                          TIME_SERVICE_QUALITY_NTP);
    assert(s_test.weather_time_notifications == 2U);
    assert(host_music_service_fake_time_ready_calls() == 2U);
}

esp_err_t p4_radio_runtime_init(void)
{
    return _test_result(TEST_EVENT_HOSTED_INIT);
}

bool p4_radio_runtime_is_ready(void)
{
    return _test_event_seen(TEST_EVENT_HOSTED_INIT) && s_test.failure_event != TEST_EVENT_HOSTED_INIT;
}

esp_err_t p4_radio_runtime_deinit(void)
{
    return ESP_OK;
}

size_t heap_caps_get_free_size(unsigned caps)
{
    (void)caps;
    return 0U;
}

static void _test_hosted_radio_failures(void)
{
    _test_reset();
    s_test.failure_event = TEST_EVENT_HOSTED_INIT;
    assert(app_runtime_start() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_BLE_INIT));
    assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_INIT));
    assert(!s_test.device_link_participant && !s_test.connectivity_participant);
    assert(app_runtime_stop() == ESP_OK);

    _test_reset();
    s_test.factory_reset_marker_durable = true;
    s_test.failure_event = TEST_EVENT_HOSTED_INIT;
    assert(app_runtime_start() == ESP_FAIL);
    assert(!_test_event_seen(TEST_EVENT_BLE_INIT));
    assert(s_test.factory_reset_marker_durable);
    assert(app_runtime_stop() == ESP_OK);

    _test_reset();
    s_test.failure_event = TEST_EVENT_BLE_INIT;
    assert(app_runtime_start() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_BLE_DEINIT));
    assert(!s_test.device_link_participant && s_test.connectivity_participant);
    assert(app_runtime_stop() == ESP_OK);

    _test_reset();
    s_test.failure_event = TEST_EVENT_BLE_INIT;
    s_test.secondary_failure_event = TEST_EVENT_BLE_DEINIT;
    s_test.secondary_failure_result = ESP_ERR_TIMEOUT;
    assert(app_runtime_start() == ESP_ERR_TIMEOUT);
    assert(!_test_event_seen(TEST_EVENT_CONNECTIVITY_INIT));
    s_test.secondary_failure_event = TEST_EVENT_NONE;
    _test_clear_events();
    assert(app_runtime_stop() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_BLE_DEINIT));
}

#if defined(MT_PRODUCT_HAS_CAMERA_APP)
static void _test_camera_lifecycle(void)
{
    _test_reset();
    s_test.capabilities |= BSP_CAPABILITY_CAMERA;
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(_test_event_seen(TEST_EVENT_CAMERA_INIT));
    assert(s_test.camera_participant);
    assert(_test_event_index(TEST_EVENT_POWER_INIT) <
           _test_event_index(TEST_EVENT_CAMERA_INIT));
    _test_clear_events();
    assert(app_runtime_stop() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_CAMERA_DEINIT));
    assert(!s_test.camera_participant);
    assert(_test_event_index(TEST_EVENT_CAMERA_DEINIT) <
           _test_event_index(TEST_EVENT_BSP_DEINIT));

    _test_reset();
    s_test.capabilities |= BSP_CAPABILITY_CAMERA;
    s_test.camera_ops_missing = true;
    assert(app_runtime_start() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CAMERA_INIT));
    assert(app_runtime_stop() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CAMERA_DEINIT));

    _test_reset();
    s_test.camera_ops_missing = true;
    assert(app_runtime_start() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CAMERA_INIT));
    assert(app_runtime_stop() == ESP_OK);

    _test_reset();
    s_test.capabilities |= BSP_CAPABILITY_CAMERA;
    s_test.failure_event = TEST_EVENT_CAMERA_INIT;
    assert(app_runtime_start() == ESP_OK);
    assert(app_runtime_is_running());
    assert(!s_test.camera_participant);
    _test_clear_events();
    s_test.failure_event = TEST_EVENT_NONE;
    assert(app_runtime_stop() == ESP_OK);
    assert(!_test_event_seen(TEST_EVENT_CAMERA_DEINIT));

    _test_reset();
    s_test.capabilities |= BSP_CAPABILITY_CAMERA;
    assert(app_runtime_start() == ESP_OK);
    _test_clear_events();
    s_test.failure_event = TEST_EVENT_CAMERA_DEINIT;
    assert(app_runtime_stop() == ESP_FAIL);
    assert(!app_runtime_is_running());
    assert(_test_event_seen(TEST_EVENT_CAMERA_DEINIT));
    assert(!_test_event_seen(TEST_EVENT_BSP_DEINIT));

    _test_clear_events();
    s_test.failure_event = TEST_EVENT_NONE;
    assert(app_runtime_stop() == ESP_OK);
    assert(_test_event_seen(TEST_EVENT_CAMERA_DEINIT));
    assert(_test_event_seen(TEST_EVENT_BSP_DEINIT));
    assert(_test_event_index(TEST_EVENT_CAMERA_DEINIT) <
           _test_event_index(TEST_EVENT_BSP_DEINIT));
}
#endif

static void _test_early_network(void)
{
    _test_reset();
    s_test.connectivity_state = CONNECTIVITY_MANAGER_STATE_IDLE;
    s_early_sharing = true;
    assert(app_runtime_start() == ESP_OK);
    assert(!s_test.time_network_ready && s_phone_utc == UINT64_C(1760000000000));
    assert(s_route == NETWORK_ROUTE_PHONE && s_test.weather_network_ready);
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    s_diagnostic(1U, 2U);
    s_diagnostic(20U, 0U);
    s_diagnostic(21U, 0U);
    s_diagnostic(22U, 0U);
    assert(s_probes == 31U);
#endif
    s_phone(false, false);
    assert(s_route == NETWORK_ROUTE_OFFLINE && !s_test.weather_network_ready);
    assert(app_runtime_stop() == ESP_OK);
#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
    assert(s_probes == 63U);
#endif
    s_early_sharing = false;
}

int main(void)
{
    _test_early_network();
    if (MT_PRODUCT_HOSTED_RADIO)
    {
        _test_hosted_radio_failures();
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
        _test_camera_lifecycle();
#endif
        return 0;
    }
    _test_successful_lifecycle();
    _test_charging_boot_snapshot();
    _test_onboarding_start_order();
    _test_fatal_start_failures();
    _test_factory_reset_recovery_order();
    _test_reset();
    s_test.revoke_pending = true;
    assert(app_runtime_start() == ESP_OK);
    assert(_test_event_index(TEST_EVENT_PHONE_CLEAR) < _test_event_index(TEST_EVENT_BLE_INIT));
    assert(app_runtime_stop() == ESP_OK);
    _test_cleanup_retry_before_restart();
    _test_every_cleanup_failure_is_retryable();
    _test_degradable_connectivity_failures();
    _test_time_quality_fanout();
    _test_degradable_hardware_failures();
    _test_imu_init_cleanup_retry_keeps_bridge();
    _test_file_init_failure_is_degradable();
    _test_sd_mount_error_exposes_cleanup_handle();
    return 0;
}

esp_err_t time_service_get_local(struct tm *local_time)
{
    assert(local_time != NULL);
    memset(local_time, 0, sizeof(*local_time));
    return ESP_ERR_INVALID_STATE;
}

time_service_quality_t time_service_get_quality(void)
{
    return TIME_SERVICE_QUALITY_RTC;
}
