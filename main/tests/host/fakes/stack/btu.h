#ifndef __HOST_BTU_H__
#define __HOST_BTU_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct osi_thread
{
    int id;
} osi_thread_t;
typedef void (*osi_thread_func_t)(void *context);

osi_thread_t *btu_get_current_thread(void);
bool osi_thread_post(osi_thread_t *thread, osi_thread_func_t handler, void *context, int queue,
                     uint32_t timeout);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTU_H__ */
