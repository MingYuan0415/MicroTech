#include <assert.h>
#include <stddef.h>
#include <string.h>

#include "bta/bta_gatt_api.h"
#include "btc/btc_task.h"
#include "btc_ble_l2cap.h"
#include "btc_gatts.h"
#include "esp_ble_l2cap_api.h"
#include "stack/btu.h"
#include "stack/hcimsgs.h"
#include "stack/l2c_api.h"
#include "../../mosaico_btc_transfer.h"

static struct
{
    int calls;
    osi_thread_t *thread;
    osi_thread_func_t handler;
    void *context;
    int queue;
    uint32_t timeout;
    bool result;
} s_post;

bool osi_thread_post(osi_thread_t *thread, osi_thread_func_t handler, void *context, int queue,
                     uint32_t timeout)
{
    s_post.calls++;
    s_post.thread = thread;
    s_post.handler = handler;
    s_post.context = context;
    s_post.queue = queue;
    s_post.timeout = timeout;
    return s_post.result;
}

static osi_thread_t *s_btu_thread;

osi_thread_t *btu_get_current_thread(void)
{
    return s_btu_thread;
}

static osi_thread_t *s_btc_thread;
static bt_status_t s_transfer_result;
static btc_ble_gatts_args_t s_response;
static bool s_fail_copy;
static struct
{
    int calls;
    uint8_t pid;
    uint8_t act;
    tBTA_GATTS_CONN conn;
    esp_ble_l2cap_cb_param_t coc;
} s_profile;

osi_thread_t *btc_get_current_thread(void)
{
    return s_btc_thread;
}

bt_status_t btc_inter_profile_call(btc_msg_t *msg)
{
    assert(msg->sig == BTC_SIG_API_CB);
    s_profile.calls++;
    s_profile.pid = msg->pid;
    s_profile.act = msg->act;
    if (msg->pid == BTC_PID_GATTS)
    {
        memcpy(&s_profile.conn, msg->arg, sizeof(s_profile.conn));
    }
    else
    {
        assert(msg->pid == BTC_PID_BLE_L2CAP);
        memcpy(&s_profile.coc, msg->arg, sizeof(s_profile.coc));
    }
    return BT_STATUS_SUCCESS;
}

void btc_gatts_arg_deep_copy(btc_msg_t *msg, void *dest, void *source)
{
    assert(msg->act == BTC_GATTS_ACT_SEND_RESPONSE && source);
    if (s_fail_copy)
    {
        ((btc_ble_gatts_args_t *)dest)->send_rsp.rsp = NULL;
    }
}

bt_status_t btc_transfer_context(btc_msg_t *msg, void *arg, int size,
                                 btc_arg_deep_copy_t copy, btc_arg_deep_free_t release)
{
    (void)release;
    if (copy)
    {
        assert(size == sizeof(s_response));
        memcpy(&s_response, arg, size);
        copy(msg, &s_response, arg);
    }
    return s_transfer_result;
}

static unsigned s_refunds;
static bool s_hci_accepted;

void l2ble_update_att_acl_pkt_num(uint8_t type, void *arg)
{
    assert(type == L2CA_DECREASE_BTC_NUM && !arg);
    ++s_refunds;
}

bool btsnd_hcic_disconnect(uint16_t handle, uint8_t reason)
{
    assert(handle == 3 && reason == 0x13);
    return s_hci_accepted;
}

#define FALSE 0
enum { LST_CONNECTED, LST_DISCONNECTING };
#include "../../mosaico_ble_disconnect.h"
#include "../../mosaico_btc_dispatch.h"

static bool _disconnect(void)
{
    static struct
    {
        int link_state;
    } link = { LST_CONNECTED }, *p_lcb = &link;
    assert(p_lcb->link_state == LST_CONNECTED);
    p_lcb->link_state = LST_DISCONNECTING;
    btsnd_hcic_disconnect(3, 0x13);
    return p_lcb->link_state == LST_DISCONNECTING;
}

static void _handler(void *context)
{
    (void)context;
}

static void _check(osi_thread_t *thread, uint32_t timeout, btc_msg_t *msg)
{
    assert(s_post.calls == 1);
    assert(s_post.thread == thread);
    assert(s_post.handler == _handler);
    assert(s_post.context == msg);
    assert(s_post.queue == 0);
    assert(s_post.timeout == timeout);
    s_post.calls = 0;
}

static bt_status_t _send(uint8_t act, tBTA_GATTS_CONN *conn, int size)
{
    btc_msg_t msg = { .sig = BTC_SIG_API_CB, .pid = BTC_PID_GATTS, .act = act };
    return mosaico_btc_transfer(&msg, conn, size, NULL, NULL);
}

static void _reset(bt_status_t result)
{
    memset(&s_post, 0, sizeof(s_post));
    memset(&s_profile, 0, sizeof(s_profile));
    s_post.result = true;
    s_transfer_result = result;
}

