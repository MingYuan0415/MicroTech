#include "mosaico_btc_transfer.h"

#include <stdatomic.h>
#include <string.h>

#include "bta/bta_gatt_api.h"
#include "btc_gatts.h"
#include "esp_ble_l2cap_api.h"
#include "stack/l2c_api.h"

/* IDF 6.1.1 copies these control events by value. Reserve space for a
 * connection and a disconnection per ACL and CID. Data never enters this
 * pool. The original FIFO orders these callbacks with ordinary BTC traffic. */
typedef union
{
    tBTA_GATTS_CONN acl;
    esp_ble_l2cap_cb_param_t coc;
} link_params_t;

typedef struct
{
    atomic_bool pending;
    _Alignas(uintptr_t) uint8_t packet[sizeof(btc_msg_t) + sizeof(link_params_t)];
} link_event_t;

static link_event_t s_events[2 * (1 + CONFIG_BT_BLE_L2CAP_COC_MAX_CHAN)];

static bool _btc_link_event(const btc_msg_t *msg, int size)
{
    if (msg->pid == BTC_PID_GATTS)
    {
        return size == sizeof(tBTA_GATTS_CONN) &&
               (msg->act == BTA_GATTS_CONNECT_EVT || msg->act == BTA_GATTS_DISCONNECT_EVT);
    }
    return msg->pid == BTC_PID_BLE_L2CAP && size == sizeof(esp_ble_l2cap_cb_param_t) &&
           (msg->act == ESP_BLE_L2CAP_COC_ACCEPT_EVT || msg->act == ESP_BLE_L2CAP_COC_CONNECTED_EVT ||
            msg->act == ESP_BLE_L2CAP_COC_DISCONNECTED_EVT);
}

static void _btc_deliver(void *context)
{
    link_event_t *event = context;
    btc_inter_profile_call((btc_msg_t *)event->packet);
    atomic_store(&event->pending, false);
}

static bt_status_t _btc_reserve_event(const btc_msg_t *msg, const void *arg, int size)
{
    osi_thread_t *thread = btc_get_current_thread();
    for (unsigned i = 0; thread && i < sizeof(s_events) / sizeof(s_events[0]); ++i)
    {
        link_event_t *event = &s_events[i];
        if (atomic_exchange(&event->pending, true))
        {
            continue;
        }
        memcpy(event->packet, msg, sizeof(*msg));
        memcpy(event->packet + sizeof(*msg), arg, size);
        if (osi_thread_post(thread, _btc_deliver, event, 0, OSI_THREAD_MAX_TIMEOUT))
        {
            return BT_STATUS_SUCCESS;
        }
        atomic_store(&event->pending, false);
        break;
    }
    return BT_STATUS_NOMEM;
}

static void _gatts_copy_response(btc_msg_t *msg, void *dest, void *source)
{
    btc_gatts_arg_deep_copy(msg, dest, source);
    btc_ble_gatts_args_t *out = dest;
    const btc_ble_gatts_args_t *in = source;
    /* A successful read needs its payload. A write response can be empty. */
    if (in->send_rsp.rsp && !out->send_rsp.rsp)
    {
        out->send_rsp.status = ESP_GATT_INSUF_RESOURCE;
    }
}

bt_status_t mosaico_btc_transfer(btc_msg_t *msg, void *arg, int size,
                                 btc_arg_deep_copy_t copy, btc_arg_deep_free_t release)
{
    const bool request = msg->sig == BTC_SIG_API_CALL && msg->pid == BTC_PID_GATTS;
    if (request && msg->act == BTC_GATTS_ACT_SEND_RESPONSE)
    {
        copy = _gatts_copy_response;
    }
    const bt_status_t result = btc_transfer_context(msg, arg, size, copy, release);
    if (result == BT_STATUS_NOMEM && msg->sig == BTC_SIG_API_CB && _btc_link_event(msg, size))
    {
        return _btc_reserve_event(msg, arg, size);
    }
    /* esp_ble_gatts_send_indicate charges a notification before even the
     * outer BTC message allocation. Only accepted posts reach BTA's debit. */
    if (result != BT_STATUS_SUCCESS && request && msg->act == BTC_GATTS_ACT_SEND_INDICATE &&
            !((const btc_ble_gatts_args_t *)arg)->send_ind.need_confirm)
    {
        l2ble_update_att_acl_pkt_num(L2CA_DECREASE_BTC_NUM, NULL);
    }
    return result;
}
