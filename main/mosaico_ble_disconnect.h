#ifndef __MOSAICO_BLE_DISCONNECT_H__
#define __MOSAICO_BLE_DISCONNECT_H__

#include "stack/hcimsgs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* IDF 6.1.1 l2c_api.c has a single call in L2CA_BleDisconnect. It marks
 * the link DISCONNECTING before allocating the HCI command. On allocation
 * failure no controller event can follow. Keep the ACL and GATT retryable. */
#define btsnd_hcic_disconnect(handle, reason)                  \
    do                                                        \
    {                                                         \
        if (!btsnd_hcic_disconnect((handle), (reason)))        \
        {                                                     \
            p_lcb->link_state = LST_CONNECTED;                \
            return FALSE;                                     \
        }                                                     \
    } while (0)

#ifdef __cplusplus
}
#endif

#endif /* __MOSAICO_BLE_DISCONNECT_H__ */
