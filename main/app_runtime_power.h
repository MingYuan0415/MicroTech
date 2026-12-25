#ifndef __APP_RUNTIME_POWER_H__
#define __APP_RUNTIME_POWER_H__

#include "app_manager_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Return the asynchronous power menu bridge. */
app_manager_power_ops_t app_runtime_power_get_ops(void);

/**
 * @brief Admit terminal actions after all runtime services have started.
 * @param recorder Whether the recording service is initialized.
 * @param music Whether the music service is initialized.
 * @param sd Whether SD storage is initialized.
 */
void app_runtime_power_open(bool recorder, bool music, bool sd);

/** @brief Close admission and join a pending power request before teardown. */
void app_runtime_power_close(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_RUNTIME_POWER_H__ */
