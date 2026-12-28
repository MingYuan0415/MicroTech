#include "app_manager.h"

const app_manager_device_info_t *app_manager_get_device_info(void)
{
    static const app_manager_device_info_t info =
    {
        .panel = MT_PRODUCT_DEVICE_PANEL,
        .platform = MT_PRODUCT_DEVICE_PLATFORM,
        .internal_storage = MT_PRODUCT_INTERNAL_STORAGE,
        .ai_key = MT_PRODUCT_AI_KEY,
    };
    return &info;
}
