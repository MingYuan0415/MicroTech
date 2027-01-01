#ifndef __APP_STANDBY_POLICY_H__
#define __APP_STANDBY_POLICY_H__

#include "timer_service.h"

/** @brief A cold boot would discard both running and paused timer sessions. */
static inline bool app_standby_timer_active(timer_service_state_t state)
{
    return state == TIMER_SERVICE_RUNNING || state == TIMER_SERVICE_PAUSED;
}

/** @brief Require a known timer state before discarding volatile application state. */
static inline bool app_standby_deep_allowed(int64_t deadline_us, int64_t now_us,
        const timer_service_snapshot_t *timers)
{
    return deadline_us > 0 && now_us >= deadline_us && timers &&
           !app_standby_timer_active(timers->countdown_state) &&
           !app_standby_timer_active(timers->focus_state) &&
           !app_standby_timer_active(timers->stopwatch_state);
}

/** @brief Wake for the earlier of a timer and the first deep-sleep evaluation. */
static inline int64_t app_standby_deadline(int64_t deep_us, int64_t timer_us, int64_t now_us)
{
    if (deep_us > now_us && (!timer_us || deep_us < timer_us))
    {
        return deep_us;
    }
    return timer_us;
}

#endif /* __APP_STANDBY_POLICY_H__ */
