#include "app_runtime_pm.h"
#include "app_standby_policy.h"

#include "app_manager.h"
#include "audio_service.h"
#include "camera_service.h"
#include "connectivity_manager.h"
#include "bsp_hal.h"
#include "imu_service.h"
#include "power_service.h"
#include "battery_service.h"
#include "device_link_service.h"
#include "system_pm.h"
#include "time_service.h"
#include "timer_service.h"
#include "weather_service.h"
#if CONFIG_IDF_TARGET_ESP32S31
    #include "app_product_config.h"
    #include "bsp_mosaico_sleep.h"
    #include "bsp_usb_console.h"
    #include "esp_sleep.h"
    #include "esp_system.h"
    #include "network_service.h"
#endif

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TEST_ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))
#define TEST_SLEEP_TIMEOUT_MS  1000U
#define TEST_TRACE_CAPACITY    64U

/* Injected recorder admission state (timer_service_fake.c). */
void host_recorder_set_busy(bool busy);

typedef enum
{
    TEST_CALL_BSP_GET_INPUT = 0,
    TEST_CALL_BSP_GET_WAKE_DESCRIPTOR,
    TEST_CALL_BSP_GET_POWER,
    TEST_CALL_POWER_REGISTER,
    TEST_CALL_SYSTEM_REQUEST,
    TEST_CALL_SYSTEM_CANCEL,
    TEST_CALL_WIFI_SUSPEND,
    TEST_CALL_WIFI_RESUME,
    TEST_CALL_DEVICE_LINK_SUSPEND,
    TEST_CALL_DEVICE_LINK_PREPARE_SHUTDOWN,
    TEST_CALL_DEVICE_LINK_RESUME,
    TEST_CALL_AUDIO_SUSPEND,
    TEST_CALL_AUDIO_RESUME,
    TEST_CALL_IMU_SUSPEND,
    TEST_CALL_IMU_RESUME,
    TEST_CALL_TIME_SUSPEND,
    TEST_CALL_TIME_RESUME,
    TEST_CALL_WEATHER_SUSPEND,
    TEST_CALL_WEATHER_RESUME,
    TEST_CALL_CHORE_SUSPEND,
    TEST_CALL_CHORE_RESUME,
    TEST_CALL_POWER_SUSPEND,
    TEST_CALL_POWER_RESUME,
    TEST_CALL_INPUT_PREPARE,
    TEST_CALL_INPUT_COMPLETE,
    TEST_CALL_INPUT_REGISTER,
    TEST_CALL_INPUT_UNREGISTER,
    TEST_CALL_PREPARE_GUARD,
    TEST_CALL_COMMIT_GUARD,
    TEST_CALL_COMMIT_CALLBACK,
    TEST_CALL_SYSTEM_WAKE,
    TEST_CALL_CAMERA_SUSPEND,
    TEST_CALL_CAMERA_RESUME,
    TEST_CALL_COUNT,
} test_call_t;

typedef struct test_result_script
{
    esp_err_t fallback;
    esp_err_t next;
    bool has_next;
} test_result_script_t;

typedef struct test_context
{
    test_call_t trace[TEST_TRACE_CAPACITY];
    size_t trace_count;
    test_result_script_t scripts[TEST_CALL_COUNT];
    bsp_wakeup_descriptor_t wake_descriptor;
    bsp_input_ops_t input_ops;
    bsp_power_ops_t power_ops;
    power_service_power_ops_t registered_power_ops;
    bsp_input_cb_t bsp_input_callback;
    void *bsp_input_context;
    bool expose_input;
    bool expose_power;
    bool power_ops_registered;
    audio_service_state_t audio_state;
    bool device_link_active;
    bool prepare_guard;
    bool commit_guard;
    uint32_t commit_generation;
    void *commit_context;
    app_manager_key_t delivered_key;
    app_manager_key_event_t delivered_event;
    void *delivered_context;
    unsigned delivered_count;
} test_context_t;

typedef struct test_standby_thread
{
    app_manager_standby_ops_t ops;
    esp_err_t result;
} test_standby_thread_t;

static test_context_t s_test;
static pthread_mutex_t s_trace_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_request_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_request_condition = PTHREAD_COND_INITIALIZER;
static bool s_block_request;
static bool s_request_entered;
static bool s_request_released;
static atomic_uint s_delay_count = 0U;

static void _test_record(test_call_t call)
{
    pthread_mutex_lock(&s_trace_mutex);
    assert(s_test.trace_count < TEST_TRACE_CAPACITY);
    s_test.trace[s_test.trace_count++] = call;
    pthread_mutex_unlock(&s_trace_mutex);
}

static esp_err_t _test_scripted_call(test_call_t call)
{
    _test_record(call);
    test_result_script_t *script = &s_test.scripts[call];
    esp_err_t result = script->fallback;
    if (script->has_next)
    {
        result = script->next;
        script->has_next = false;
    }
    return result;
}

static void _test_fail_once(test_call_t call, esp_err_t result)
{
    s_test.scripts[call].next = result;
    s_test.scripts[call].has_next = true;
}

static void _test_clear_trace(void)
{
    pthread_mutex_lock(&s_trace_mutex);
    s_test.trace_count = 0U;
    pthread_mutex_unlock(&s_trace_mutex);
}

static void _test_expect_trace(const test_call_t *expected, size_t count)
{
    pthread_mutex_lock(&s_trace_mutex);
    assert(s_test.trace_count == count);
    for (size_t index = 0; index < count; ++index)
    {
        assert(s_test.trace[index] == expected[index]);
    }
    pthread_mutex_unlock(&s_trace_mutex);
}

static esp_err_t _test_input_register(bsp_input_cb_t callback, void *context)
{
    esp_err_t result = _test_scripted_call(TEST_CALL_INPUT_REGISTER);
    if (result == ESP_OK)
    {
        assert(callback != NULL);
        assert(s_test.bsp_input_callback == NULL);
        s_test.bsp_input_callback = callback;
        s_test.bsp_input_context = context;
    }
    return result;
}

static esp_err_t _test_input_unregister(void)
{
    esp_err_t result = _test_scripted_call(TEST_CALL_INPUT_UNREGISTER);
    if (result == ESP_OK)
    {
        assert(s_test.bsp_input_callback != NULL);
        s_test.bsp_input_callback = NULL;
        s_test.bsp_input_context = NULL;
    }
    return result;
}

static esp_err_t _test_input_prepare(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_INPUT_PREPARE);
}

static esp_err_t _test_input_complete(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_INPUT_COMPLETE);
}

static bool _test_power_available(void)
{
    return true;
}

static esp_err_t _test_power_metric(bsp_gauge_metric_t metric, int32_t *value)
{
    assert(metric == BSP_GAUGE_AVERAGE_MA);
    *value = -42;
    return ESP_OK;
}

static esp_err_t _test_power_get_info(bsp_power_info_t *info)
{
    assert(info != NULL);
    *info = (bsp_power_info_t)
    {
        .battery_voltage_mv = 4012U,
        .battery_current_ma = 52,
        .battery_current_valid = true,
        .battery_percent = 73,
        .is_charging = true,
        .is_vbus_connected = true,
        .is_discharging = false,
        .is_standby = false,
        .is_vbus_good = true,
        .vbus_voltage_mv = 5001U,
        .system_voltage_mv = 3300U,
        .pmu_present = true,
        .charge_phase = BSP_CHARGE_CONSTANT_VOLTAGE,
        .pmu_temperature_valid = true,
        .pmu_temperature_decic = 275,
    };
    return ESP_OK;
}

