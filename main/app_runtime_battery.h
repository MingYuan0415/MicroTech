#ifndef __APP_RUNTIME_BATTERY_H__
#define __APP_RUNTIME_BATTERY_H__

#include "app_manager_types.h"
#include "power_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Connect foreground attribution and non-waking notices to the UI.
 * @return Callbacks for the app manager.
 */
app_manager_battery_ops_t app_runtime_battery_ops(void);

/**
 * @brief Forward a current power snapshot to the charging surface.
 * @param sample Current snapshot. NULL and invalid samples are ignored.
 */
void app_runtime_battery_forward(const power_service_snapshot_t *sample);

#ifdef __cplusplus
}
#endif

#endif
