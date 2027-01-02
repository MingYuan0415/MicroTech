#include "l2c_int.h"
#include "osi/allocator.h"

#include <assert.h>
#include <stddef.h>
#include <string.h>

struct list_t
{
    BT_HDR *packet;
};

static list_t s_queue;
static struct
{
    BT_HDR hdr;
    UINT8 data[20];
} s_packet;
static tL2C_CCB s_channel;
static tL2C_RCB s_server;
static tL2C_LCB s_link;
static unsigned s_frees;
static unsigned s_disconnects;
static unsigned s_fallbacks;
static bool s_header_oom;
static bool s_queue_oom;

void osi_free(void *ptr)
{
    assert(ptr == &s_packet.hdr);
    ++s_frees;
}

bool list_append(list_t *queue, void *item)
{
    assert(queue == &s_queue && item == &s_packet.hdr);
    if (s_queue_oom)
    {
        return false;
    }
    assert(queue->packet == NULL);
    queue->packet = item;
    return true;
}

BOOLEAN L2CA_LECocDisconnect(UINT16 cid)
{
    assert(cid == s_channel.local_cid);
    ++s_disconnects;
    return TRUE;
}

void l2cu_adj_id(tL2C_LCB *link, UINT8 mask)
{
    assert(link == &s_link && mask == L2CAP_ADJ_ID);
    if (!link->id)
    {
        ++link->id;
    }
}

void l2cu_send_peer_ble_flow_control_credit(tL2C_CCB *channel, UINT16 credits)
{
    assert(channel == &s_channel && credits == 0x0102);
    ++s_fallbacks;
}

BT_HDR *l2cu_build_header(tL2C_LCB *link, UINT16 length, UINT8 command, UINT8 id)
{
    assert(link == &s_link && length == L2CAP_CMD_BLE_FLOW_CTRL_CREDIT_LEN);
    assert(command == L2CAP_CMD_BLE_FLOW_CTRL_CREDIT && id == link->id);
    if (s_header_oom)
    {
        return NULL;
    }
    s_packet.hdr.len = 12 + length;
    s_packet.hdr.offset = 2;
    memset(s_packet.data, 0xA5, sizeof(s_packet.data));
    return &s_packet.hdr;
}

#include "../../mosaico_coc_tx.h"

void l2c_link_check_send_pkts(tL2C_LCB *link, tL2C_CCB *p_ccb, BT_HDR *packet)
{
    assert(link == &s_link && p_ccb == &s_channel && packet == &s_packet.hdr);
    list_append(link->link_xmit_data_q, packet);
}

int main(void)
{
    tL2C_CCB *p_ccb = &s_channel;
    s_link.link_xmit_data_q = &s_queue;
    s_server.psm = 0xef;
    s_channel.local_cid = 0x1234;
    s_channel.local_id = 0x2a;
    s_channel.le_coc_active = TRUE;
    s_channel.p_lcb = &s_link;
    s_channel.p_rcb = &s_server;
    s_link.id = 0xff;

    l2cu_send_peer_ble_flow_control_credit(&s_channel, 0x5678);
    assert(s_link.id == 1 && s_channel.local_id == 1);
    assert(s_queue.packet == &s_packet.hdr);
    const UINT8 expected[] = {0xa5, 0x34, 0x12, 0x78, 0x56, 0xa5};
    assert(!memcmp(&s_packet.data[13], expected, sizeof(expected)));
    assert(s_disconnects == 0 && s_fallbacks == 0 && s_frees == 0);
    s_queue.packet = NULL;

    s_header_oom = true;
    s_channel.local_cid = 0x3456;
    l2cu_send_peer_ble_flow_control_credit(&s_channel, 7);
    assert(s_link.id == 2 && s_channel.local_id == 2);
    assert(s_disconnects == 1 && s_frees == 0 && s_queue.packet == NULL);
    s_header_oom = false;

    s_queue_oom = true;
    s_channel.local_cid = 0x4567;
    l2cu_send_peer_ble_flow_control_credit(&s_channel, 0x00ff);
    assert(s_link.id == 3 && s_channel.local_id == 3);
    assert(s_disconnects == 2 && s_frees == 1 && s_queue.packet == NULL);
    s_queue_oom = false;

    s_channel.local_cid = 0x5678;
    list_append(s_link.link_xmit_data_q, &s_packet.hdr);
    assert(s_queue.packet == &s_packet.hdr && s_disconnects == 2 && s_frees == 1);
    s_queue.packet = NULL;

    s_queue_oom = true;
    list_append(s_link.link_xmit_data_q, &s_packet.hdr);
    assert(s_queue.packet == NULL && s_disconnects == 3 && s_frees == 2);

    s_server.psm = 0x0080;
    l2cu_send_peer_ble_flow_control_credit(&s_channel, 0x0102);
    assert(s_fallbacks == 1 && s_disconnects == 3 && s_frees == 2);
    assert(s_link.id == 3 && s_channel.local_id == 3);
    assert(s_queue.packet == NULL);

    s_server.psm = 0xef;
    s_channel.le_coc_active = FALSE;
    l2cu_send_peer_ble_flow_control_credit(&s_channel, 0x0102);
    assert(s_fallbacks == 2 && s_disconnects == 3 && s_frees == 2);

    return 0;
}
