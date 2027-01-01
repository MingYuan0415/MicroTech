#include "host_bt_headset.h"

#include "bt_headset_list.h"
#include <pthread.h>
#include <string.h>

EVENT_BUS_DEFINE_ID(BT_HEADSET_MSG);

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static bt_headset_status_t s_status;

static const bt_headset_device_t s_peers[] =
{
    { .address.bytes = {0x02, 0, 0, 0, 0x50, 1}, .name = "Studio Buds" },
    { .address.bytes = {0x02, 0, 0, 0, 0x50, 2}, .name = "Travel Pods" },
    { .address.bytes = {0x02, 0, 0, 0, 0x50, 3}, .name = "Aurora Wireless Headphones" },
};

static void _discover(void)
{
    for (size_t i = 0; i < sizeof(s_peers) / sizeof(s_peers[0]); ++i)
    {
        if (s_status.state == BT_HEADSET_CONNECTED &&
                bt_headset_address_equal(&s_peers[i].address, &s_status.target.address))
        {
            continue;
        }
        bt_headset_discover(&s_status, &s_peers[i]);
    }
}

static esp_err_t _publish(void)
{
    ++s_status.generation;
    pthread_mutex_unlock(&s_lock);
    event_bus_publish(BT_HEADSET_MSG, 0, NULL, 0, EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
    return ESP_OK;
}

static void _disconnect(void)
{
    s_status.state = BT_HEADSET_IDLE;
    s_status.target = (bt_headset_device_t)
    {
        0
    };
    s_status.avrcp = false;
    s_status.attempt = 0;
    s_status.last_error = ESP_OK;
    s_status.failed_operation = BT_HEADSET_OP_NONE;
}

void host_bt_headset_enable(bool enabled)
{
    pthread_mutex_lock(&s_lock);
    if (s_status.enabled == enabled)
    {
        pthread_mutex_unlock(&s_lock);
        return;
    }
    _disconnect();
    s_status.enabled = enabled;
    s_status.bond_cleanup_pending = false;
    s_status.scanning = false;
    s_status.nearby_count = 0;
    _publish();
}

bool host_bt_headset_set(const char *state)
{
    static const char *const modes[] =
    {
        "idle", "scanning", "empty", "found", "connecting", "connected", "reconnecting", "failed",
        "cleanup", "disabled", "unsaved", "forget_failed", "scan_failed", "media_failed",
    };
    size_t i = 0;
    while (i < sizeof(modes) / sizeof(modes[0]) && strcmp(state, modes[i]))
    {
        ++i;
    }
    if (i == sizeof(modes) / sizeof(modes[0]))
    {
        return false;
    }
    pthread_mutex_lock(&s_lock);
    s_status = (bt_headset_status_t)
    {
        .generation = s_status.generation, .enabled = strcmp(state, "disabled") != 0
    };
    s_status.scanning = !strcmp(state, "scanning");
    if (!strcmp(state, "unsaved"))
    {
        s_status.state = BT_HEADSET_CONNECTED;
        s_status.target = s_peers[0];
        s_status.avrcp = true;
        s_status.failed_operation = BT_HEADSET_OP_SAVE;
    }
    else if (s_status.enabled && strcmp(state, "idle") && strcmp(state, "empty") && !s_status.scanning)
    {
        s_status.saved[s_status.saved_count++] = s_peers[0];
        _discover();
        if (!strcmp(state, "connected") || !strcmp(state, "media_failed"))
        {
            s_status.state = BT_HEADSET_CONNECTED;
            s_status.avrcp = true;
            if (!strcmp(state, "media_failed"))
            {
                s_status.failed_operation = BT_HEADSET_OP_MEDIA;
            }
        }
        else if (!strcmp(state, "reconnecting"))
        {
            s_status.state = BT_HEADSET_RECONNECTING;
            s_status.attempt = 2;
        }
        else if (!strcmp(state, "connecting"))
        {
            s_status.state = BT_HEADSET_CONNECTING;
        }
        else if (!strcmp(state, "failed"))
        {
            s_status.failed_operation = BT_HEADSET_OP_CONNECT;
        }
        else if (!strcmp(state, "forget_failed"))
        {
            s_status.failed_operation = BT_HEADSET_OP_FORGET;
        }
        else if (!strcmp(state, "scan_failed"))
        {
            s_status.nearby_count = 0;
            s_status.failed_operation = BT_HEADSET_OP_SCAN;
        }
        else if (!strcmp(state, "cleanup"))
        {
            s_status.bond_cleanup_pending = true;
            s_status.failed_operation = BT_HEADSET_OP_CLEANUP;
        }
        if (s_status.state != BT_HEADSET_IDLE || s_status.failed_operation == BT_HEADSET_OP_CONNECT)
        {
            s_status.target = s_peers[0];
        }
    }
    if (s_status.failed_operation != BT_HEADSET_OP_NONE)
    {
        s_status.last_error = ESP_FAIL;
    }
    _publish();
    return true;
}

esp_err_t bt_headset_get_status(bt_headset_status_t *status)
{
    if (!status)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_lock);
    *status = s_status;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

bool bt_headset_is_busy(void)
{
    pthread_mutex_lock(&s_lock);
    bool busy = s_status.scanning || s_status.state != BT_HEADSET_IDLE;
    pthread_mutex_unlock(&s_lock);
    return busy;
}

esp_err_t bt_headset_scan(bool active)
{
    pthread_mutex_lock(&s_lock);
    if (!s_status.enabled)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (!active && !s_status.scanning)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_OK;
    }
    if (active && !s_status.scanning)
    {
        if (s_status.failed_operation != BT_HEADSET_OP_SAVE)
        {
            s_status.last_error = ESP_OK;
            s_status.failed_operation = BT_HEADSET_OP_NONE;
        }
        _discover();
    }
    s_status.scanning = active && s_status.scanning;
    return _publish();
}

esp_err_t bt_headset_connect(const bt_headset_address_t *address)
{
    pthread_mutex_lock(&s_lock);
    int saved = bt_headset_find(s_status.saved, s_status.saved_count, address);
    int nearby = bt_headset_find(s_status.nearby, s_status.nearby_count, address);
    if (!s_status.enabled || s_status.state != BT_HEADSET_IDLE ||
            (saved < 0 && (nearby < 0 || s_status.bond_cleanup_pending)))
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_status.target = saved >= 0 ? s_status.saved[saved] : s_status.nearby[nearby];
    s_status.scanning = false;
    s_status.state = BT_HEADSET_CONNECTED;
    s_status.avrcp = true;
    s_status.last_error = ESP_OK;
    s_status.failed_operation = BT_HEADSET_OP_NONE;
    bt_headset_remember(&s_status, &s_status.target);
    return _publish();
}

esp_err_t bt_headset_disconnect(void)
{
    pthread_mutex_lock(&s_lock);
    _disconnect();
    return _publish();
}

esp_err_t bt_headset_forget(const bt_headset_address_t *address)
{
    pthread_mutex_lock(&s_lock);
    if (bt_headset_address_equal(address, &s_status.target.address))
    {
        _disconnect();
    }
    bt_headset_remove(&s_status, address);
    return _publish();
}
