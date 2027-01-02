#ifndef __HOST_BTC_TASK_H__
#define __HOST_BTC_TASK_H__

#include <stdint.h>
#include "stack/btu.h"

#define OSI_THREAD_MAX_TIMEOUT UINT32_MAX

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    BTC_PID_GATTS,
    BTC_PID_GAP_BLE,
    BTC_PID_BLE_L2CAP,
};

enum
{
    BTC_SIG_API_CALL,
    BTC_SIG_API_CB,
};

typedef struct
{
    uint8_t sig;
    uint8_t aid;
    uint8_t pid;
    uint8_t act;
    _Alignas(uintptr_t) uint8_t arg[];
} btc_msg_t;

typedef enum
{
    BT_STATUS_SUCCESS = 0,
    BT_STATUS_NOMEM,
    BT_STATUS_BUSY,
} bt_status_t;

typedef void (*btc_arg_deep_copy_t)(btc_msg_t *msg, void *dst, void *src);
typedef void (*btc_arg_deep_free_t)(btc_msg_t *msg);

bt_status_t btc_transfer_context(btc_msg_t *msg, void *arg, int size,
                                 btc_arg_deep_copy_t copy, btc_arg_deep_free_t release);
bt_status_t btc_inter_profile_call(btc_msg_t *msg);
osi_thread_t *btc_get_current_thread(void);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTC_TASK_H__ */
