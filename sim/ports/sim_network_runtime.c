/** @file network_runtime stand-in: IDF netif/event-loop bootstrap is a
 *  hardware domain; initialization makes the simulated foundation ready.
 */
#include <stdbool.h>

#include "esp_err.h"
#include "network_runtime.h"

static bool s_ready;

esp_err_t network_runtime_init(void)
{
    s_ready = true;
    return ESP_OK;
}

bool network_runtime_is_ready(void)
{
    return s_ready;
}

network_runtime_status_t network_runtime_get_status(void)
{
    return (network_runtime_status_t)
    {
        .netif = s_ready ? NETWORK_RUNTIME_RESOURCE_OWNED :
                 NETWORK_RUNTIME_RESOURCE_UNINITIALIZED,
                 .default_event_loop = s_ready ? NETWORK_RUNTIME_RESOURCE_OWNED :
                                       NETWORK_RUNTIME_RESOURCE_UNINITIALIZED,
    };
}
