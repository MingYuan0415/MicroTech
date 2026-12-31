#ifndef __HOST_L2C_INT_H__
#define __HOST_L2C_INT_H__

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint8_t BOOLEAN;
typedef uint16_t UINT16;

#define FALSE 0
#define TRUE 1

#define L2C_KFRAME_START 0x01u
#define L2C_KFRAME_END 0x02u

typedef enum
{
    CST_CLOSED = 0,
    CST_OPEN = 4
} tL2C_CHNL_STATE;

typedef struct
{
    uint8_t flags;
} BT_HDR;

typedef struct tL2C_RCB
{
    uint16_t psm;
} tL2C_RCB;

typedef struct tL2C_CCB
{
    uint16_t local_cid;
    BOOLEAN le_coc_no_auto_credit;
    tL2C_RCB *p_rcb;
    UINT16 le_coc_rx_manual_owed;
    BOOLEAN le_coc_rx_have_len;
    tL2C_CHNL_STATE chnl_state;
    UINT16 credits;
} tL2C_CCB;

BOOLEAN l2c_ble_le_coc_set_auto_credit(UINT16 cid, BOOLEAN auto_credit);
tL2C_CCB *l2cu_find_ccb_by_cid(void *link, UINT16 cid);
void l2c_ble_le_coc_data_ind(tL2C_CCB *channel, BT_HDR *packet);
BOOLEAN l2c_ble_le_coc_give_credits(UINT16 cid, UINT16 count);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_L2C_INT_H__ */
