#ifndef __HOST_STACK_L2C_API_H__
#define __HOST_STACK_L2C_API_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define L2CA_DECREASE_BTC_NUM 2

void l2ble_update_att_acl_pkt_num(uint8_t type, void *arg);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_STACK_L2C_API_H__ */
