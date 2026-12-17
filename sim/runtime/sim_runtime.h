/** @file Simulator runtime assembly API. */
#ifndef SIM_RUNTIME_H
#define SIM_RUNTIME_H

#include "esp_err.h"
#include <stdbool.h>

/**
 * @brief Boot services, app_manager, and commit the initial app frame.
 * @param setup_complete Seed pending onboarding as completed.
 * @param direct_navigation Skip exclusive startup for an explicit CLI route.
 * @return ESP_OK on success, or the startup error.
 */
esp_err_t sim_runtime_boot(bool setup_complete, bool direct_navigation);

#endif /* SIM_RUNTIME_H */
