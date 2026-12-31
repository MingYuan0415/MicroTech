#if defined(MT_PRODUCT_HAS_BT_HEADSET)
    #include "host_bt_headset.h"
#endif
#include "host_device_link_service.h"

#include "device_link_confirmation.h"
#include "event_bus.h"

#include <pthread.h>
#include <string.h>

EVENT_BUS_DEFINE_ID(DEVICE_LINK_SERVICE_MSG);

typedef struct host_device_link_context
{
    pthread_mutex_t lock;
    device_link_service_status_t status;
    unsigned open_count;
    unsigned close_count;
    esp_err_t confirm_result;
    unsigned confirm_count;
    device_link_confirmation_token_t last_confirmation_token;
} host_device_link_context_t;

static host_device_link_context_t s_device_link =
{
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

static void _host_device_link_clear_connection_locked(void)
{
    s_device_link.status.client_connected = false;
    s_device_link.status.authenticated = false;
    s_device_link.status.control_ready = false;
    s_device_link.status.recovery_pending = false;
    s_device_link.status.fast_reconnect = false;
    s_device_link.status.activity_flags = 0U;
}

static void _host_device_link_next_generation_locked(void)
{
    ++s_device_link.status.generation;
    if (s_device_link.status.generation == 0U)
    {
        ++s_device_link.status.generation;
    }
}

void host_device_link_service_reset(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    memset(&s_device_link.status, 0, sizeof(s_device_link.status));
    s_device_link.status.generation = 1U;
    s_device_link.status.state = DEVICE_LINK_SERVICE_STATE_ADVERTISING;
    s_device_link.status.available = true;
    s_device_link.status.enabled = true;
    s_device_link.status.desired_enabled = true;
    s_device_link.open_count = 0U;
    s_device_link.close_count = 0U;
    s_device_link.confirm_result = ESP_OK;
    s_device_link.confirm_count = 0U;
    s_device_link.last_confirmation_token = 0U;
    (void)pthread_mutex_unlock(&s_device_link.lock);
#if defined(MT_PRODUCT_HAS_BT_HEADSET)
    host_bt_headset_set("idle");
#endif
}

unsigned host_device_link_service_open_count(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    const unsigned count = s_device_link.open_count;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return count;
}

unsigned host_device_link_service_close_count(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    const unsigned count = s_device_link.close_count;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return count;
}

void host_device_link_service_set_confirm_result(esp_err_t result)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    s_device_link.confirm_result = result;
    (void)pthread_mutex_unlock(&s_device_link.lock);
}

unsigned host_device_link_service_confirm_count(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    const unsigned count = s_device_link.confirm_count;

    (void)pthread_mutex_unlock(&s_device_link.lock);
    return count;
}

device_link_confirmation_token_t
host_device_link_service_last_confirmation_token(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    const device_link_confirmation_token_t token =
        s_device_link.last_confirmation_token;

    (void)pthread_mutex_unlock(&s_device_link.lock);
    return token;
}