static void _test_reset(void)
{
    app_runtime_pm_close_admission();
    app_runtime_pm_reset();
    memset(&s_test, 0, sizeof(s_test));
    for (size_t index = 0; index < TEST_CALL_COUNT; ++index)
    {
        s_test.scripts[index].fallback = ESP_OK;
    }
    s_test.wake_descriptor.gpio_mask = UINT64_C(1) << 0;
    s_test.wake_descriptor.active_low_mask = UINT64_C(1) << 0;
    s_test.input_ops = (bsp_input_ops_t)
    {
        .register_handler = _test_input_register,
        .unregister_handler = _test_input_unregister,
        .prepare_sleep = _test_input_prepare,
        .complete_sleep = _test_input_complete,
    };
    s_test.power_ops = (bsp_power_ops_t)
    {
        .is_available = _test_power_available,
        .get_info = _test_power_get_info,
        .read_gauge = _test_power_metric,
        .gauge_design_mah = 65,
    };
    s_test.expose_input = true;
    s_test.expose_power = true;
    s_test.audio_state = AUDIO_SERVICE_STATE_RUNNING;
    s_test.prepare_guard = true;
    s_test.commit_guard = true;
    pthread_mutex_lock(&s_request_mutex);
    s_block_request = false;
    s_request_entered = false;
    s_request_released = false;
    pthread_mutex_unlock(&s_request_mutex);
    atomic_store(&s_delay_count, 0U);
}

static system_pm_config_t _test_build_config(bool wifi_participant,
        bool imu_participant, bool audio_participant, bool time_participant)
{
    system_pm_config_t config;
    assert(app_runtime_pm_build_system_config(&config, true) == ESP_OK);
    assert(config.prepare_sleep != NULL);
    assert(config.complete_sleep != NULL);
    assert(config.sleep_hook_context != NULL);
    assert(config.prepare_timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    app_runtime_pm_set_connectivity_participant(wifi_participant);
    app_runtime_pm_set_imu_participant(imu_participant);
    app_runtime_pm_set_audio_participant(audio_participant);
    app_runtime_pm_set_time_participant(time_participant);
    app_runtime_pm_set_weather_participant(false);
    return config;
}

static esp_err_t _test_prepare(const system_pm_config_t *config)
{
    return config->prepare_sleep(TEST_SLEEP_TIMEOUT_MS,
                                 config->sleep_hook_context);
}

static esp_err_t _test_complete(const system_pm_config_t *config)
{
    return config->complete_sleep(TEST_SLEEP_TIMEOUT_MS,
                                  config->sleep_hook_context);
}

static void _test_app_input_callback(app_manager_key_t key,
                                     app_manager_key_event_t event,
                                     void *context)
{
    s_test.delivered_key = key;
    s_test.delivered_event = event;
    s_test.delivered_context = context;
    ++s_test.delivered_count;
}

static void *_test_request_thread(void *context)
{
    test_standby_thread_t *thread = context;
    thread->result = thread->ops.request_standby();
    return NULL;
}

static void *_test_close_thread(void *context)
{
    (void)context;
    app_runtime_pm_close_admission();
    return NULL;
}

const char *esp_err_to_name(esp_err_t error)
{
    (void)error;
    return "host-error";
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

void vTaskDelay(TickType_t ticks_to_delay)
{
    assert(ticks_to_delay == 1U);
    atomic_fetch_add(&s_delay_count, 1U);
    sched_yield();
}

const bsp_input_ops_t *bsp_hal_get_input(void)
{
    _test_record(TEST_CALL_BSP_GET_INPUT);
    return s_test.expose_input ? &s_test.input_ops : NULL;
}

esp_err_t bsp_get_wakeup_descriptor(bsp_wakeup_descriptor_t *descriptor)
{
    assert(descriptor != NULL);
    esp_err_t result = _test_scripted_call(TEST_CALL_BSP_GET_WAKE_DESCRIPTOR);
    if (result == ESP_OK)
    {
        *descriptor = s_test.wake_descriptor;
    }
    return result;
}

const bsp_power_ops_t *bsp_hal_get_power(void)
{
    _test_record(TEST_CALL_BSP_GET_POWER);
    return s_test.expose_power ? &s_test.power_ops : NULL;
}

esp_err_t power_service_register_power_ops(
    const power_service_power_ops_t *ops)
{
    assert(ops != NULL);
    esp_err_t result = _test_scripted_call(TEST_CALL_POWER_REGISTER);
    if (result == ESP_OK)
    {
        s_test.registered_power_ops = *ops;
        s_test.power_ops_registered = true;
    }
    return result;
}

esp_err_t system_pm_request_standby(void)
{
    esp_err_t result = _test_scripted_call(TEST_CALL_SYSTEM_REQUEST);
    pthread_mutex_lock(&s_request_mutex);
    if (s_block_request)
    {
        s_request_entered = true;
        pthread_cond_broadcast(&s_request_condition);
        while (!s_request_released)
        {
            pthread_cond_wait(&s_request_condition, &s_request_mutex);
        }
    }
    pthread_mutex_unlock(&s_request_mutex);
    return result;
}

esp_err_t system_pm_cancel_standby(void)
{
    return _test_scripted_call(TEST_CALL_SYSTEM_CANCEL);
}

esp_err_t connectivity_manager_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_WIFI_SUSPEND);
}

esp_err_t connectivity_manager_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_WIFI_RESUME);
}

esp_err_t device_link_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_DEVICE_LINK_SUSPEND);
}

esp_err_t device_link_service_prepare_shutdown(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_DEVICE_LINK_PREPARE_SHUTDOWN);
}

esp_err_t device_link_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_DEVICE_LINK_RESUME);
}

bool device_link_service_is_busy(void)
{
    return s_test.device_link_active;
}

esp_err_t audio_service_suspend(uint32_t timeout_ms, bool *resume_required)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    assert(resume_required != NULL);
    *resume_required = s_test.audio_state == AUDIO_SERVICE_STATE_RUNNING;
    esp_err_t result = _test_scripted_call(TEST_CALL_AUDIO_SUSPEND);
    if (result == ESP_OK)
    {
        s_test.audio_state = AUDIO_SERVICE_STATE_READY;
    }
    return result;
}

esp_err_t audio_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    esp_err_t result = _test_scripted_call(TEST_CALL_AUDIO_RESUME);
    if (result == ESP_OK)
    {
        s_test.audio_state = AUDIO_SERVICE_STATE_RUNNING;
    }
    return result;
}

esp_err_t imu_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_IMU_SUSPEND);
}

esp_err_t imu_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_IMU_RESUME);
}

esp_err_t time_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_TIME_SUSPEND);
}

esp_err_t time_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_TIME_RESUME);
}

esp_err_t weather_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_WEATHER_SUSPEND);
}

esp_err_t weather_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_WEATHER_RESUME);
}

esp_err_t chore_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_CHORE_SUSPEND);
}

esp_err_t chore_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_CHORE_RESUME);
}

esp_err_t camera_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms > 0U && timeout_ms <= TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_CAMERA_SUSPEND);
}

void camera_service_resume(void)
{
    (void)_test_scripted_call(TEST_CALL_CAMERA_RESUME);
}

esp_err_t power_service_suspend(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_POWER_SUSPEND);
}

esp_err_t power_service_resume(uint32_t timeout_ms)
{
    assert(timeout_ms == TEST_SLEEP_TIMEOUT_MS);
    return _test_scripted_call(TEST_CALL_POWER_RESUME);
}

bool app_manager_pm_standby_prepare_guard(void)
{
    _test_record(TEST_CALL_PREPARE_GUARD);
    return s_test.prepare_guard;
}

bool app_manager_pm_standby_commit_guard(uint32_t generation, void *context)
{
    _test_record(TEST_CALL_COMMIT_GUARD);
    s_test.commit_generation = generation;
    s_test.commit_context = context;
    return s_test.commit_guard;
}

void app_manager_pm_standby_commit_callback(uint32_t generation, void *context)
{
    _test_record(TEST_CALL_COMMIT_CALLBACK);
    s_test.commit_generation = generation;
    s_test.commit_context = context;
}

static bool s_wrist_armed;
static bool s_wrist_confirmed;
static bool s_haptics;
static bool s_vibrating;
static unsigned s_background;
static unsigned s_refresh;
static power_wake_reason_t s_reason;
static power_mode_t s_display;
static power_mode_t s_battery_display = POWER_MODE_COUNT;

void power_service_set_display_mode(power_mode_t mode)
{
    /* Resuming the power worker can produce the first fresh sample immediately. */
    assert(s_battery_display == mode);
    s_battery_display = POWER_MODE_COUNT;
    s_display = mode;
}

