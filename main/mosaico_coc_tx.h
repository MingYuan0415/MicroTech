#ifndef __MOSAICO_COC_TX_H__
#define __MOSAICO_COC_TX_H__

#include "l2c_int.h"
#include "osi/allocator.h"

#ifdef __cplusplus
extern "C" {
#endif

/* IDF 6.1.1 exports the signalling header builder from l2c_utils.c. */
BT_HDR *l2cu_build_header(tL2C_LCB *link, UINT16 length, UINT8 command, UINT8 id);

static inline bool _mosaico_stream_channel(const tL2C_CCB *channel)
{
    return channel && channel->le_coc_active && channel->p_rcb && channel->p_rcb->psm == 0xef;
}

/* The stock sender updates credits before allocating the signalling PDU
 * and silently returns on OOM. Keep the CID attached through enqueue so
 * a failed grant and a failed data frame terminate the same stream. */
static inline void _mosaico_coc_credit(tL2C_CCB *channel, UINT16 credits)
{
    if (!_mosaico_stream_channel(channel))
    {
        l2cu_send_peer_ble_flow_control_credit(channel, credits);
        return;
    }
    tL2C_LCB *link = channel->p_lcb;
    ++link->id;
    l2cu_adj_id(link, L2CAP_ADJ_ID);
    channel->local_id = link->id;
    BT_HDR *packet = l2cu_build_header(link, L2CAP_CMD_BLE_FLOW_CTRL_CREDIT_LEN,
                                       L2CAP_CMD_BLE_FLOW_CTRL_CREDIT, link->id);
    if (!packet)
    {
        L2CA_LECocDisconnect(channel->local_cid);
        return;
    }
    UINT8 *payload = (UINT8 *)(packet + 1) + packet->offset + packet->len - L2CAP_CMD_BLE_FLOW_CTRL_CREDIT_LEN;
    UINT16_TO_STREAM(payload, channel->local_cid);
    UINT16_TO_STREAM(payload, credits);
    l2c_link_check_send_pkts(link, channel, packet);
}

/* l2c_link_check_send_pkts transfers ownership to this list, but ignores
 * a failed node allocation and reports the write as consumed. */
static inline void _mosaico_coc_enqueue(list_t *queue, BT_HDR *packet, tL2C_CCB *channel)
{
    if (!list_append(queue, packet))
    {
        osi_free(packet);
        if (_mosaico_stream_channel(channel))
        {
            L2CA_LECocDisconnect(channel->local_cid);
        }
    }
}

#define l2cu_send_peer_ble_flow_control_credit _mosaico_coc_credit
#define list_append(queue, packet) _mosaico_coc_enqueue((queue), (packet), p_ccb)

#ifdef __cplusplus
}
#endif

#endif /* __MOSAICO_COC_TX_H__ */