static void *_post_ok(osi_thread_t *thread)
{
    assert(s_post.calls == 1 && s_post.thread == thread && s_post.handler);
    assert(s_post.context && s_post.queue == 0 && s_post.timeout == OSI_THREAD_MAX_TIMEOUT);
    return s_post.context;
}

static void _deliver(void *context, uint8_t act, const tBTA_GATTS_CONN *conn)
{
    s_post.handler(context);
    assert(s_profile.calls == 1 && s_profile.pid == BTC_PID_GATTS && s_profile.act == act);
    assert(!memcmp(&s_profile.conn, conn, sizeof(*conn)));
    s_profile.calls = 0;
}

static void test_submission(void)
{
    btc_msg_t msg = { .sig = BTC_SIG_API_CALL, .pid = BTC_PID_GATTS, .act = BTC_GATTS_ACT_SEND_INDICATE };
    btc_ble_gatts_args_t args = {0};
    _reset(BT_STATUS_NOMEM);
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), NULL, NULL) == BT_STATUS_NOMEM);
    assert(s_refunds == 1);
    _reset(BT_STATUS_BUSY);
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), NULL, NULL) == BT_STATUS_BUSY);
    assert(s_refunds == 2);
    args.send_ind.need_confirm = true;
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), NULL, NULL) == BT_STATUS_BUSY);
    _reset(BT_STATUS_SUCCESS);
    args.send_ind.need_confirm = false;
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), NULL, NULL) == BT_STATUS_SUCCESS);
    assert(s_refunds == 2);

    msg.act = BTC_GATTS_ACT_SEND_RESPONSE;
    uint8_t value = 1;
    args.send_rsp.rsp = &value;
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), btc_gatts_arg_deep_copy, NULL) == BT_STATUS_SUCCESS);
    assert(!s_response.send_rsp.status && s_response.send_rsp.rsp == &value);
    s_fail_copy = true;
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), btc_gatts_arg_deep_copy, NULL) == BT_STATUS_SUCCESS);
    assert(s_response.send_rsp.status == ESP_GATT_INSUF_RESOURCE && !s_response.send_rsp.rsp);
    args.send_rsp.rsp = NULL;
    assert(mosaico_btc_transfer(&msg, &args, sizeof(args), btc_gatts_arg_deep_copy, NULL) == BT_STATUS_SUCCESS);
    assert(!s_response.send_rsp.status && !s_response.send_rsp.rsp);
}

static void _test_dispatch(osi_thread_t *btc, osi_thread_t *btu)
{
    _Alignas(uintptr_t) uint8_t packet[sizeof(btc_msg_t) + sizeof(btc_ble_gatts_args_t)] = {0};
    btc_msg_t *msg = (btc_msg_t *)packet;
    msg->sig = BTC_SIG_API_CALL;
    msg->pid = BTC_PID_GATTS;
    uint8_t payload = 1;
    s_post.result = true;
    s_btu_thread = btu;

    assert(osi_thread_post(btc, _handler, msg, 0, 77));
    _check(btc, 0, msg);
    msg->pid = BTC_PID_GAP_BLE;
    assert(osi_thread_post(btc, _handler, msg, 0, 77));
    _check(btc, 0, msg);

    btc_ble_gatts_args_t *indicate = (btc_ble_gatts_args_t *)msg->arg;
    msg->pid = BTC_PID_GATTS;
    msg->act = BTC_GATTS_ACT_SEND_INDICATE;
    assert(!osi_thread_post(btc, _handler, msg, 0, 77));
    assert(!s_post.calls);
    indicate->send_ind.value = &payload;
    s_post.result = false;
    assert(!osi_thread_post(btc, _handler, msg, 0, 77));
    _check(btc, 0, msg);
    indicate->send_ind.need_confirm = true;
    assert(!osi_thread_post(btc, _handler, msg, 0, 77));
    _check(btc, 0, msg);
    s_post.result = true;
    assert(osi_thread_post(btc, _handler, msg, 0, 77));
    _check(btc, 0, msg);
    assert(!_disconnect());
    s_hci_accepted = true;
    assert(_disconnect());
    btc_ble_l2cap_args_t *args = (btc_ble_l2cap_args_t *)msg->arg;
    args->send.data = &payload;
    msg->pid = BTC_PID_BLE_L2CAP;
    msg->sig = BTC_SIG_API_CB;
    assert(osi_thread_post(btc, _handler, msg, 0, 55));
    _check(btc, 55, msg);

    msg->sig = BTC_SIG_API_CALL;
    msg->act = BTC_BLE_L2CAP_ACT_SEND;
    assert(osi_thread_post(btc, _handler, msg, 0, 100));
    _check(btu, 0, msg);
    args->send.data = NULL;
    assert(!osi_thread_post(btc, _handler, msg, 0, 100));
    assert(s_post.calls == 0);

    msg->act = BTC_BLE_L2CAP_ACT_RECV_READY;
    assert(osi_thread_post(btc, _handler, msg, 0, 100));
    _check(btu, 0, msg);
    s_post.result = false;
    assert(!osi_thread_post(btc, _handler, msg, 0, 100));
    _check(btu, 0, msg);
    s_btu_thread = NULL;
    assert(!osi_thread_post(btc, _handler, msg, 0, 100));
    assert(s_post.calls == 0);
}