bool power_service_haptic_busy(void)
{
    return s_vibrating;
}

void battery_service_display(power_mode_t mode)
{
    assert(s_battery_display == POWER_MODE_COUNT);
    s_battery_display = mode;
}

bool battery_service_saving(void)
{
    return false;
}

void battery_service_sleep(int64_t sleep_us)
{
    assert(sleep_us == 0 || sleep_us == 123456);
}

void power_service_record_wake(power_wake_reason_t reason, int64_t sleep_us)
{
    assert(sleep_us == 0 || sleep_us == 123456);
    s_reason = reason;
}

esp_err_t app_manager_haptics_get(bool *enabled, uint8_t *strength)
{
    (void)strength;
    *enabled = s_haptics;
    return ESP_OK;
}

static int64_t s_timer_deadline_us = 2345678;

int64_t timer_service_next_deadline_us(void)
{
    return s_timer_deadline_us;
}

void timer_service_notify_wake(void)
{
    ++s_refresh;
}

imu_service_state_t imu_service_get_state(void)
{
    return s_display == POWER_MODE_SCREEN_OFF ? IMU_SERVICE_STATE_PAUSED : IMU_SERVICE_STATE_RUNNING;
}

esp_err_t imu_service_set_wrist_wake(bool enabled)
{
    s_wrist_armed = enabled;
    return ESP_OK;
}

esp_err_t imu_service_get_motion(imu_service_motion_t *motion)
{
    motion->wrist_armed = s_wrist_armed;
    return ESP_OK;
}

bool imu_service_take_motion(bool screen_off)
{
    return screen_off && s_wrist_armed && s_wrist_confirmed;
}

esp_err_t app_manager_pm_notify_background_wake(void)
{
    ++s_background;
    return ESP_OK;
}

esp_err_t app_manager_pm_notify_system_wake(void)
{
    _test_record(TEST_CALL_SYSTEM_WAKE);
    return ESP_OK;
}

static void _test_config_and_bridges(void)
{
    _test_reset();
    s_test.wake_descriptor.gpio_mask = (UINT64_C(1) << 0) |
                                       (UINT64_C(1) << 9);
    s_test.wake_descriptor.active_low_mask = UINT64_C(1) << 9;
    system_pm_config_t config = _test_build_config(true, true, true, true);
    assert(config.wake_source_count == 2U);
    assert(config.wake_sources[0].gpio_num == 0);
    assert(config.wake_sources[0].active_level == SYSTEM_PM_WAKE_LEVEL_HIGH);
    assert(config.wake_sources[1].gpio_num == 9);
    assert(config.wake_sources[1].active_level == SYSTEM_PM_WAKE_LEVEL_LOW);

    s_test.commit_guard = false;
    assert(!config.commit_guard(47U, config.commit_context));
    assert(s_test.commit_generation == 47U);
    assert(s_test.commit_context == NULL);
    config.commit_callback(48U, config.commit_context);
    assert(s_test.commit_generation == 48U);
    assert(s_test.commit_context == NULL);
    system_pm_wake_event_t event = {0};
    config.wake_callback(&event, config.wake_callback_context);

    app_manager_input_ops_t input = app_runtime_pm_get_input_ops();
    static uint8_t input_context;
    assert(input.register_handler(_test_app_input_callback,
                                  &input_context) == ESP_OK);
    assert(s_test.bsp_input_callback != NULL);
    s_test.bsp_input_callback(BSP_KEY_HOME, BSP_KEY_EVENT_CLICK,
                              s_test.bsp_input_context);
    assert(s_test.delivered_count == 1U);
    assert(s_test.delivered_key == APP_MANAGER_KEY_HOME);
    assert(s_test.delivered_event == APP_MANAGER_KEY_EVENT_CLICK);
    assert(s_test.delivered_context == &input_context);
    s_test.bsp_input_callback(BSP_KEY_POWER, BSP_KEY_EVENT_LONG_PRESS,
                              s_test.bsp_input_context);
    assert(s_test.delivered_count == 2U);
    assert(s_test.delivered_key == APP_MANAGER_KEY_POWER);
    assert(s_test.delivered_event == APP_MANAGER_KEY_EVENT_LONG_PRESS);
    s_test.bsp_input_callback(BSP_KEY_COUNT, BSP_KEY_EVENT_CLICK,
                              s_test.bsp_input_context);
    assert(s_test.delivered_count == 2U);

    _test_fail_once(TEST_CALL_INPUT_UNREGISTER, ESP_FAIL);
    assert(input.unregister_handler() == ESP_FAIL);
    assert(input.register_handler(_test_app_input_callback,
                                  &input_context) == ESP_ERR_INVALID_STATE);
    assert(input.unregister_handler() == ESP_OK);
    assert(s_test.bsp_input_callback == NULL);

    _test_clear_trace();
    assert(app_runtime_pm_prepare_power(BSP_CAPABILITY_POWER) == ESP_OK);
    assert(s_test.registered_power_ops.poll_irq == NULL);
    assert(s_test.power_ops_registered);
    power_info_t info = {.is_discharging = true};
    assert(s_test.registered_power_ops.get_info(&info) == ESP_OK);
    assert(info.battery_voltage_mv == 4012U);
    assert(info.pmu_present && info.pmu_temperature_valid && info.pmu_temperature_decic == 275);
    assert(info.charge_phase == POWER_CHARGE_CONSTANT_VOLTAGE);
    assert(info.system_voltage_mv == 3300 && info.vbus_voltage_mv == 5001);
    int32_t average;
    assert(s_test.registered_power_ops.gauge_design_mah == 65);
    assert(s_test.registered_power_ops.read_gauge(POWER_GAUGE_AVERAGE_MA, &average) == ESP_OK);
    assert(average == -42);
    assert(s_test.registered_power_ops.read_gauge(POWER_GAUGE_COUNT, &average) == ESP_ERR_INVALID_ARG);
    assert(info.battery_current_valid && info.battery_current_ma == 52);
    assert(info.battery_percent == 73);
    assert(info.is_charging && !info.is_discharging);
    assert(info.is_vbus_connected);
    app_runtime_pm_clear_power();
    assert(s_test.registered_power_ops.get_info(&info) ==
           ESP_ERR_INVALID_STATE);

    _test_reset();
    s_test.expose_input = false;
    assert(app_runtime_pm_build_system_config(&config, true) == ESP_ERR_INVALID_STATE);
    _test_reset();
    s_test.wake_descriptor.gpio_mask = 0U;
    assert(app_runtime_pm_build_system_config(&config, true) ==
           ESP_ERR_INVALID_STATE);
    _test_reset();
    s_test.wake_descriptor.gpio_mask = 0U;
    assert(app_runtime_pm_build_system_config(&config, false) ==
           ESP_ERR_NOT_SUPPORTED);
    _test_reset();
    s_test.wake_descriptor.gpio_mask = UINT64_C(0x1F);
    assert(app_runtime_pm_build_system_config(&config, true) == ESP_ERR_INVALID_SIZE);
}

static void _test_standby_admission(void)
{
    _test_reset();
    system_pm_config_t config;
    assert(app_runtime_pm_build_system_config(&config, true) == ESP_OK);
    _test_clear_trace();
    app_manager_standby_ops_t ops = app_runtime_pm_get_standby_ops();
    assert(ops.is_standby_allowed != NULL);
    assert(ops.is_standby_allowed());
    app_runtime_pm_set_device_link_participant(true);
    s_test.device_link_active = true;
    assert(!ops.is_standby_allowed());
    assert(ops.request_standby() == ESP_ERR_INVALID_STATE);
    s_test.device_link_active = false;
    assert(ops.is_standby_allowed());
    assert(ops.request_standby() == ESP_ERR_INVALID_STATE);
    assert(ops.cancel_standby() == ESP_OK);
    const test_call_t canceled[] = {TEST_CALL_SYSTEM_CANCEL};
    _test_expect_trace(canceled, TEST_ARRAY_SIZE(canceled));

    _test_clear_trace();
    app_runtime_pm_open_admission();
    _test_fail_once(TEST_CALL_SYSTEM_REQUEST, ESP_FAIL);
    assert(ops.request_standby() == ESP_FAIL);
    assert(ops.request_standby() == ESP_OK);
    app_runtime_pm_close_admission();
    assert(ops.request_standby() == ESP_ERR_INVALID_STATE);
    const test_call_t requests[] =
    {
        TEST_CALL_SYSTEM_REQUEST,
        TEST_CALL_SYSTEM_REQUEST,
    };
    _test_expect_trace(requests, TEST_ARRAY_SIZE(requests));
}

