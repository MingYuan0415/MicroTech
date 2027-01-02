#ifndef __MOSAICO_COC_CREDIT_H__
#define __MOSAICO_COC_CREDIT_H__

#include <stddef.h>
#include "l2c_int.h"

#ifdef __cplusplus
extern "C" {
#endif

/* IDF 6.1.1 accumulates every received K-frame in one counter. Both
 * recv_ready and the mid-SDU deadlock breaker return that whole counter,
 * including SDUs still occupying the application's receive queue.
 * Only continuation credits may be recycled by BTU. Each delivered SDU
 * holds one credit until the application releases its receive slot. */
static inline void _mosaico_coc_receive(tL2C_CCB *channel, BT_HDR *packet)
{
    if (!channel->p_rcb || channel->p_rcb->psm != 0xef)
    {
        l2c_ble_le_coc_data_ind(channel, packet);
        return;
    }
    const UINT16 cid = channel->local_cid;
    /* OPEN can arrive before BTC handles CONNECTED and selects manual mode. */
    if (!channel->le_coc_no_auto_credit && !l2c_ble_le_coc_set_auto_credit(cid, FALSE))
    {
        l2c_ble_le_coc_data_ind(channel, packet);
        return;
    }

    /* Manual mode leaves the SDK's auto-credit batch counter unused.
     * Expose only those fragments to the mid-SDU deadlock breaker. */
    UINT16 held = channel->le_coc_rx_manual_owed;
    channel->le_coc_rx_manual_owed = channel->le_coc_rx_credits_pending;
    l2c_ble_le_coc_data_ind(channel, packet);
    /* Malformed data or a callback can tear down the channel. */
    if (l2cu_find_ccb_by_cid(NULL, cid) != channel || channel->chnl_state != CST_OPEN)
    {
        return;
    }
    if (!channel->le_coc_rx_have_len)
    {
        ++held;
        --channel->le_coc_rx_manual_owed;
    }
    const UINT16 fragments = channel->le_coc_rx_manual_owed;
    const UINT16 batch = (channel->local_conn_cfg.credits + 3U) / 4U;
    if (fragments && (fragments >= batch || channel->le_coc_rx_avail <= batch))
    {
        l2c_ble_le_coc_give_credits(cid, fragments);
    }
    channel->le_coc_rx_credits_pending = channel->le_coc_rx_manual_owed;
    channel->le_coc_rx_manual_owed = held;
}

#define l2c_ble_le_coc_data_ind _mosaico_coc_receive

#ifdef __cplusplus
}
#endif

#endif /* __MOSAICO_COC_CREDIT_H__ */
