#include "sim_fakes_battery.h"

#include "app_storage.h"
#include "battery_history.h"
#include "time_service.h"

#include <stdlib.h>

#define SIM_DAY_MS 86400000LL

static int _sim_battery_percent(int64_t now)
{
    const int64_t last_day = 6 * SIM_DAY_MS;
    if (now < last_day)
    {
        const int day = (int)(now / SIM_DAY_MS);
        const int minute = (int)((now % SIM_DAY_MS) / 60000);
        const int wave = minute < 720 ? minute / 12 : (1440 - minute) / 12;
        return 48 + (day * 7 % 19) + wave / 2;
    }
    const int minute = (int)((now - last_day) / 60000);
    if (minute < 390)
    {
        return 64 - minute / 40;
    }
    if (minute < 435)
    {
        return 55 + (minute - 390);
    }
    if (minute < 720)
    {
        return 100 - (minute - 435) * 32 / 285;
    }
    if (minute < 765)
    {
        return 68 + (minute - 720) * 26 / 45;
    }
    return 94 - (minute - 765) * 12 / 399;
}

static bool _sim_battery_charging(int64_t now)
{
    const int minute = (int)((now - 6 * SIM_DAY_MS) / 60000);
    return (minute >= 390 && minute < 435) || (minute >= 720 && minute < 765);
}

static void _sim_battery_schedule(battery_history_t *history, int64_t now, int64_t *mark)
{
    const int slot = (int)(now / 2700000LL);
    if (now - *mark < 2700000LL)
    {
        return;
    }
    *mark = now;
    static const power_mode_t modes[] = {POWER_MODE_ACTIVE, POWER_MODE_DIM, POWER_MODE_SCREEN_OFF};
    static const char *apps[] = {"home", "settings", "camera", "weather"};
    battery_history_display(history, now, modes[slot % 3]);
    battery_history_app(history, now, apps[(slot / 2) % 4]);
}

esp_err_t sim_battery_seed_history(bool offline)
{
    size_t length = 0;
    if (app_storage_read("battery", "usage", NULL, 0, &length) != ESP_ERR_NOT_FOUND)
    {
        return ESP_OK;
    }
    const struct tm local =
    {
        .tm_year = 124, .tm_mon = 9, .tm_mday = 4, .tm_hour = 19, .tm_min = 24
    };
    esp_err_t err = offline ? ESP_OK : time_service_set_local(&local);
    if (err != ESP_OK)
    {
        return err;
    }
    battery_history_t *history = malloc(sizeof(*history));
    if (!history)
    {
        return ESP_ERR_NO_MEM;
    }
    battery_history_init(history, 0, true);
    if (!offline)
    {
        battery_history_sync(history, 0, (20000 - 6) * SIM_DAY_MS);
    }
    const int64_t end = 6 * SIM_DAY_MS + (19 * 60 + 24) * 60000LL;
    int64_t mark = -2700000LL;
    for (int64_t now = 0; now <= end; now += 10000)
    {
        _sim_battery_schedule(history, now, &mark);
        const int64_t last_minute = (now - 6 * SIM_DAY_MS) / 60000;
        if (last_minute >= 900 && last_minute < 990)
        {
            continue;
        }
        power_service_snapshot_t sample = {0};
        const bool charging = _sim_battery_charging(now);
        sample.valid = true;
        sample.sampled_at_ms = now;
        sample.info.battery_percent = _sim_battery_percent(now);
        sample.info.is_charging = charging;
        sample.info.is_discharging = !charging;
        sample.info.is_vbus_connected = charging;
#if SIM_MOSAICO
        sample.info.battery_current_valid = true;
        const int ma = charging ? 58 : history->mode == POWER_MODE_ACTIVE ? 84 :
                       history->mode == POWER_MODE_DIM ? 41 : 12;
        sample.info.battery_current_ma = charging ? ma : -ma;
        sample.battery_power_mw = (uint32_t)(ma * (3500 + sample.info.battery_percent * 7) / 1000);
#endif
        battery_history_sample(history, now, &sample);
    }
    if (offline)
    {
        const battery_checkpoint_t checkpoint =
        {
            .dated = history->saved,
            .offline = {.archive = history->relative, .end_ms = history->offset_ms + end},
        };
        err = app_storage_write("battery", "usage", &checkpoint, sizeof(checkpoint));
    }
    else
    {
        err = app_storage_write("battery", "usage", &history->saved, sizeof(history->saved));
    }
    free(history);
    return err;
}