static void _test_standby_race(void)
{
    _test_reset();
    system_pm_config_t config = _test_build_config(false, false, false, false);
    (void)config;
    _test_clear_trace();
    test_standby_thread_t request =
    {
        .ops = app_runtime_pm_get_standby_ops(),
        .result = ESP_FAIL,
    };
    app_runtime_pm_open_admission();
    pthread_mutex_lock(&s_request_mutex);
    s_block_request = true;
    pthread_mutex_unlock(&s_request_mutex);

    pthread_t requester;
    assert(pthread_create(&requester, NULL, _test_request_thread, &request) == 0);
    pthread_mutex_lock(&s_request_mutex);
    while (!s_request_entered)
    {
        pthread_cond_wait(&s_request_condition, &s_request_mutex);
    }
    pthread_mutex_unlock(&s_request_mutex);

    pthread_t closer;
    assert(pthread_create(&closer, NULL, _test_close_thread, NULL) == 0);
    while (atomic_load(&s_delay_count) == 0U)
    {
        sched_yield();
    }
    assert(request.ops.request_standby() == ESP_ERR_INVALID_STATE);

    pthread_mutex_lock(&s_request_mutex);
    s_request_released = true;
    pthread_cond_broadcast(&s_request_condition);
    pthread_mutex_unlock(&s_request_mutex);
    assert(pthread_join(requester, NULL) == 0);
    assert(pthread_join(closer, NULL) == 0);
    assert(request.result == ESP_OK);
    const test_call_t expected[] = {TEST_CALL_SYSTEM_REQUEST};
    _test_expect_trace(expected, TEST_ARRAY_SIZE(expected));
}

static void _test_sleep_order(void)
{
    _test_reset();
    system_pm_config_t config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_AUDIO_SUSPEND,
        TEST_CALL_IMU_SUSPEND,
        TEST_CALL_TIME_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(prepare, TEST_ARRAY_SIZE(prepare));

    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_TIME_RESUME,
        TEST_CALL_IMU_RESUME,
        TEST_CALL_AUDIO_RESUME,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(complete, TEST_ARRAY_SIZE(complete));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    _test_expect_trace(NULL, 0U);

    _test_reset();
    config = _test_build_config(false, false, false, false);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t offline_prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(offline_prepare, TEST_ARRAY_SIZE(offline_prepare));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t offline_complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(offline_complete, TEST_ARRAY_SIZE(offline_complete));

    _test_reset();
    config = _test_build_config(true, false, false, false);
    app_runtime_pm_set_weather_participant(true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t weather_prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WEATHER_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(weather_prepare, TEST_ARRAY_SIZE(weather_prepare));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t weather_complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_WEATHER_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(weather_complete, TEST_ARRAY_SIZE(weather_complete));
}

static void _test_ready_audio_is_not_resumed(void)
{
    _test_reset();
    s_test.audio_state = AUDIO_SERVICE_STATE_READY;
    system_pm_config_t config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_AUDIO_SUSPEND,
        TEST_CALL_IMU_SUSPEND,
        TEST_CALL_TIME_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(prepare, TEST_ARRAY_SIZE(prepare));

    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_TIME_RESUME,
        TEST_CALL_IMU_RESUME,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(complete, TEST_ARRAY_SIZE(complete));
    assert(s_test.audio_state == AUDIO_SERVICE_STATE_READY);
}

static void _test_error_audio_must_be_stopped(void)
{
    _test_reset();
    s_test.audio_state = AUDIO_SERVICE_STATE_ERROR;
    system_pm_config_t config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_AUDIO_SUSPEND,
        TEST_CALL_IMU_SUSPEND,
        TEST_CALL_TIME_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(prepare, TEST_ARRAY_SIZE(prepare));

    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_TIME_RESUME,
        TEST_CALL_IMU_RESUME,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(complete, TEST_ARRAY_SIZE(complete));
    assert(s_test.audio_state == AUDIO_SERVICE_STATE_READY);

    _test_reset();
    s_test.audio_state = AUDIO_SERVICE_STATE_ERROR;
    config = _test_build_config(true, true, true, true);
    _test_fail_once(TEST_CALL_AUDIO_SUSPEND, ESP_ERR_TIMEOUT);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_ERR_TIMEOUT);
    const test_call_t failed[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_AUDIO_SUSPEND,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(failed, TEST_ARRAY_SIZE(failed));
    assert(s_test.audio_state == AUDIO_SERVICE_STATE_ERROR);

    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    _test_expect_trace(NULL, 0U);

    _test_reset();
    s_test.audio_state = AUDIO_SERVICE_STATE_SUSPENDING;
    config = _test_build_config(true, true, true, true);
    _test_fail_once(TEST_CALL_AUDIO_SUSPEND, ESP_ERR_INVALID_STATE);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_ERR_INVALID_STATE);
    _test_expect_trace(failed, TEST_ARRAY_SIZE(failed));
    assert(s_test.audio_state == AUDIO_SERVICE_STATE_SUSPENDING);
}

static void _test_recorder_blocks_standby(void)
{
    /* A recording or playback owns the SD card. Light sleep stops the SPI
     * clock, so an in-flight card transfer times out (0x107) and the fault
     * path reports the medium dead. Both the prepare stage and the final
     * commit gate must refuse. */
    _test_reset();
    host_recorder_set_busy(true);
    system_pm_config_t config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_ERR_INVALID_STATE);
    /* Nothing was suspended: the refusal precedes every participant. */
    _test_expect_trace(NULL, 0U);
    assert(!config.commit_guard(1U, config.commit_context));

    host_recorder_set_busy(false);
    _test_reset();
    config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    assert(config.commit_guard(1U, config.commit_context));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
}

