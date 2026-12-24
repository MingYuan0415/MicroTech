/** @file Deterministic fake camera-service fixtures for host tests. */
#ifndef __SIM_FAKES_CAMERA_H__
#define __SIM_FAKES_CAMERA_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Snapshot of fake camera counters and session flags. */
typedef struct sim_camera_fake_stats
{
    bool active;
    bool borrowed;
    uint32_t frames;
    uint32_t session_frames;
    uint32_t starts;
    uint32_t stops;
} sim_camera_fake_stats_t;

/**
 * @brief Switch fake mode: normal, missing, start_failed, interrupted or starting.
 * @return 0 on success, -1 for an unknown mode name.
 */
int sim_camera_fake_set_mode(const char *mode);

/** @brief Copy the current mode name (static storage, do not free). */
const char *sim_camera_fake_get_mode(void);

/** @brief Read active, borrowed and cumulative counters atomically. */
void sim_camera_fake_get_stats(sim_camera_fake_stats_t *stats);

#ifdef __cplusplus
}
#endif

#endif /* __SIM_FAKES_CAMERA_H__ */
