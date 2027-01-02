#include <assert.h>
#include <stddef.h>

#include "l2c_int.h"

static tL2C_CCB *s_channel;
static unsigned s_give_calls;
static BOOLEAN s_close;

#define WINDOW 24
#define START L2C_KFRAME_START
#define END L2C_KFRAME_END

tL2C_CCB *l2cu_find_ccb_by_cid(void *link, UINT16 cid)
{
    assert(!link);
    return s_channel && s_channel->local_cid == cid ? s_channel : NULL;
}

BOOLEAN l2c_ble_le_coc_set_auto_credit(UINT16 cid, BOOLEAN auto_credit)
{
    tL2C_CCB *channel = l2cu_find_ccb_by_cid(NULL, cid);
    assert(channel);
    channel->le_coc_no_auto_credit = !auto_credit;
    return TRUE;
}

void l2c_ble_le_coc_data_ind(tL2C_CCB *channel, BT_HDR *packet)
{
    assert(channel->le_coc_rx_avail);
    channel->le_coc_rx_avail--;
    if (s_close)
    {
        s_channel = NULL;
        channel->chnl_state = CST_CLOSED;
        return;
    }
    if (channel->le_coc_no_auto_credit)
    {
        channel->le_coc_rx_manual_owed++;
        channel->le_coc_rx_have_len = !(packet->flags & END);
        if (channel->le_coc_rx_have_len && !channel->le_coc_rx_avail)
        {
            channel->le_coc_rx_avail += channel->le_coc_rx_manual_owed;
            channel->le_coc_rx_manual_owed = 0;
        }
    }
}

BOOLEAN l2c_ble_le_coc_give_credits(UINT16 cid, UINT16 count)
{
    tL2C_CCB *c = l2cu_find_ccb_by_cid(NULL, cid);
    s_give_calls++;
    if (!c || count == 0)
    {
        return FALSE;
    }
    if (c->le_coc_no_auto_credit)
    {
        c->le_coc_rx_avail += c->le_coc_rx_manual_owed;
        c->le_coc_rx_manual_owed = 0;
    }

    return TRUE;
}

#include "../../mosaico_coc_credit.h"

static void _setup(tL2C_CCB *c, UINT16 cid, tL2C_RCB *rcb, BOOLEAN manual)
{
    *c = (tL2C_CCB)
    {
        .local_cid = cid, .le_coc_no_auto_credit = manual,
        .p_rcb = rcb, .chnl_state = CST_OPEN,
        .local_conn_cfg.credits = WINDOW, .le_coc_rx_avail = WINDOW
    };
    s_channel = c;
    s_give_calls = 0;
}

static void _check(const tL2C_CCB *c, UINT16 avail, UINT16 owed)
{
    assert(c->le_coc_rx_avail == avail);
    assert(c->le_coc_rx_manual_owed == owed);
    assert(avail + owed + c->le_coc_rx_credits_pending == WINDOW);
}

static void _rx(tL2C_CCB *c, uint8_t flags)
{
    BT_HDR p = { .flags = flags };
    l2c_ble_le_coc_data_ind(c, &p);
}

int main(void)
{
    tL2C_RCB ef = { .psm = 0xef }, other = { .psm = 0x80 };
    tL2C_CCB ch;

    _setup(&ch, 1, &ef, FALSE);
    _rx(&ch, END);
    assert(ch.le_coc_no_auto_credit);
    _check(&ch, WINDOW - 1, 1);
    for (int i = 1; i < WINDOW; i++)
    {
        _rx(&ch, END);
    }
    _check(&ch, 0, WINDOW);
    assert(l2c_ble_le_coc_give_credits(1, 1));
    _check(&ch, WINDOW, 0);
    assert(!l2c_ble_le_coc_give_credits(77, 1));

    _setup(&ch, 2, &ef, FALSE);
    l2c_ble_le_coc_set_auto_credit(2, FALSE);
    for (int i = 0; i < WINDOW - 1; i++)
    {
        _rx(&ch, END);
    }
    _check(&ch, 1, WINDOW - 1);
    _rx(&ch, START);
    _check(&ch, 1, WINDOW - 1);
    _rx(&ch, START);
    _check(&ch, 1, WINDOW - 1);
    _rx(&ch, END);
    _check(&ch, 0, WINDOW);

    _setup(&ch, 3, &ef, TRUE);
    _rx(&ch, START);
    _rx(&ch, START);
    _rx(&ch, END);
    _check(&ch, WINDOW - 3, 1);
    assert(!s_give_calls);
    for (int i = 0; i < 4; ++i)
    {
        _rx(&ch, START);
        _rx(&ch, END);
    }
    _check(&ch, WINDOW - 5, 5);
    assert(s_give_calls == 1);

    /* A short SDU crossing the low water mark must also flush fragments. */
    _rx(&ch, START);
    _rx(&ch, END);
    for (int i = 0; i < 11; ++i)
    {
        _rx(&ch, END);
    }
    _check(&ch, WINDOW - 17, 17);
    assert(s_give_calls == 2);

    _setup(&ch, 4, &other, FALSE);
    _rx(&ch, END);
    assert(!ch.le_coc_no_auto_credit);
    assert(ch.le_coc_rx_avail == WINDOW - 1 && ch.le_coc_rx_manual_owed == 0);
    assert(l2c_ble_le_coc_give_credits(4, 1));
    assert(ch.le_coc_rx_avail == WINDOW - 1 && ch.le_coc_rx_manual_owed == 0);

    _setup(&ch, 4, &other, TRUE);
    _rx(&ch, START);
    _rx(&ch, END);
    _check(&ch, WINDOW - 2, 2);
    assert(s_give_calls == 0);

    _setup(&ch, 5, &ef, TRUE);
    s_close = TRUE;
    _rx(&ch, START);
    assert(s_give_calls == 0);
    assert(l2cu_find_ccb_by_cid(NULL, 5) == NULL);
    assert(ch.chnl_state == CST_CLOSED && ch.le_coc_rx_avail == WINDOW - 1);
    assert(!l2c_ble_le_coc_give_credits(5, 1));
    assert(s_give_calls == 1);
    return 0;
}