static void _test_sleep_prepare_failures(void)
{
    static const struct
    {
        test_call_t failure_call;
        esp_err_t expected_result;
        test_call_t expected[16];
        size_t expected_count;
        bool reject_guard;
    } cases[] =
    {
        {
            TEST_CALL_WIFI_SUSPEND,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND, TEST_CALL_WIFI_SUSPEND,
                TEST_CALL_WIFI_RESUME, TEST_CALL_CHORE_RESUME
            },
            4U,
            false,
        },
        {
            TEST_CALL_AUDIO_SUSPEND,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_AUDIO_RESUME,
                TEST_CALL_WIFI_RESUME, TEST_CALL_CHORE_RESUME
            },
            6U,
            false,
        },
        {
            TEST_CALL_IMU_SUSPEND,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_IMU_SUSPEND, TEST_CALL_IMU_RESUME,
                TEST_CALL_AUDIO_RESUME,
                TEST_CALL_WIFI_RESUME, TEST_CALL_CHORE_RESUME
            },
            8U,
            false,
        },
        {
            TEST_CALL_TIME_SUSPEND,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_IMU_SUSPEND, TEST_CALL_TIME_SUSPEND,
                TEST_CALL_TIME_RESUME, TEST_CALL_IMU_RESUME,
                TEST_CALL_AUDIO_RESUME, TEST_CALL_WIFI_RESUME,
                TEST_CALL_CHORE_RESUME
            },
            10U,
            false,
        },
        {
            TEST_CALL_POWER_SUSPEND,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_IMU_SUSPEND,
                TEST_CALL_TIME_SUSPEND, TEST_CALL_POWER_SUSPEND,
                TEST_CALL_POWER_RESUME, TEST_CALL_TIME_RESUME,
                TEST_CALL_IMU_RESUME, TEST_CALL_AUDIO_RESUME,
                TEST_CALL_WIFI_RESUME, TEST_CALL_CHORE_RESUME
            },
            12U,
            false,
        },
        {
            TEST_CALL_INPUT_PREPARE,
            ESP_ERR_TIMEOUT,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_IMU_SUSPEND,
                TEST_CALL_TIME_SUSPEND, TEST_CALL_POWER_SUSPEND,
                TEST_CALL_INPUT_PREPARE, TEST_CALL_INPUT_COMPLETE,
                TEST_CALL_POWER_RESUME, TEST_CALL_TIME_RESUME,
                TEST_CALL_IMU_RESUME, TEST_CALL_AUDIO_RESUME,
                TEST_CALL_WIFI_RESUME, TEST_CALL_CHORE_RESUME
            },
            14U,
            false,
        },
        {
            TEST_CALL_PREPARE_GUARD,
            ESP_ERR_INVALID_STATE,
            {
                TEST_CALL_CHORE_SUSPEND,
                TEST_CALL_WIFI_SUSPEND, TEST_CALL_AUDIO_SUSPEND,
                TEST_CALL_IMU_SUSPEND,
                TEST_CALL_TIME_SUSPEND, TEST_CALL_POWER_SUSPEND,
                TEST_CALL_INPUT_PREPARE,
                TEST_CALL_PREPARE_GUARD, TEST_CALL_INPUT_COMPLETE,
                TEST_CALL_POWER_RESUME, TEST_CALL_TIME_RESUME,
                TEST_CALL_IMU_RESUME,
                TEST_CALL_AUDIO_RESUME, TEST_CALL_WIFI_RESUME,
                TEST_CALL_CHORE_RESUME
            },
            15U,
            true,
        },
    };

    for (size_t index = 0; index < TEST_ARRAY_SIZE(cases); ++index)
    {
        _test_reset();
        system_pm_config_t config = _test_build_config(true, true, true, true);
        if (cases[index].reject_guard)
        {
            s_test.prepare_guard = false;
        }
        else
        {
            _test_fail_once(cases[index].failure_call, ESP_ERR_TIMEOUT);
        }
        _test_clear_trace();
        assert(_test_prepare(&config) == cases[index].expected_result);
        _test_expect_trace(cases[index].expected,
                           cases[index].expected_count);
        _test_clear_trace();
        assert(_test_complete(&config) == ESP_OK);
        _test_expect_trace(NULL, 0U);
    }
}

static void _test_sleep_recovery_matrix(void)
{
    static const test_call_t recovery_calls[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_TIME_RESUME,
        TEST_CALL_IMU_RESUME,
        TEST_CALL_AUDIO_RESUME,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    static const esp_err_t errors[] =
    {
        ESP_ERR_INVALID_STATE,
        ESP_ERR_TIMEOUT,
        ESP_FAIL,
        ESP_ERR_NO_MEM,
        ESP_ERR_INVALID_ARG,
        ESP_ERR_INVALID_SIZE,
        ESP_ERR_INVALID_RESPONSE,
    };

    for (unsigned mask = 0U;
            mask < (1U << TEST_ARRAY_SIZE(recovery_calls)); ++mask)
    {
        _test_reset();
        system_pm_config_t config = _test_build_config(true, true, true, true);
        _test_clear_trace();
        assert(_test_prepare(&config) == ESP_OK);
        for (size_t bit = 0; bit < TEST_ARRAY_SIZE(recovery_calls); ++bit)
        {
            if ((mask & (1U << bit)) != 0U)
            {
                _test_fail_once(recovery_calls[bit], errors[bit]);
            }
        }

        esp_err_t expected_result = ESP_OK;
        for (size_t bit = 0; bit < TEST_ARRAY_SIZE(errors); ++bit)
        {
            if ((mask & (1U << bit)) != 0U)
            {
                expected_result = errors[bit];
                break;
            }
        }
        _test_clear_trace();
        assert(_test_complete(&config) == expected_result);
        _test_expect_trace(recovery_calls,
                           TEST_ARRAY_SIZE(recovery_calls));

        test_call_t retry[TEST_ARRAY_SIZE(recovery_calls)];
        size_t retry_count = 0U;
        for (size_t bit = 0; bit < TEST_ARRAY_SIZE(recovery_calls); ++bit)
        {
            if ((mask & (1U << bit)) != 0U)
            {
                retry[retry_count++] = recovery_calls[bit];
            }
        }
        _test_clear_trace();
        assert(_test_complete(&config) == ESP_OK);
        _test_expect_trace(retry, retry_count);
    }
}

static void _test_pending_recovery_before_prepare(void)
{
    _test_reset();
    system_pm_config_t config = _test_build_config(true, true, true, true);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    _test_fail_once(TEST_CALL_INPUT_COMPLETE, ESP_ERR_TIMEOUT);
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_ERR_TIMEOUT);

    _test_fail_once(TEST_CALL_INPUT_COMPLETE, ESP_FAIL);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_FAIL);
    const test_call_t blocked[] = {TEST_CALL_INPUT_COMPLETE};
    _test_expect_trace(blocked, TEST_ARRAY_SIZE(blocked));

    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t recovered[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_AUDIO_SUSPEND,
        TEST_CALL_IMU_SUSPEND,
        TEST_CALL_TIME_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(recovered, TEST_ARRAY_SIZE(recovered));
    assert(_test_complete(&config) == ESP_OK);

    _test_reset();
    config = _test_build_config(true, true, true, true);
    _test_fail_once(TEST_CALL_WIFI_SUSPEND, ESP_FAIL);
    _test_fail_once(TEST_CALL_WIFI_RESUME, ESP_ERR_TIMEOUT);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_FAIL);
    const test_call_t initial[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_WIFI_SUSPEND,
        TEST_CALL_WIFI_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(initial, TEST_ARRAY_SIZE(initial));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t retry[] = {TEST_CALL_WIFI_RESUME};
    _test_expect_trace(retry, TEST_ARRAY_SIZE(retry));
}

