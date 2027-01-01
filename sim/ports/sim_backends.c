/** @file Scriptable fake hardware backends for real middleware services.
 *
 * The services themselves (power_service, imu_service, ...) are the real
 * sources; only their ops tables are faked here, mirroring bsp ops shapes.
 * M6's Agent sim.set_* commands route into these setters.
 */
#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <pthread.h>
#include "sim_backends.h"
#include "imu_service.h"
#include "power_service.h"
#if SIM_MOSAICO
    #include "sim_fakes_compass.h"
    #define SIM_GAUGE_DESIGN_MAH 65U
    #define SIM_GAUGE_INITIAL_FCC_MAH 75U
#endif

/* ------------------------------------------------------------ power (PMU) */

static pthread_mutex_t s_power_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_power_available = true;
static uint16_t s_eta = 36;
static uint32_t s_gauge_mask = (1U << POWER_GAUGE_COUNT) - 1;
static power_info_t s_power =
{
    .battery_voltage_mv = 3920,
    .battery_percent = 82,
    .is_discharging = true,
#if SIM_MOSAICO
    .battery_current_valid = true,
    .battery_current_ma = -86,
#else
    .pmu_present = true,
    .charge_phase = POWER_CHARGE_STOPPED,
    .system_voltage_mv = 3640,
    .pmu_temperature_valid = true,
    .pmu_temperature_decic = 286,
#endif
};

static esp_err_t _power_get_info(power_info_t *info)
{
    pthread_mutex_lock(&s_power_lock);
    *info = s_power;
    const bool available = s_power_available;
    pthread_mutex_unlock(&s_power_lock);
    return available ? ESP_OK : ESP_FAIL;
}

#if SIM_MOSAICO
static esp_err_t _sim_gauge_read(power_gauge_metric_t metric, int32_t *value)
{
    pthread_mutex_lock(&s_power_lock);
    const power_info_t info = s_power;
    const uint16_t eta = s_eta;
    const uint32_t mask = s_gauge_mask;
    pthread_mutex_unlock(&s_power_lock);
    if ((unsigned)metric >= POWER_GAUGE_COUNT || !(mask & (1U << metric)) ||
            (metric == POWER_GAUGE_EMPTY_MIN && (!info.is_discharging || !eta)) ||
            (metric == POWER_GAUGE_FULL_MIN && (!info.is_charging || !eta)))
    {
        return ESP_ERR_NOT_FOUND;
    }
    const char *profile = getenv("SIM_BATTERY_PROFILE");
    const bool unmatched = profile && strcmp(profile, "default") == 0;
    const int full = unmatched ? 3000 : SIM_GAUGE_INITIAL_FCC_MAH;
    const int32_t readings[POWER_GAUGE_COUNT] =
    {
        [POWER_GAUGE_REMAINING_MAH] = (info.battery_percent * full + 50) / 100,
        [POWER_GAUGE_FULL_MAH] = full,
        [POWER_GAUGE_AVERAGE_MA] = info.battery_current_ma,
        [POWER_GAUGE_EMPTY_MIN] = eta,
        [POWER_GAUGE_FULL_MIN] = eta,
        [POWER_GAUGE_AVERAGE_MW] = info.battery_current_ma * info.battery_voltage_mv / 1000,
        [POWER_GAUGE_INTERNAL_DECIC] = 284,
        [POWER_GAUGE_CYCLES] = 17,
        [POWER_GAUGE_HEALTH_PERCENT] = 100,
        [POWER_GAUGE_DESIGN_MAH] = unmatched ? 3000 : SIM_GAUGE_DESIGN_MAH,
    };
    *value = readings[metric];
    return ESP_OK;
}
#endif

const power_service_power_ops_t sim_power_ops =
{
    .get_info = _power_get_info,
#if SIM_MOSAICO
    .read_gauge = _sim_gauge_read,
    .gauge_design_mah = SIM_GAUGE_DESIGN_MAH,
#endif
};

