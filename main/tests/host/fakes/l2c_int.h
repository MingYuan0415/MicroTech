#ifndef __HOST_L2C_INT_H__
#define __HOST_L2C_INT_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t BOOLEAN;
typedef uint8_t UINT8;
typedef uint16_t UINT16;

#define FALSE 0
#define TRUE 1

#define L2C_KFRAME_START 0x01u
#define L2C_KFRAME_END 0x02u
#define L2CAP_ADJ_ID 3U
#define L2CAP_CMD_BLE_FLOW_CTRL_CREDIT 0x16U
#define L2CAP_CMD_BLE_FLOW_CTRL_CREDIT_LEN 4U
#define UINT16_TO_STREAM(output, value)                 \
    do                                                \
    {                                                 \
        (output)[0] = (UINT8)(value);                 \
        (output)[1] = (UINT8)((value) >> 8);          \
        (output) += 2;                                \
    } while (0)

typedef enum
{
    CST_CLOSED = 0,
    CST_OPEN = 4
} tL2C_CHNL_STATE;

typedef struct
{
    uint8_t flags;
    UINT16 len;
    UINT16 offset;
} BT_HDR;

typedef struct list_t list_t;

typedef struct
{
    UINT8 id;
    list_t *link_xmit_data_q;
} tL2C_LCB;

typedef struct tL2C_RCB
{
    uint16_t psm;
} tL2C_RCB;

typedef struct tL2C_CCB
{
    uint16_t local_cid;
    UINT8 local_id;
    BOOLEAN le_coc_active;
    tL2C_LCB *p_lcb;
    BOOLEAN le_coc_no_auto_credit;
    tL2C_RCB *p_rcb;
    UINT16 le_coc_rx_manual_owed;
    UINT16 le_coc_rx_credits_pending;
    BOOLEAN le_coc_rx_have_len;
    tL2C_CHNL_STATE chnl_state;
    UINT16 le_coc_rx_avail;
    struct
    {
        UINT16 credits;
    } local_conn_cfg;
} tL2C_CCB;

BOOLEAN l2c_ble_le_coc_set_auto_credit(UINT16 cid, BOOLEAN auto_credit);
tL2C_CCB *l2cu_find_ccb_by_cid(void *link, UINT16 cid);
void l2c_ble_le_coc_data_ind(tL2C_CCB *channel, BT_HDR *packet);
BOOLEAN l2c_ble_le_coc_give_credits(UINT16 cid, UINT16 count);
BOOLEAN L2CA_LECocDisconnect(UINT16 cid);
bool list_append(list_t *queue, void *item);
void l2cu_adj_id(tL2C_LCB *link, UINT8 mask);
void l2cu_send_peer_ble_flow_control_credit(tL2C_CCB *channel, UINT16 credits);
void l2c_link_check_send_pkts(tL2C_LCB *link, tL2C_CCB *channel, BT_HDR *packet);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_L2C_INT_H__ */
