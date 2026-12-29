#pragma once

#include "app_manager.h"
#include "power_service.h"
#include "timer_service.h"

/** @brief Map App Manager interaction semantics to the power worker. */
static inline void app_runtime_haptic_output(app_manager_haptic_t effect, uint8_t strength)
{
    static const power_haptic_t effects[] =
    {
        [APP_MANAGER_HAPTIC_STOP] = POWER_HAPTIC_STOP,
        [APP_MANAGER_HAPTIC_TAP] = POWER_HAPTIC_TAP,
        [APP_MANAGER_HAPTIC_CONFIRM] = POWER_HAPTIC_CONFIRM,
        [APP_MANAGER_HAPTIC_ALERT] = POWER_HAPTIC_ALERT,
    };
    if ((unsigned)effect < sizeof(effects) / sizeof(effects[0]))
    {
        (void)power_service_haptic_request(effects[effect], strength);
    }
}

/** @brief Deliver completion even when the timer page is in the background. */
static inline void app_runtime_timer_completed(const timer_service_completion_event_t *event,
        void *context)
{
    (void)event;
    (void)context;
    app_manager_haptics_play(APP_MANAGER_HAPTIC_ALERT);
}