static void _test_device_link_standby_participant(void)
{
    _test_reset();
    system_pm_config_t config = _test_build_config(false, false, false, false);
    app_runtime_pm_set_device_link_participant(true);
    s_test.device_link_active = true;
    assert(!config.commit_guard(57U, config.commit_context));
    assert(s_test.commit_generation == 0U);
    s_test.device_link_active = false;
    assert(config.commit_guard(58U, config.commit_context));
    assert(s_test.commit_generation == 58U);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_OK);
    const test_call_t prepare[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_DEVICE_LINK_SUSPEND,
        TEST_CALL_POWER_SUSPEND,
        TEST_CALL_INPUT_PREPARE,
        TEST_CALL_PREPARE_GUARD,
    };
    _test_expect_trace(prepare, TEST_ARRAY_SIZE(prepare));

    /* A radio transition after admission must still cancel the commit.
     * The normal completion path then rolls back every suspended service. */
    s_test.device_link_active = true;
    assert(!config.commit_guard(59U, config.commit_context));
    assert(s_test.commit_generation == 58U);
    s_test.device_link_active = false;
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    const test_call_t complete[] =
    {
        TEST_CALL_INPUT_COMPLETE,
        TEST_CALL_POWER_RESUME,
        TEST_CALL_DEVICE_LINK_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(complete, TEST_ARRAY_SIZE(complete));

    _test_fail_once(TEST_CALL_DEVICE_LINK_SUSPEND, ESP_ERR_INVALID_STATE);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_ERR_INVALID_STATE);
    const test_call_t blocked[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_DEVICE_LINK_SUSPEND,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(blocked, TEST_ARRAY_SIZE(blocked));

    /* A timed-out suspend must fail standby preparation but keep the
     * resume obligation armed, so the rollback undoes the late command:
     * the rollback resumes Device Link immediately (worker FIFO), leaving
     * nothing for a later wake to resume. */
    _test_fail_once(TEST_CALL_DEVICE_LINK_SUSPEND, ESP_ERR_TIMEOUT);
    _test_clear_trace();
    assert(_test_prepare(&config) == ESP_ERR_TIMEOUT);
    const test_call_t timed_out[] =
    {
        TEST_CALL_CHORE_SUSPEND,
        TEST_CALL_DEVICE_LINK_SUSPEND,
        TEST_CALL_DEVICE_LINK_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(timed_out, TEST_ARRAY_SIZE(timed_out));
    _test_clear_trace();
    assert(_test_complete(&config) == ESP_OK);
    _test_expect_trace(NULL, 0U);
}

static bool s_console_open;
static bool s_console_asleep;

static bool _console_active(void)
{
    return s_console_open;
}

static void _set_console_sleep(bool sleep)
{
    assert(sleep != s_console_asleep);
    s_console_asleep = sleep;
}

static void _test_wrist_and_timer_wake(void)
{
    _test_reset();
    const uint64_t boot = UINT64_C(1) << 61;
    const uint64_t key = (UINT64_C(1) << 7) | boot;
    const uint64_t sensor = UINT64_C(1) << 2;
    s_test.wake_descriptor = (bsp_wakeup_descriptor_t)
    {
        .gpio_mask = key | sensor,
        .active_low_mask = key | sensor,
        .wrist_mask = sensor,
        .digital_mask = boot,
    };
    system_pm_config_t config = _test_build_config(false, true, true, false);
    assert(config.wake_source_count == 3 && config.wake_sources[2].gpio_num == 61);
    assert(config.wake_sources[2].digital && !config.wake_sources[1].digital);
    s_test.power_ops.console_active = _console_active;
    s_test.power_ops.set_console_sleep = _set_console_sleep;
    assert(app_runtime_pm_prepare_power(BSP_CAPABILITY_POWER | BSP_CAPABILITY_MOTOR) == ESP_OK);
    app_runtime_pm_set_imu_participant(true);
    app_manager_pm_callbacks_t callbacks = app_runtime_pm_get_callbacks();
    callbacks.state_changed(APP_MANAGER_PM_SCREEN_OFF, false);
    assert(s_display == POWER_MODE_SCREEN_OFF && !s_wrist_armed);
    system_pm_wake_plan_t plan = {.gpio_mask = key | sensor};
    config.plan_wake(&plan, config.sleep_hook_context);
    assert(plan.gpio_mask == key && plan.deadline_us == 0);

    s_haptics = true;
    callbacks.state_changed(APP_MANAGER_PM_SCREEN_OFF, true);
    plan.gpio_mask = key | sensor;
    config.plan_wake(&plan, config.sleep_hook_context);
    assert(plan.gpio_mask == (key | sensor) && plan.deadline_us == 2345678);
    const app_manager_standby_ops_t standby = app_runtime_pm_get_standby_ops();
    s_vibrating = true;
    assert(!standby.is_standby_allowed());
    s_vibrating = false;
    s_console_open = true;
    assert(!standby.is_standby_allowed() && !config.commit_guard(12, NULL));
    s_console_open = false;
    assert(standby.is_standby_allowed());
    assert(_test_complete(&config) == ESP_OK && !s_console_asleep);
    config.commit_callback(12, NULL);
    assert(s_console_asleep);
    assert(_test_complete(&config) == ESP_OK && !s_console_asleep);
    assert(_test_complete(&config) == ESP_OK && !s_console_asleep);

    _test_clear_trace();
    system_pm_wake_event_t event = {.reason = SYSTEM_PM_WAKE_REASON_TIMER, .sleep_us = 123456};
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_TIMER && s_background == 1 && s_refresh == 1);
    event.reason = SYSTEM_PM_WAKE_REASON_GPIO;
    event.gpio_wakeup_mask = sensor;
    assert(config.wake_sources[0].gpio_num == 2 && config.wake_sources[0].confirm);
    assert(!config.wake_sources[0].confirm());
    event.gpio_num = SYSTEM_PM_WAKE_SOURCE_NONE;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_OTHER && s_background == 2);
    s_wrist_confirmed = true;
    assert(config.wake_sources[0].confirm());
    event.gpio_num = 2;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_WRIST);
    event.gpio_wakeup_mask = UINT64_C(1) << 7;
    event.gpio_num = 7;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_KEY && s_background == 2 && s_refresh == 4);
    event.gpio_wakeup_mask = boot;
    event.gpio_num = 61;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_KEY && s_background == 2 && s_refresh == 5);
    event.reason = SYSTEM_PM_WAKE_REASON_SLEEP_ERROR;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_FAILED && s_background == 3);
    event.complete_result = ESP_ERR_INVALID_STATE;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_FAILED && s_background == 3);
    event.gpio_wakeup_mask = sensor;
    event.gpio_num = SYSTEM_PM_WAKE_SOURCE_NONE;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_FAILED && s_background == 4);
    event.gpio_num = 2;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_FAILED && s_background == 4 && s_refresh == 9);
    event.gpio_wakeup_mask = 0;
    event.gpio_num = SYSTEM_PM_WAKE_SOURCE_NONE;
    config.wake_callback(&event, NULL);
    assert(s_reason == POWER_WAKE_FAILED && s_background == 5 && s_refresh == 10);
    const test_call_t wakes[] =
    {
        TEST_CALL_SYSTEM_WAKE, TEST_CALL_SYSTEM_WAKE, TEST_CALL_SYSTEM_WAKE,
        TEST_CALL_SYSTEM_WAKE, TEST_CALL_SYSTEM_WAKE
    };
    _test_expect_trace(wakes, TEST_ARRAY_SIZE(wakes));
    _test_clear_trace();
    _test_fail_once(TEST_CALL_IMU_RESUME, ESP_FAIL);
    callbacks.state_changed(APP_MANAGER_PM_ACTIVE, true);
    assert(s_display == POWER_MODE_ACTIVE);
    const test_call_t resume[] = {TEST_CALL_IMU_RESUME, TEST_CALL_IMU_RESUME};
    _test_expect_trace(resume, TEST_ARRAY_SIZE(resume));
}

#if CONFIG_IDF_TARGET_ESP32S31
extern int64_t host_timer_now_us;

static const uint64_t s_ai = UINT64_C(1) << 7;
static const uint64_t s_boot = UINT64_C(1) << 61;
static const uint64_t s_sensor = UINT64_C(1) << 2;
static app_product_config_t s_product;
static timer_service_snapshot_t s_timers;
static connectivity_manager_status_snapshot_t s_wifi;
static device_link_service_status_t s_link;
static bool s_retention;
static bool s_usb_host;
static bool s_automatic;
static bool s_idle;
static bool s_wifi_paused;
static bool s_leased;
static bool s_held;
static unsigned s_flushes;
static unsigned s_windows;
static esp_err_t s_begin_result;
static esp_err_t s_end_result;
static esp_err_t s_flush_result;
static esp_err_t s_sync_result;
static esp_err_t s_hold_result;

int esp_reset_reason(void)
{
    return ESP_RST_DEEPSLEEP;
}

uint32_t esp_sleep_get_wakeup_causes(void)
{
    return BIT(ESP_SLEEP_WAKEUP_EXT1);
}

uint64_t esp_sleep_get_ext1_wakeup_status(void)
{
    return s_ai;
}

const app_product_config_t *app_product_config_get(void)
{
    return &s_product;
}

int32_t app_manager_pm_get_standby_delay_ms(void)
{
    return 5000;
}

bool app_manager_pm_can_deep_sleep(void)
{
    return !s_retention;
}

bool bsp_usb_bus_active(void)
{
    return s_usb_host;
}

esp_err_t timer_service_get_snapshot(timer_service_snapshot_t *snapshot)
{
    *snapshot = s_timers;
    return ESP_OK;
}

time_service_quality_t time_service_get_quality(void)
{
    return TIME_SERVICE_QUALITY_INVALID;
}

esp_err_t battery_service_flush(uint32_t timeout_ms)
{
    assert(timeout_ms == 250 && !s_leased);
    ++s_flushes;
    return s_flush_result;
}

static bool _mounted(void)
{
    return true;
}

static esp_err_t _sync_storage(void)
{
    assert(s_leased && !s_held);
    return s_sync_result;
}

