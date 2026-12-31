#ifndef __HOST_BTC_TASK_H__
#define __HOST_BTC_TASK_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    BTC_PID_GATTS,
    BTC_PID_BLE_L2CAP,
};

enum
{
    BTC_SIG_API_CALL,
    BTC_SIG_API_CB,
};

typedef struct
{
    uint8_t pid;
    uint8_t sig;
    uint8_t act;
    void *arg;
} btc_msg_t;

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTC_TASK_H__ */
