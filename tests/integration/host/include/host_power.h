/** @file Power fake overrides for cross-layer host tests. */
#ifndef __CROSS_LAYER_HOST_POWER_H__
#define __CROSS_LAYER_HOST_POWER_H__

#include "power_service.h"
#include <stdbool.h>

/** @brief Override the power snapshot returned by the fake service. */
void host_power_set_snapshot(const power_service_snapshot_t *snapshot);

/** @brief Report whether the charging overlay resumed the screen. */
bool host_screen_is_resumed(void);

/** @brief Mark the fake screen as suspended before the next test update. */
void host_power_reset_screen(void);

/** @brief Fail the next @p count screen-resume calls with ESP_ERR_NO_MEM. */
void host_power_fail_screen_resume(unsigned count);

/** @brief Report whether foreground magnetometer sampling is requested. */
bool host_magnetometer_active(void);

/** @brief Set the extra age in milliseconds of the cached magnetometer sample. */
void host_magnetometer_set_age_ms(uint32_t age_ms);

/** @brief Report whether battery page sampling is enabled. */
bool host_power_battery_active(void);

#endif /* __CROSS_LAYER_HOST_POWER_H__ */
