#ifndef __APP_NETWORK_H__
#define __APP_NETWORK_H__

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Prepare callbacks before starting the BLE host.
 * @return ESP_OK or a registration/allocation error.
 */
esp_err_t app_network_start(void);

/**
 * @brief Deliver retained levels once service initialization is complete.
 * @param music Music service was initialized.
 * @param needs_time Weather endpoint requires TLS.
 * @return ESP_OK or a worker creation error.
 */
esp_err_t app_network_activate(bool music, bool needs_time);

/**
 * @brief Accept a Wi-Fi status snapshot from the policy worker or startup read.
 * @param generation Connectivity snapshot generation.
 * @param ipv4 Current address or zero.
 */
void app_network_wifi(uint64_t generation, uint32_t ipv4);

/** @brief Re-evaluate TLS readiness after a clock quality event. */
void app_network_clock_changed(void);

/**
 * @brief Defer background weather during an exclusive file session.
 * @param active True while the file worker owns the only CoC.
 */
void app_network_file_activity(bool active);

/** @brief Drain the worker before stopping any consumers. */
void app_network_quiesce(void);

/** @brief Release callbacks after the BLE host and all producers have stopped. */
void app_network_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_NETWORK_H__ */