void sim_backends_set_power(uint16_t voltage_mv, int8_t percent,
                            bool charging, bool vbus, bool full, bool available,
                            int16_t current_ma, uint16_t eta, uint32_t gauge_mask)
{
    pthread_mutex_lock(&s_power_lock);
    s_power_available = available;
    s_power.battery_voltage_mv = voltage_mv;
    s_power.battery_percent = percent;
    /* A charger may signal charging before a percentage is available. */
    s_power.is_charging = charging && !full;
    s_power.battery_full = full && percent >= 0;
    s_power.is_vbus_connected = vbus;
    s_power.is_discharging = percent >= 0 && !charging && !full && !vbus;
    s_eta = eta;
    s_gauge_mask = gauge_mask;
#if SIM_MOSAICO
    s_power.battery_current_ma = current_ma;
    s_power.battery_current_valid = percent >= 0;
    s_power.is_discharging = percent >= 0 && !charging && !full && current_ma < 0;
#else
    (void)current_ma;
    s_power.vbus_voltage_mv = vbus ? 5012 : 0;
    s_power.charge_phase = full ? POWER_CHARGE_COMPLETE :
                           !charging ? POWER_CHARGE_STOPPED :
                           percent < 80 ? POWER_CHARGE_CONSTANT_CURRENT : POWER_CHARGE_CONSTANT_VOLTAGE;
#endif
    pthread_mutex_unlock(&s_power_lock);
    power_service_refresh();
}

/* --------------------------------------------------------------- IMU */

static atomic_int s_imu_pitch_cdeg = 200;   /* 2.00 deg */
static atomic_int s_imu_roll_cdeg = -150;
static atomic_uint s_imu_sequence;

static bool _imu_is_available(void)
{
    return true;
}

static esp_err_t _imu_configure(uint32_t sample_rate_hz)
{
    (void)sample_rate_hz;
    return ESP_OK;
}

static esp_err_t _imu_read(imu_service_sample_t *sample)
{
    float pitch;
    float roll;
    struct timespec now;

    if (sample == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pitch = (float)atomic_load(&s_imu_pitch_cdeg) / 100.0f;
    roll = (float)atomic_load(&s_imu_roll_cdeg) / 100.0f;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    sample->acceleration_mps2.x = 9.81f * sinf(roll * (float)M_PI / 180.0f);
    sample->acceleration_mps2.y = -9.81f * sinf(pitch * (float)M_PI / 180.0f);
    sample->acceleration_mps2.z = 9.81f * cosf(pitch * (float)M_PI / 180.0f) *
                                  cosf(roll * (float)M_PI / 180.0f);
    sample->angular_velocity_dps.x = 0.0f;
    sample->angular_velocity_dps.y = 0.0f;
    sample->angular_velocity_dps.z = 0.0f;
#if SIM_MOSAICO
    if (!sim_compass_imu(sample))
    {
        return ESP_FAIL;
    }
#endif
    sample->temperature_c = 31.5f;
    sample->sensor_timestamp = (uint32_t)(now.tv_nsec / 1000U);
    sample->status_int = 0U;
    sample->status0 = 0U;
    sample->status1 = 0U;
    sample->data_ready = true;
    sample->interrupt_active = false;
    sample->interrupt_level_valid = true;
    sample->sampled_at_us = (int64_t)now.tv_sec * 1000000 +
                            now.tv_nsec / 1000;
    sample->sequence = atomic_fetch_add(&s_imu_sequence, 1U) + 1U;
    return ESP_OK;
}

static esp_err_t _imu_set_enabled(bool enabled)
{
    (void)enabled;
    return ESP_OK;
}

static esp_err_t _imu_poll_interrupt(bool *active)
{
    if (active != NULL)
    {
        *active = false;
    }
    return ESP_OK;
}

const imu_service_imu_ops_t sim_imu_ops =
{
    .is_available = _imu_is_available,
    .configure = _imu_configure,
    .read = _imu_read,
    .set_enabled = _imu_set_enabled,
    .poll_interrupt = _imu_poll_interrupt,
#if SIM_MOSAICO
    .set_wrist_wake = _imu_set_enabled,
    .take_wrist_wake = _imu_poll_interrupt,
    .vibrating = power_service_haptic_busy,
#endif
};

void sim_backends_set_imu(int pitch_cdeg, int roll_cdeg)
{
    atomic_store(&s_imu_pitch_cdeg, pitch_cdeg);
    atomic_store(&s_imu_roll_cdeg, roll_cdeg);
}

/* --------------------------------------------------------- misc hooks */

void sim_backends_log_restart_request(void)
{
    fprintf(stderr, "sim: restart requested (process will continue)\n");
}

void sim_backends_restart(void *context)
{
    (void)context;
    sim_backends_log_restart_request();
}
