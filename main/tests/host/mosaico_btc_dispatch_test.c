#include <assert.h>
#include <stddef.h>

#include "btc/btc_task.h"
#include "btc_ble_l2cap.h"
#include "stack/btu.h"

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

#include "../../mosaico_btc_dispatch.h"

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

int main(void)
{
    osi_thread_t btc = {0}, btu = {1};
    uint8_t payload = 1;
    btc_ble_l2cap_args_t args = { .send.data = &payload };
    btc_msg_t msg = { .sig = BTC_SIG_API_CALL, .pid = BTC_PID_GATTS, .arg = &args };
    s_post.result = true;
    s_btu_thread = &btu;

    assert(osi_thread_post(&btc, _handler, &msg, 0, 77));
    _check(&btc, 77, &msg);
    msg.pid = BTC_PID_BLE_L2CAP;
    msg.sig = BTC_SIG_API_CB;
    assert(osi_thread_post(&btc, _handler, &msg, 0, 55));
    _check(&btc, 55, &msg);

    msg.sig = BTC_SIG_API_CALL;
    msg.act = BTC_BLE_L2CAP_ACT_SEND;
    assert(osi_thread_post(&btc, _handler, &msg, 0, 100));
    _check(&btu, 0, &msg);
    args.send.data = NULL;
    assert(!osi_thread_post(&btc, _handler, &msg, 0, 100));
    assert(s_post.calls == 0);

    msg.act = BTC_BLE_L2CAP_ACT_RECV_READY;
    assert(osi_thread_post(&btc, _handler, &msg, 0, 100));
    _check(&btu, 0, &msg);
    s_post.result = false;
    assert(!osi_thread_post(&btc, _handler, &msg, 0, 100));
    _check(&btu, 0, &msg);
    s_btu_thread = NULL;
    assert(!osi_thread_post(&btc, _handler, &msg, 0, 100));
    assert(s_post.calls == 0);
    return 0;
}
