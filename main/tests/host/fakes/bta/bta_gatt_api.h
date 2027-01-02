#ifndef __HOST_BTA_GATT_API_H__
#define __HOST_BTA_GATT_API_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum
{
    BTA_GATTS_CONNECT_EVT,
    BTA_GATTS_DISCONNECT_EVT,
};

typedef struct
{
    uint16_t conn_id;
    uint16_t conn_handle;
    uint8_t reason;
    uint8_t link_role;
} tBTA_GATTS_CONN;

#ifdef __cplusplus
}
#endif

#endif /* __HOST_BTA_GATT_API_H__ */