static void _test_acl_events(osi_thread_t *btc)
{
    tBTA_GATTS_CONN conn = { .conn_id = 0x0102, .conn_handle = 5, .link_role = 1 };
    tBTA_GATTS_CONN disc = { .conn_id = 0x0102, .reason = 8 };

    _reset(BT_STATUS_SUCCESS);
    assert(_send(BTA_GATTS_CONNECT_EVT, &conn, sizeof(conn)) == BT_STATUS_SUCCESS);
    assert(!s_post.calls && !s_profile.calls);
    _reset(BT_STATUS_NOMEM);
    assert(_send(0x7f, &conn, sizeof(conn)) == BT_STATUS_NOMEM);
    assert(_send(BTA_GATTS_CONNECT_EVT, &conn, sizeof(conn) - 1) == BT_STATUS_NOMEM);
    assert(!s_post.calls && !s_profile.calls);

    assert(_send(BTA_GATTS_CONNECT_EVT, &conn, sizeof(conn)) == BT_STATUS_SUCCESS);
    void *event = _post_ok(btc);
    tBTA_GATTS_CONN expected = conn;
    conn.conn_id = 0x0304;
    _reset(BT_STATUS_NOMEM);
    assert(_send(BTA_GATTS_DISCONNECT_EVT, &disc, sizeof(disc)) == BT_STATUS_SUCCESS);
    void *disc_event = _post_ok(btc);
    assert(disc_event != event);
    _deliver(event, BTA_GATTS_CONNECT_EVT, &expected);
    _deliver(disc_event, BTA_GATTS_DISCONNECT_EVT, &disc);

    _reset(BT_STATUS_NOMEM);
    s_post.result = false;
    _reset(BT_STATUS_NOMEM);
    assert(_send(BTA_GATTS_CONNECT_EVT, &conn, sizeof(conn)) == BT_STATUS_SUCCESS);
    _deliver(_post_ok(btc), BTA_GATTS_CONNECT_EVT, &conn);
}

static void _test_coc_events(osi_thread_t *btc)
{
    btc_msg_t msg = { .sig = BTC_SIG_API_CB, .pid = BTC_PID_BLE_L2CAP };
    esp_ble_l2cap_cb_param_t param = {0};
    _reset(BT_STATUS_NOMEM);
    msg.act = ESP_BLE_L2CAP_COC_DATA_RECEIVED_EVT;
    assert(mosaico_btc_transfer(&msg, &param, sizeof(param), NULL, NULL) == BT_STATUS_NOMEM);
    assert(!s_post.calls);

    void *events[2 * (1 + CONFIG_BT_BLE_L2CAP_COC_MAX_CHAN)];
    const unsigned count = sizeof(events) / sizeof(events[0]);
    msg.act = ESP_BLE_L2CAP_COC_DISCONNECTED_EVT;
    for (unsigned i = 0; i < count; ++i)
    {
        param.coc_disconnected.chan_handle = 0x40 + i;
        assert(mosaico_btc_transfer(&msg, &param, sizeof(param), NULL, NULL) == BT_STATUS_SUCCESS);
        events[i] = _post_ok(btc);
        s_post.calls = 0;
    }
    assert(mosaico_btc_transfer(&msg, &param, sizeof(param), NULL, NULL) == BT_STATUS_NOMEM);
    assert(!s_post.calls);
    for (unsigned i = 0; i < count; ++i)
    {
        s_post.handler(events[i]);
        assert(s_profile.pid == msg.pid && s_profile.act == msg.act);
        assert(s_profile.coc.coc_disconnected.chan_handle == 0x40 + i);
    }
    assert(s_profile.calls == (int)count);
    msg.act = ESP_BLE_L2CAP_COC_ACCEPT_EVT;
    assert(mosaico_btc_transfer(&msg, &param, sizeof(param), NULL, NULL) == BT_STATUS_SUCCESS);
    s_post.handler(_post_ok(btc));
    assert(s_profile.act == msg.act);
}

int main(void)
{
    osi_thread_t btc = {0}, btu = {1};
    s_btc_thread = &btc;
    _test_dispatch(&btc, &btu);
    test_submission();
    _test_acl_events(&btc);
    _test_coc_events(&btc);
    return 0;
}
