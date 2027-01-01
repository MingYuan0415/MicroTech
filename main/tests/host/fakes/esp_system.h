#ifndef __HOST_ESP_SYSTEM_H__
#define __HOST_ESP_SYSTEM_H__

#define ESP_RST_DEEPSLEEP 8

/** @brief Report the simulated reset reason. */
int esp_reset_reason(void);

/** @brief Record a simulated system restart. */
void esp_restart(void);

#endif /* __HOST_ESP_SYSTEM_H__ */
