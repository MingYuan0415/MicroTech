#ifndef __HOST_BTC_GATTS_H__
#define __HOST_BTC_GATTS_H__

#include <stdbool.h>
#include <stdint.h>
#include "btc/btc_task.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BTC_GATTS_ACT_SEND_INDICATE 1
#define BTC_GATTS_ACT_SEND_RESPONSE 2
#define ESP_GATT_INSUF_RESOURCE 0x11

typedef union
{
    struct
    {
        bool need_confirm;
        uint8_t *value;
    } send_ind;
    struct
    {
        uint8_t status;
        void *rsp;
    } send_rsp;
} btc_ble_gatts_args_t;

void btc_gatts_arg_deep_copy(btc_msg_t *msg, void *dest, void *source);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTC_GATTS_H__ */
