#ifndef __MOSAICO_BTC_TRANSFER_H__
#define __MOSAICO_BTC_TRANSFER_H__

#include "btc/btc_task.h"

#ifdef __cplusplus
extern "C" {
#endif

bt_status_t mosaico_btc_transfer(btc_msg_t *msg, void *arg, int size,
                                 btc_arg_deep_copy_t copy, btc_arg_deep_free_t release);

#ifdef __cplusplus
}
#endif

#endif /* __MOSAICO_BTC_TRANSFER_H__ */
