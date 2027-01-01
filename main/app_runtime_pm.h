#ifndef __APP_RUNTIME_PM_H__
#define __APP_RUNTIME_PM_H__

#include "app_manager_types.h"
#include "bsp_hal.h"
#include "esp_err.h"
#include "system_pm.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Reset runtime PM bridges after standby admission has closed.
 */
void app_runtime_pm_reset(void);

#if CONFIG_IDF_TARGET_ESP32S31
/** @brief Check the retained time quality on cold wake before time-service startup. */
bool app_runtime_pm_retained_clock(void);
#endif

/**
 * @brief Close standby admission and wait for admitted requests to leave.
 */
void app_runtime_pm_close_admission(void);

/**
 * @brief Open standby admission after runtime startup commits.
 */
void app_runtime_pm_open_admission(void);

/**
 * @brief Suspend service participants while keeping input and display available.
 * @param deadline_us Absolute monotonic deadline in microseconds.
 * @return ESP_OK on success, or the first suspend error after rollback.
 */
esp_err_t app_runtime_pm_prepare_shutdown(int64_t deadline_us);

/** @brief Resume services if a terminal power action returned. */
esp_err_t app_runtime_pm_restore_shutdown(void);

/**
 * @brief Build the system PM configuration from registered BSP operations.
 *
 * @param config receives the complete system PM configuration.
 * @param system_pm_supported is true when CPU light sleep is required and an
 *        empty wake-source set must fail startup; false when the board may
 *        deliberately degrade to the app-manager screen-off path.
 *
 * @return ESP_OK on success, otherwise an ESP-IDF error.
 */
esp_err_t app_runtime_pm_build_system_config(system_pm_config_t *config,
        bool system_pm_supported);

/**
 * @brief Return the input bridge used by the application manager.
 *
 * @return Application-manager input operations.
 */
app_manager_input_ops_t app_runtime_pm_get_input_ops(void);

/**
 * @brief Return the standby bridge used by the application manager.
 *
 * @return Application-manager standby operations.
 */
app_manager_standby_ops_t app_runtime_pm_get_standby_ops(void);

/** @brief Bind display state accounting and the optional gesture source. */
app_manager_pm_callbacks_t app_runtime_pm_get_callbacks(void);

/**
 * @brief Register available BSP power operations with the power service.
 *
 * @param capabilities identifies the initialized BSP capabilities.
 *
 * @return ESP_OK when registration is complete, otherwise an ESP-IDF error.
 */
esp_err_t app_runtime_pm_prepare_power(bsp_capabilities_t capabilities);

/**
 * @brief Clear the power bridge after power-service shutdown.
 */
void app_runtime_pm_clear_power(void);

/**
 * @brief Set whether connectivity participates in sleep transactions.
 *
 * @param enabled is true while the runtime owns connectivity resources.
 */
void app_runtime_pm_set_connectivity_participant(bool enabled);

/** @brief Set whether the Device Link BLE service participates in standby. */
void app_runtime_pm_set_device_link_participant(bool enabled);

/** @brief Set whether the camera worker participates in sleep transactions. */
void app_runtime_pm_set_camera_participant(bool enabled);

/** @brief Set whether the IMU worker participates in sleep transactions. */
void app_runtime_pm_set_imu_participant(bool enabled);

/** @brief Set whether audio streaming participates in sleep transactions. */
void app_runtime_pm_set_audio_participant(bool enabled);

/** @brief Set whether RTC polling participates in sleep transactions. */
void app_runtime_pm_set_time_participant(bool enabled);

/** @brief Include battery history in the cold-sleep flush after successful startup. */
void app_runtime_pm_set_battery_participant(bool enabled);

/** @brief Set whether weather acquisition participates in standby. */
void app_runtime_pm_set_weather_participant(bool enabled);

/**
 * @brief Set whether the file service participates in standby.
 *
 * While enabled, a pending file request or a maintenance operation blocks
 * standby admission.
 */
void app_runtime_pm_set_file_participant(bool enabled);

/**
 * @brief Detach BSP-backed input state after BSP shutdown.
 */
void app_runtime_pm_detach_bsp(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_RUNTIME_PM_H__ */
