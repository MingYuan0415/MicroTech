#define DBG_TAG "runtime_battery"
#include "mt_log.h"

#include "app_runtime_battery.h"
#include "app_manager.h"
#include "battery_service.h"
#include "recorder_service.h"

#include <stdatomic.h>

static app_manager_battery_alert_t _battery_alert(battery_alert_t alert)
{
    switch (alert)
    {
    case BATTERY_ALERT_LOW:
        return APP_MANAGER_BATTERY_LOW;
    case BATTERY_ALERT_CRITICAL:
        return APP_MANAGER_BATTERY_CRITICAL;
    case BATTERY_ALERT_FULL:
        return APP_MANAGER_BATTERY_FULL;
    default:
        return APP_MANAGER_BATTERY_NONE;
    }
}

static app_manager_battery_view_t _battery_peek(void)
{
    app_manager_battery_view_t view = {.percent = -1};
    battery_status_t status;
    if (battery_service_status(&status) == ESP_OK)
    {
        view.percent = status.percent;
        view.alert = _battery_alert(status.alert);
        view.condition = _battery_alert(status.condition);
        if (view.condition == APP_MANAGER_BATTERY_FULL ?
                !status.prefs.full_alert : !status.prefs.low_alert)
        {
            view.condition = APP_MANAGER_BATTERY_NONE;
        }
    }
    power_service_snapshot_t sample;
    power_gauge_snapshot_t gauge;
    if (power_service_get_snapshot(&sample) == ESP_OK && sample.valid &&
            sample.info.is_charging && power_service_get_gauge(&gauge) == ESP_OK)
    {
        view.approximate = gauge.profile_mismatch;
        view.full_minutes = power_service_estimate_minutes(&sample, &gauge);
    }
    return view;
}

static void _battery_shown(app_manager_battery_alert_t alert)
{
    switch (alert)
    {
    case APP_MANAGER_BATTERY_LOW:
        battery_service_ack(BATTERY_ALERT_LOW);
        break;
    case APP_MANAGER_BATTERY_CRITICAL:
        battery_service_ack(BATTERY_ALERT_CRITICAL);
        break;
    case APP_MANAGER_BATTERY_FULL:
        battery_service_ack(BATTERY_ALERT_FULL);
        break;
    default:
        return;
    }
    if (!recorder_service_is_busy())
    {
        app_manager_haptics_play(APP_MANAGER_HAPTIC_TAP);
    }
}

app_manager_battery_ops_t app_runtime_battery_ops(void)
{
    return (app_manager_battery_ops_t)
    {
        .foreground = battery_service_foreground,
        .peek = _battery_peek,
        .shown = _battery_shown,
    };
}

void app_runtime_battery_forward(const power_service_snapshot_t *sample)
{
    if (!sample || !sample->valid)
    {
        return;
    }
    power_gauge_snapshot_t gauge = {0};
    (void)power_service_get_gauge(&gauge);
    static atomic_bool logged;
    if (gauge.supported && gauge.sampled_at_ms && !atomic_exchange(&logged, true))
    {
        LOG_I("cell=%d%% %umV %dmA charge=%d full=%d gauge=0x%03x profile_mismatch=%d "
              "design=%ldmAh fcc=%ldmAh remaining=%ldmAh",
              sample->info.battery_percent, sample->info.battery_voltage_mv, sample->info.battery_current_ma,
              sample->info.is_charging, sample->info.battery_full, (unsigned)gauge.valid_mask,
              gauge.profile_mismatch, (long)gauge.values[POWER_GAUGE_DESIGN_MAH],
              (long)gauge.values[POWER_GAUGE_FULL_MAH], (long)gauge.values[POWER_GAUGE_REMAINING_MAH]);
    }
    const app_manager_charging_info_t info =
    {
        .battery_voltage_mv = sample->info.battery_voltage_mv,
        .battery_percent = sample->info.battery_percent,
        .is_charging = sample->info.is_charging,
        .is_vbus_connected = sample->info.is_vbus_connected,
        .valid = true,
    };
    const esp_err_t result = app_manager_charging_update(&info);
    if (result != ESP_OK && result != ESP_ERR_INVALID_STATE && result != ESP_ERR_NO_MEM)
    {
        LOG_W("charging update failed: %d", (int)result);
    }
}
