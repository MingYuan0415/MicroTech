#ifndef __HOST_BT_HEADSET_H__
#define __HOST_BT_HEADSET_H__

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Mirror the simulated shared Bluetooth power switch. */
void host_bt_headset_enable(bool enabled);

/** @brief Select a deterministic Settings headset fixture by name. */
bool host_bt_headset_set(const char *state);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BT_HEADSET_H__ */
