#ifndef __HOST_STACK_HCIMSGS_H__
#define __HOST_STACK_HCIMSGS_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool btsnd_hcic_disconnect(uint16_t handle, uint8_t reason);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_STACK_HCIMSGS_H__ */
