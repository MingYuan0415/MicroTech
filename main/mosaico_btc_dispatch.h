#ifndef __MOSAICO_BTC_DISPATCH_H__
#define __MOSAICO_BTC_DISPATCH_H__

#include "btc/btc_task.h"
#include "btc_ble_l2cap.h"
#include "btc_gatts.h"
#include "stack/btu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Only included in IDF 6.1.1 btc_task.c. LE CoC calls enter L2CAP directly
 * from BTC, racing the BTU thread removing completed ACL packets from the
 * same list. Dispatch requests on BTU. Keep callbacks on BTC and let
 * btc_transfer_context own the copy and cleanup on a failed post. */
static inline bool _mosaico_btc_post(osi_thread_t *thread, osi_thread_func_t handler, void *context,
                                     int queue, uint32_t timeout)
{
    const btc_msg_t *msg = (const btc_msg_t *)context;
    if (msg->sig != BTC_SIG_API_CALL)
    {
        return thread && osi_thread_post(thread, handler, context, queue, timeout);
    }
    /* GAP and GATT calls may come from BTC itself or hold locks needed by
     * its callbacks. Return backpressure instead of waiting on a full FIFO. */
    if (msg->pid == BTC_PID_GAP_BLE || msg->pid == BTC_PID_GATTS)
    {
        timeout = 0;
    }
    if (msg->pid == BTC_PID_GATTS && msg->act == BTC_GATTS_ACT_SEND_INDICATE)
    {
        const btc_ble_gatts_args_t *args = (const btc_ble_gatts_args_t *)msg->arg;
        /* Both Device Link characteristics send nonempty values. A failed
         * deep copy leaves a null, zero-length value in the BTC message. */
        if (!args->send_ind.value)
        {
            return false;
        }
    }
    if (msg->pid == BTC_PID_BLE_L2CAP)
    {
        const btc_ble_l2cap_args_t *args = (const btc_ble_l2cap_args_t *)msg->arg;
        if (msg->act == BTC_BLE_L2CAP_ACT_SEND && !args->send.data)
        {
            return false;
        }
        thread = btu_get_current_thread();
        /* BTU itself posts callbacks to BTC. Never wait on the reverse path. */
        timeout = 0;
    }
    return thread && osi_thread_post(thread, handler, context, queue, timeout);
}

#define osi_thread_post _mosaico_btc_post

#ifdef __cplusplus
}
#endif

#endif /* __MOSAICO_BTC_DISPATCH_H__ */