const bsp_media_ops_t *bsp_hal_get_media(void)
{
    static const bsp_media_ops_t ops = {.is_mounted = _mounted, .sync = _sync_storage};
    return &ops;
}

esp_err_t sd_storage_service_shutdown_acquire(sd_storage_service_usage_t *usage)
{
    assert(!s_leased && !usage->token);
    s_leased = true;
    usage->token = 25;
    return ESP_OK;
}

esp_err_t sd_storage_service_usage_release(const sd_storage_service_usage_t *usage)
{
    assert(s_leased && usage->token == 25 && !s_held);
    s_leased = false;
    return ESP_OK;
}

esp_err_t bsp_mosaico_prepare_deep_sleep(uint64_t *mask)
{
    assert((*mask & s_ai) && s_leased && !s_held);
    s_held = s_hold_result == ESP_OK;
    return s_hold_result;
}

void bsp_mosaico_abort_deep_sleep(void)
{
    assert(s_held);
    s_held = false;
}

esp_err_t camera_service_get_status(camera_service_status_t *status)
{
    status->state = CAMERA_SERVICE_IDLE;
    return ESP_OK;
}

bool device_link_service_can_idle(void)
{
    return s_link.bound && !s_link.activity_flags;
}

esp_err_t device_link_service_get_status(device_link_service_status_t *status)
{
    *status = s_link;
    return ESP_OK;
}

esp_err_t connectivity_manager_get_status(connectivity_manager_status_snapshot_t *status)
{
    *status = s_wifi;
    return ESP_OK;
}

void connectivity_manager_set_idle(bool idle)
{
    assert(s_wifi_paused != idle);
    s_wifi_paused = idle;
}

esp_err_t power_service_get_gauge(power_gauge_snapshot_t *gauge)
{
    (void)gauge;
    return ESP_FAIL;
}

void power_service_begin_idle(void)
{
    assert(s_idle);
}

void power_service_record_idle(int64_t us)
{
    assert(us == 123456 && !s_idle);
    ++s_windows;
}

bool system_pm_idle_available(void)
{
    return s_automatic;
}

esp_err_t system_pm_idle_begin(uint64_t pins)
{
    assert(s_automatic && !s_idle && s_console_asleep);
    assert(pins == (s_ai | s_boot | (s_wrist_armed ? s_sensor : 0)));
    s_idle = s_begin_result == ESP_OK;
    return s_begin_result;
}

esp_err_t system_pm_idle_end(system_pm_idle_stats_t *stats)
{
    assert(s_idle && s_console_asleep);
    if (s_end_result == ESP_OK)
    {
        s_idle = false;
        stats->sleep_us = 123456;
        stats->elapsed_us = 129000;
    }
    return s_end_result;
}

static system_pm_config_t _mosaico_config(void)
{
    _test_reset();
    s_test.wake_descriptor = (bsp_wakeup_descriptor_t)
    {
        .gpio_mask = s_ai | s_boot | s_sensor,
        .active_low_mask = s_ai | s_boot | s_sensor,
        .wrist_mask = s_sensor,
        .digital_mask = s_boot,
    };
    s_test.power_ops.console_active = _console_active;
    s_test.power_ops.set_console_sleep = _set_console_sleep;
    system_pm_config_t config = _test_build_config(false, true, false, false);
    assert(app_runtime_pm_prepare_power(BSP_CAPABILITY_POWER | BSP_CAPABILITY_MOTOR) == ESP_OK);
    app_runtime_pm_open_admission();
    return config;
}

static void _test_mosaico_connected(void)
{
    const system_pm_config_t config = _mosaico_config();
    const app_manager_pm_callbacks_t cb = app_runtime_pm_get_callbacks();
    const app_manager_standby_ops_t ops = app_runtime_pm_get_standby_ops();
    app_runtime_pm_set_connectivity_participant(true);
    app_runtime_pm_set_device_link_participant(true);
    cb.state_changed(APP_MANAGER_PM_SCREEN_OFF, true);
    s_usb_host = true;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!ops.is_standby_allowed() && !config.commit_guard(1, NULL));
    assert(cb.idle(APP_MANAGER_IDLE_MANUAL) == ESP_OK);
    assert(ops.is_standby_allowed() && config.commit_guard(1, NULL));
    s_console_open = true;
    assert(!ops.is_standby_allowed() && !config.commit_guard(1, NULL));
    s_console_open = false;
    s_usb_host = false;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(ops.request_standby() == ESP_OK);
    s_usb_host = true;
    assert(!config.commit_guard(1, NULL));
    s_usb_host = false;

    s_wifi.wifi_enabled = true;
    s_wifi.ipv4_address = 1;
    network_service_set_wifi(1);
    assert(!ops.is_standby_allowed());
    s_test.device_link_active = true;
    s_link.bound = true;
    s_link.authenticated = true;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && !s_console_asleep && !s_wifi_paused);
    s_automatic = true;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && !s_console_asleep && !s_wifi_paused);
    assert(network_service_acquire(0).route == NETWORK_ROUTE_WIFI);
    s_wifi.profile_persisted = true;
    s_begin_result = ESP_FAIL;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && !s_console_asleep && !s_wifi_paused);
    s_begin_result = ESP_OK;
    network_service_set_phone(true, false);
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(s_idle && s_console_asleep && s_wifi_paused);
    assert(!ops.is_standby_allowed());
    s_wifi.ipv4_address = 0;
    network_service_set_wifi(0);
    const network_status_t phone = network_service_request_begin(0);
    assert(phone.route == NETWORK_ROUTE_PHONE);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_NETWORK;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && s_console_asleep && s_wifi_paused && s_windows == 1);
    assert(network_service_get_status().generation == phone.generation);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_FILE | BLE_RUNTIME_ACTIVITY_NETWORK;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && s_console_asleep && s_wifi_paused && s_windows == 1);
    network_service_request_end(phone.route);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_FILE;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && s_console_asleep && s_wifi_paused && s_windows == 1);
    s_link.activity_flags = 0;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(s_idle && s_console_asleep && s_wifi_paused);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_FILE;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && s_console_asleep && s_wifi_paused && s_windows == 2);
    s_link.activity_flags = 0;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(s_idle && s_console_asleep && s_wifi_paused);
    s_end_result = ESP_FAIL;
    assert(cb.idle(APP_MANAGER_IDLE_EXIT) == ESP_FAIL);
    assert(s_idle && s_console_asleep && s_wifi_paused);
    s_end_result = ESP_OK;
    network_service_set_phone(false, false);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_FILE;
    assert(network_service_request_begin(0).route == NETWORK_ROUTE_OFFLINE);
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && !s_console_asleep && !s_wifi_paused && s_windows == 3);
    s_link.activity_flags = 0;
    host_timer_now_us = 30000000;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(s_idle && s_wifi_paused);
    s_link.activity_flags = BLE_RUNTIME_ACTIVITY_FILE;
    assert(cb.idle(APP_MANAGER_IDLE_TIMED) == ESP_OK);
    assert(!s_idle && s_console_asleep && s_wifi_paused);
    assert(cb.idle(APP_MANAGER_IDLE_EXIT) == ESP_OK);
    assert(!s_idle && !s_console_asleep && !s_wifi_paused && s_windows == 4);
    s_link.activity_flags = 0;
    network_service_reset();
}

static system_pm_wake_plan_t _wake_plan(const system_pm_config_t *config)
{
    system_pm_wake_plan_t plan = {.gpio_mask = s_ai | s_boot | s_sensor};
    config->plan_wake(&plan, config->sleep_hook_context);
    return plan;
}