esp_err_t host_device_link_service_publish_status(
    const device_link_service_status_t *status)
{
    if (status == NULL || status->generation == 0U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    (void)pthread_mutex_lock(&s_device_link.lock);
    s_device_link.status = *status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
#if defined(MT_PRODUCT_HAS_BT_HEADSET)
    host_bt_headset_enable(status->enabled);
#endif
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               status, sizeof(*status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t host_device_link_service_offer_numeric_comparison(
    device_link_confirmation_token_t token, uint32_t numeric_comparison)
{
    if (token == 0U || numeric_comparison > 999999U)
    {
        return ESP_ERR_INVALID_ARG;
    }
    const ble_link_confirmation_snapshot_t confirmation =
    {
        .pending = true,
        .token = token,
        .numeric_comparison = numeric_comparison,
    };
    device_link_service_status_t status;

    (void)pthread_mutex_lock(&s_device_link.lock);
    if (!device_link_confirmation_sync(
                &s_device_link.status, &confirmation))
    {
        (void)pthread_mutex_unlock(&s_device_link.lock);
        return ESP_OK;
    }
    _host_device_link_next_generation_locked();
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_set_enabled(bool enabled, uint32_t timeout_ms)
{
    device_link_service_status_t status;
    (void)timeout_ms;
    (void)pthread_mutex_lock(&s_device_link.lock);
    s_device_link.status.enabled = enabled;
    if (enabled)
    {
        s_device_link.status.binding_unknown = false;
        if (s_device_link.status.revoke_pending)
        {
            s_device_link.status.bound = false;
            _host_device_link_clear_connection_locked();
            s_device_link.status.revoke_pending = false;
            s_device_link.status.revoke_error = ESP_OK;
        }
    }
    s_device_link.status.desired_enabled = enabled;
    s_device_link.status.transitioning = false;
    s_device_link.status.policy_error = ESP_OK;
    s_device_link.status.last_error = ESP_OK;
    s_device_link.status.state = enabled ?
                                 DEVICE_LINK_SERVICE_STATE_ADVERTISING :
                                 DEVICE_LINK_SERVICE_STATE_DISABLED;
    if (!enabled)
    {
        s_device_link.status.active = false;
        s_device_link.status.window_remaining_ms = 0U;
        _host_device_link_clear_connection_locked();
    }
    _host_device_link_next_generation_locked();
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
#if defined(MT_PRODUCT_HAS_BT_HEADSET)
    host_bt_headset_enable(enabled);
#endif
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_open_window(void)
{
    device_link_service_status_t status;
    (void)pthread_mutex_lock(&s_device_link.lock);
    if (!s_device_link.status.enabled || s_device_link.status.transitioning)
    {
        (void)pthread_mutex_unlock(&s_device_link.lock);
        return ESP_ERR_INVALID_STATE;
    }
    ++s_device_link.open_count;
    s_device_link.status.fast_reconnect = false;
    s_device_link.status.state = DEVICE_LINK_SERVICE_STATE_WINDOW;
    s_device_link.status.last_error = ESP_OK;
    s_device_link.status.window_remaining_ms = 120000U;
    s_device_link.status.active = true;
    _host_device_link_next_generation_locked();
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_close_window(void)
{
    device_link_service_status_t status;
    (void)pthread_mutex_lock(&s_device_link.lock);
    ++s_device_link.close_count;
    s_device_link.status.state = DEVICE_LINK_SERVICE_STATE_ADVERTISING;
    s_device_link.status.last_error = ESP_OK;
    s_device_link.status.window_remaining_ms = 0U;
    s_device_link.status.active = false;
    _host_device_link_clear_connection_locked();
    _host_device_link_next_generation_locked();
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_revoke_binding(void)
{
    device_link_service_status_t status;

    (void)pthread_mutex_lock(&s_device_link.lock);
    s_device_link.status.revoke_pending = !s_device_link.status.enabled;
    s_device_link.status.revoke_error = ESP_OK;
    if (!s_device_link.status.revoke_pending)
    {
        s_device_link.status.bound = false;
        _host_device_link_clear_connection_locked();
    }
    s_device_link.status.last_error = ESP_OK;
    _host_device_link_next_generation_locked();
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_confirm_binding(
    device_link_confirmation_token_t token, bool accept)
{
    device_link_service_status_t status;

    (void)pthread_mutex_lock(&s_device_link.lock);
    ++s_device_link.confirm_count;
    s_device_link.last_confirmation_token = token;
    const esp_err_t result = s_device_link.confirm_result;
    if (result == ESP_OK)
    {
        const ble_link_confirmation_snapshot_t confirmation =
        {
            .pending = false,
            .token = 0U,
            .numeric_comparison = 0U,
        };
        (void)device_link_confirmation_sync(&s_device_link.status,
                                            &confirmation);
        if (accept)
        {
            s_device_link.status.bound = true;
            s_device_link.status.active = false;
            s_device_link.status.window_remaining_ms = 0U;
            _host_device_link_clear_connection_locked();
            s_device_link.status.state = DEVICE_LINK_SERVICE_STATE_ADVERTISING;
        }
        _host_device_link_next_generation_locked();
    }
    status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    if (result != ESP_OK)
    {
        return result;
    }
    return event_bus_publish(
               DEVICE_LINK_SERVICE_MSG,
               DEVICE_LINK_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
               &status, sizeof(status), EVENT_BUS_PUBLISH_FLAG_UI_LATEST);
}

esp_err_t device_link_service_get_status(
    device_link_service_status_t *status)
{
    if (status == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    (void)pthread_mutex_lock(&s_device_link.lock);
    *status = s_device_link.status;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return ESP_OK;
}

bool device_link_service_is_active(void)
{
    (void)pthread_mutex_lock(&s_device_link.lock);
    const bool active = s_device_link.status.active;
    (void)pthread_mutex_unlock(&s_device_link.lock);
    return active;
}
