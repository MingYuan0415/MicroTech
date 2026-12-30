#ifndef __SIM_FAKES_BATTERY_H__
#define __SIM_FAKES_BATTERY_H__

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Seed deterministic seven-day battery history when no record exists.
 * @param offline Seed a separate undated window.
 * @return ESP_OK when skipped or seeded, otherwise the clock, allocation or storage error.
 */
esp_err_t sim_battery_seed_history(bool offline);

#ifdef __cplusplus
}
#endif

#endif