static void _test_mosaico_deep(void)
{
    const system_pm_config_t config = _mosaico_config();
    const app_manager_pm_callbacks_t cb = app_runtime_pm_get_callbacks();
    app_runtime_pm_set_battery_participant(true);
    s_product.deep_sleep_after_ms = 1800000;
    s_haptics = false;
    host_timer_now_us = 1000000;
    const int64_t threshold = host_timer_now_us + INT64_C(1800000000);
    cb.state_changed(APP_MANAGER_PM_SCREEN_OFF, true);
    assert(_wake_plan(&config).deadline_us == threshold);
    s_timers.countdown_state = TIMER_SERVICE_RUNNING;
    s_timer_deadline_us = threshold - 5000000;
    assert(_wake_plan(&config).deadline_us == threshold);
    s_haptics = true;
    assert(_wake_plan(&config).deadline_us == s_timer_deadline_us);
    s_haptics = false;
    host_timer_now_us = threshold;
    s_timer_deadline_us = threshold + 6000000;
    assert(_wake_plan(&config).deadline_us == s_timer_deadline_us);
    s_timers.countdown_state = TIMER_SERVICE_IDLE;
    s_timers.stopwatch_state = TIMER_SERVICE_PAUSED;
    assert(_test_prepare(&config) == ESP_OK && !s_flushes);
    assert(!_wake_plan(&config).deadline_us);
    assert(_test_complete(&config) == ESP_OK);
    s_timers.stopwatch_state = TIMER_SERVICE_IDLE;
    s_retention = true;
    assert(_test_prepare(&config) == ESP_OK && !s_flushes);
    assert(!_wake_plan(&config).deep_sleep && !_wake_plan(&config).deadline_us);
    assert(_test_complete(&config) == ESP_OK);
    s_retention = false;

    const int delays[] = {30, 120, 600, 600, 600};
    for (unsigned i = 0; i < TEST_ARRAY_SIZE(delays); ++i)
    {
        _test_clear_trace();
        s_flush_result = i == 0 ? ESP_ERR_TIMEOUT : ESP_OK;
        s_sync_result = i == 1 ? ESP_FAIL : ESP_OK;
        s_hold_result = i == 2 ? ESP_ERR_INVALID_STATE : ESP_OK;
        if (i == 3)
        {
            _test_fail_once(TEST_CALL_CHORE_SUSPEND, ESP_FAIL);
        }
        if (i < 4)
        {
            assert(_test_prepare(&config) != ESP_OK);
        }
        else
        {
            assert(_test_prepare(&config) == ESP_OK && s_leased && s_held);
            assert(_wake_plan(&config).deep_sleep);
            s_timers.focus_state = TIMER_SERVICE_RUNNING;
            assert(!config.commit_guard(2, NULL));
            s_timers.focus_state = TIMER_SERVICE_IDLE;
        }
        assert(_test_complete(&config) == ESP_OK && !s_held && !s_leased);
        cb.state_changed(APP_MANAGER_PM_SCREEN_OFF, true);
        const int64_t retry = host_timer_now_us + delays[i] * INT64_C(1000000);
        host_timer_now_us += 5000000;
        assert(_test_prepare(&config) == ESP_OK && s_flushes == i + 1);
        assert(!_wake_plan(&config).deep_sleep && _wake_plan(&config).deadline_us == retry);
        assert(_test_complete(&config) == ESP_OK);
        host_timer_now_us = retry;
    }
    cb.state_changed(APP_MANAGER_PM_ACTIVE, true);
    cb.state_changed(APP_MANAGER_PM_SCREEN_OFF, true);
    assert(_wake_plan(&config).deadline_us == host_timer_now_us + INT64_C(1800000000));
    host_timer_now_us = _wake_plan(&config).deadline_us;
    app_runtime_pm_set_battery_participant(false);
    assert(_test_prepare(&config) == ESP_OK && s_flushes == TEST_ARRAY_SIZE(delays));
    assert(_wake_plan(&config).deep_sleep && config.commit_guard(4, NULL));
    assert(_test_complete(&config) == ESP_OK && !s_held && !s_leased);
    assert(_wake_plan(&config).deadline_us == host_timer_now_us + 30000000);
}
#endif

static void _test_standby_policy(void)
{
    timer_service_snapshot_t snapshot = {0};
    const int64_t exact = INT64_C(30) * 60 * INT64_C(1000000);
    assert(!app_standby_deep_allowed(0, exact, &snapshot));
    assert(!app_standby_deep_allowed(exact, exact - 1, &snapshot));
    assert(app_standby_deep_allowed(exact, exact, &snapshot));
    assert(!app_standby_deep_allowed(exact, exact, NULL));
    timer_service_state_t *kinds[] =
    {
        &snapshot.countdown_state, &snapshot.focus_state, &snapshot.stopwatch_state
    };
    for (size_t i = 0; i < TEST_ARRAY_SIZE(kinds); ++i)
    {
        *kinds[i] = TIMER_SERVICE_RUNNING;
        assert(!app_standby_deep_allowed(exact, exact, &snapshot));
        *kinds[i] = TIMER_SERVICE_PAUSED;
        assert(!app_standby_deep_allowed(exact, exact, &snapshot));
        *kinds[i] = TIMER_SERVICE_COMPLETED;
        assert(app_standby_deep_allowed(exact, exact, &snapshot));
    }
    assert(app_standby_deadline(500, 300, 100) == 300);
    assert(app_standby_deadline(300, 500, 100) == 300);
    assert(app_standby_deadline(500, 0, 100) == 500);
    assert(app_standby_deadline(100, 0, 100) == 0);
    assert(app_standby_deadline(50, 0, 100) == 0);
    assert(app_standby_deadline(50, 300, 100) == 300);
}

int main(void)
{
    /* A P4 shutdown drains the same services without requiring a sleep
     * descriptor, pausing physical keys or entering light sleep. An active
     * link can veto standby but still allows explicit shutdown. */
    _test_reset();
    app_runtime_pm_set_camera_participant(true);
    app_runtime_pm_set_device_link_participant(true);
    s_test.device_link_active = true;
    assert(app_runtime_pm_prepare_shutdown(1000000) == ESP_OK);
    assert(app_runtime_pm_restore_shutdown() == ESP_OK);
    const test_call_t shutdown[] =
    {
        TEST_CALL_CHORE_SUSPEND, TEST_CALL_CAMERA_SUSPEND,
        TEST_CALL_DEVICE_LINK_PREPARE_SHUTDOWN,
        TEST_CALL_POWER_SUSPEND, TEST_CALL_POWER_RESUME,
        TEST_CALL_DEVICE_LINK_RESUME, TEST_CALL_CAMERA_RESUME,
        TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(shutdown, TEST_ARRAY_SIZE(shutdown));

    _test_reset();
    app_runtime_pm_set_camera_participant(true);
    app_runtime_pm_set_device_link_participant(true);
    s_test.device_link_active = true;
    _test_fail_once(TEST_CALL_CAMERA_SUSPEND, ESP_ERR_TIMEOUT);
    _test_clear_trace();
    assert(app_runtime_pm_prepare_shutdown(1000000) == ESP_ERR_TIMEOUT);
    const test_call_t camera_timeout[] =
    {
        TEST_CALL_CHORE_SUSPEND, TEST_CALL_CAMERA_SUSPEND,
        TEST_CALL_CAMERA_RESUME, TEST_CALL_CHORE_RESUME,
    };
    _test_expect_trace(camera_timeout, TEST_ARRAY_SIZE(camera_timeout));
    _test_clear_trace();
    assert(app_runtime_pm_restore_shutdown() == ESP_OK);
    _test_expect_trace(NULL, 0U);
    _test_clear_trace();
    assert(app_runtime_pm_prepare_shutdown(1000000) == ESP_OK);
    assert(app_runtime_pm_restore_shutdown() == ESP_OK);
    _test_expect_trace(shutdown, TEST_ARRAY_SIZE(shutdown));
    _test_config_and_bridges();
    _test_standby_policy();
    _test_standby_admission();
    _test_standby_race();
    _test_sleep_order();
    _test_ready_audio_is_not_resumed();
    _test_error_audio_must_be_stopped();
    _test_recorder_blocks_standby();
    _test_sleep_prepare_failures();
    _test_sleep_recovery_matrix();
    _test_pending_recovery_before_prepare();
    _test_device_link_standby_participant();
    _test_wrist_and_timer_wake();
#if CONFIG_IDF_TARGET_ESP32S31
    _test_mosaico_connected();
    _test_mosaico_deep();
#endif
    app_runtime_pm_close_admission();
    app_runtime_pm_reset();
    return 0;
}
