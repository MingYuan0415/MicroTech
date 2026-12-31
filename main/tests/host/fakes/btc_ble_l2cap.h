#ifndef __HOST_BTC_BLE_L2CAP_H__
#define __HOST_BTC_BLE_L2CAP_H__

#include "btc/btc_task.h"

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    BTC_BLE_L2CAP_ACT_SEND = 1,
    BTC_BLE_L2CAP_ACT_RECV_READY = 2,
};

typedef struct
{
    void *data;
} btc_ble_l2cap_send_t;

typedef struct
{
    btc_ble_l2cap_send_t send;
} btc_ble_l2cap_args_t;

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTC_BLE_L2CAP_H__ */
