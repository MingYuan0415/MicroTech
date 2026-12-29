#ifndef __HOST_CHORE_H__
#define __HOST_CHORE_H__

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Make the next valid chore submit fail with ESP_ERR_NO_MEM. */
void host_chore_reject_next(void);

/** @brief Make the next valid chore submit defer its job instead of running it. */
void host_chore_defer_next(void);

/**
 * @brief Run and release the deferred chore job once.
 * @return true if a deferred job ran, false if none was pending.
 */
bool host_chore_complete_deferred(void);

#ifdef __cplusplus
}
#endif

#endif /* __HOST_CHORE_H__ */
