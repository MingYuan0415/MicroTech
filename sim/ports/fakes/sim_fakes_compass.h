#ifndef __SIM_FAKES_COMPASS_H__
#define __SIM_FAKES_COMPASS_H__

#include "imu_service.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Select paired Mosaico sensor inputs without modifying app calibration.
 * @param mode Fixture mode name.
 * @param heading Magnetic heading in degrees, also used after a sweep.
 * @return False for invalid input. The previous fixture remains active.
 */
bool sim_compass_set(const char *mode, double heading);

/**
 * @brief Supply the IMU component of a scripted pose.
 * @param sample IMU reading, overridden during a sweep or scripted motion.
 * @return False to simulate an IMU read error.
 */
bool sim_compass_imu(imu_service_sample_t *sample);

/**
 * @brief Supply raw magnetic fields, advancing a scripted sweep once per poll.
 * @param field_ut Sensor-local vectors in microtesla.
 * @param valid Per-sensor availability.
 * @return Bit mask of sensors reporting raw overflow.
 */
uint8_t sim_compass_read(float field_ut[2][3], bool valid[2]);

#ifdef __cplusplus
}
#endif

#endif /* __SIM_FAKES_COMPASS_H__ */
