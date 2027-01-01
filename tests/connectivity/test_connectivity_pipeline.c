#include "app_manager_mailbox.h"
#include "connectivity_manager.h"
#include "event_bus.h"
#include "host_freertos.h"
#include "host_nv_storage.h"
#include "host_wifi_port.h"
#include "setup_wifi_adapter.h"
#include "wifi_service.h"
#include "wifi_service_port.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define TEST_TIMEOUT_MS 5000U
#define TEST_PROFILE_BYTES 1024U

/* Fixed header followed by five saved networks. */
enum
{
    PROFILE_VERSION_OFFSET = 4U,
    PROFILE_COUNT_OFFSET = 6U,
    PROFILE_ACTIVE_OFFSET = 7U,
    PROFILE_ENABLED_OFFSET = 8U,
    PROFILE_RESERVED_OFFSET = 9U,
    PROFILE_REVISION_OFFSET = 16U,
    PROFILE_ENTRIES_OFFSET = 24U,
    PROFILE_ENTRY_BYTES = 103U,
    PROFILE_ENTRY_RESERVED_OFFSET = PROFILE_ENTRIES_OFFSET + 3U,
    PROFILE_ENTRY_SSID_OFFSET = PROFILE_ENTRIES_OFFSET + 4U,
    PROFILE_ENTRY_PASSWORD_OFFSET = PROFILE_ENTRIES_OFFSET + 36U,
    PROFILE_ENTRY_TRAILING_OFFSET = PROFILE_ENTRIES_OFFSET + 101U,
    PROFILE_RECORD_BYTES = 544U,
};
#define UI_TIMEOUT_MS   2000U
#define TERMINAL_RECORD_CAPACITY 64U

#define CHECK(expression)                                                    \
    do                                                                       \
    {                                                                        \
        if (!(expression))                                                   \
        {                                                                    \
            fprintf(stderr, "CHECK failed at %s:%d: %s\n",                 \
                    __FILE__, __LINE__, #expression);                        \
            return false;                                                    \
        }                                                                    \
    } while (0)

typedef struct terminal_record
{
    connectivity_manager_operation_id_t operation_id;
    uint64_t generation;
    esp_err_t result;
    bool scan;
    bool operation_canceled;
    connectivity_manager_failure_t failure;
} terminal_record_t;

typedef struct terminal_observer
{
    pthread_mutex_t lock;
    size_t count;
    terminal_record_t records[TERMINAL_RECORD_CAPACITY];
} terminal_observer_t;

static const connectivity_manager_config_t s_manager_config =
{
    .task_priority = 4U,
    .wifi_task_priority = 4U,
};

static app_manager_ui_dispatch_fn s_real_ui_dispatch;
static atomic_bool s_block_ui_dispatch = false;
static void _sleep_one_ms(void);
static bool _save_profile(const char *ssid, const char *password,
                          connectivity_manager_operation_id_t *operation_id);
static terminal_observer_t s_terminals =
{
    .lock = PTHREAD_MUTEX_INITIALIZER,
};

static void _terminal_observer_reset(void)
{
    (void)pthread_mutex_lock(&s_terminals.lock);
    s_terminals.count = 0U;
    memset(s_terminals.records, 0, sizeof(s_terminals.records));
    (void)pthread_mutex_unlock(&s_terminals.lock);
}

static void _terminal_observer_record(
    connectivity_manager_operation_id_t operation_id, uint64_t generation,
    esp_err_t result, bool scan, bool operation_canceled,
    connectivity_manager_failure_t failure)
{
    if (operation_id == 0U)
    {
        return;
    }
    (void)pthread_mutex_lock(&s_terminals.lock);
    if (s_terminals.count < TERMINAL_RECORD_CAPACITY)
    {
        terminal_record_t *record = &s_terminals.records[s_terminals.count++];
        record->operation_id = operation_id;
        record->generation = generation;
        record->result = result;
        record->scan = scan;
        record->operation_canceled = operation_canceled;
        record->failure = failure;
    }
    (void)pthread_mutex_unlock(&s_terminals.lock);
}

static void _terminal_status_event(
    event_bus_msg_id_t msg_id, uint32_t sub_type,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)user_data;
    connectivity_manager_status_snapshot_t snapshot;
    if (msg_id == CONNECTIVITY_MANAGER_MSG &&
            sub_type == CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT &&
            connectivity_manager_decode_status(payload, payload_size, &snapshot) &&
            snapshot.operation_complete)
    {
        _terminal_observer_record(snapshot.operation_id, snapshot.generation,
                                  snapshot.last_error, false, snapshot.operation_canceled,
                                  snapshot.failure);
    }
}

static void _terminal_scan_event(
    event_bus_msg_id_t msg_id, uint32_t sub_type,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)user_data;
    if (msg_id == CONNECTIVITY_MANAGER_MSG &&
            sub_type == CONNECTIVITY_MANAGER_MSG_SUB_TYPE_SCAN_SNAPSHOT &&
            payload != NULL &&
            payload_size == sizeof(connectivity_manager_scan_snapshot_t))
    {
        const connectivity_manager_scan_snapshot_t *snapshot = payload;
        if (!snapshot->running)
        {
            _terminal_observer_record(snapshot->operation_id,
                                      snapshot->generation,
                                      snapshot->last_error, true,
                                      snapshot->operation_canceled,
                                      CONNECTIVITY_MANAGER_FAILURE_NONE);
        }
    }
}

static void _scan_ui_event(
    event_bus_msg_id_t message_id, uint32_t subtype,
    const void *payload, size_t payload_size, void *user_data)
{
    (void)message_id;
    (void)subtype;
    (void)payload;
    (void)payload_size;
    (void)user_data;
}

static uint64_t _terminal_observer_generation(
    connectivity_manager_operation_id_t operation_id, bool scan)
{
    uint64_t generation = 0U;
    (void)pthread_mutex_lock(&s_terminals.lock);
    for (size_t index = 0U; index < s_terminals.count; ++index)
    {
        const terminal_record_t *record = &s_terminals.records[index];
        if (record->operation_id == operation_id && record->scan == scan)
        {
            generation = record->generation;
            break;
        }
    }
    (void)pthread_mutex_unlock(&s_terminals.lock);
    return generation;
}

static esp_err_t _test_ui_dispatch(void (*callback)(void *), void *argument)
{
    if (atomic_load_explicit(&s_block_ui_dispatch, memory_order_acquire))
    {
        return ESP_FAIL;
    }
    return s_real_ui_dispatch(callback, argument);
}

static unsigned _terminal_observer_count(
    connectivity_manager_operation_id_t operation_id, esp_err_t result,
    bool scan)
{
    unsigned count = 0U;
    (void)pthread_mutex_lock(&s_terminals.lock);
    for (size_t index = 0U; index < s_terminals.count; ++index)
    {
        const terminal_record_t *record = &s_terminals.records[index];
        if (record->operation_id == operation_id &&
                record->result == result && record->scan == scan)
        {
            ++count;
        }
    }
    (void)pthread_mutex_unlock(&s_terminals.lock);
    return count;
}

static bool _terminal_observer_copy(
    connectivity_manager_operation_id_t operation_id, bool scan,
    terminal_record_t *output)
{
    bool found = false;
    (void)pthread_mutex_lock(&s_terminals.lock);
    for (size_t index = 0U; index < s_terminals.count; ++index)
    {
        const terminal_record_t *record = &s_terminals.records[index];
        if (record->operation_id == operation_id && record->scan == scan)
        {
            if (output != NULL)
            {
                *output = *record;
            }
            found = true;
            break;
        }
    }
    (void)pthread_mutex_unlock(&s_terminals.lock);
    return found;
}

static bool _wait_terminal(
    connectivity_manager_operation_id_t operation_id, esp_err_t result,
    bool scan)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        if (_terminal_observer_count(operation_id, result, scan) > 0U)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static void _sleep_one_ms(void)
{
    const struct timespec delay =
    {
        .tv_sec = 0,
        .tv_nsec = 1000000L,
    };
    (void)nanosleep(&delay, NULL);
}

typedef struct setup_observer
{
    setup_wifi_adapter_t adapter;
    connectivity_manager_operation_id_t requested;
    connectivity_manager_operation_id_t completed;
    unsigned terminals;
    bool initial_status;
} setup_observer_t;

static void _setup_status(const connectivity_manager_status_snapshot_t *snapshot,
                          setup_wifi_status_scope_t scope, void *argument)
{
    setup_observer_t *observer = argument;
    if (!app_manager_mailbox_is_worker())
    {
        return;
    }
    if (scope == SETUP_WIFI_STATUS_GLOBAL)
    {
        observer->initial_status = true;
    }
    if (scope == SETUP_WIFI_STATUS_OPERATION && snapshot->operation_complete)
    {
        ++observer->terminals;
        if (snapshot->last_error == ESP_ERR_NOT_FOUND)
        {
            observer->completed = snapshot->operation_id;
        }
    }
}

static esp_err_t _setup_reconnect(void *argument)
{
    setup_observer_t *observer = argument;
    if (setup_wifi_adapter_open(&observer->adapter, _setup_status, observer) != ESP_OK ||
            !observer->initial_status ||
            setup_wifi_adapter_reconnect_saved(&observer->adapter, "Missing") != ESP_OK ||
            !setup_wifi_adapter_has_operation(&observer->adapter))
    {
        return ESP_FAIL;
    }
    observer->requested = observer->adapter.operation_id;
    return ESP_OK;
}

static esp_err_t _setup_close(void *argument)
{
    setup_observer_t *observer = argument;
    if (setup_wifi_adapter_has_operation(&observer->adapter) ||
            observer->terminals != 1U || observer->completed != observer->requested)
    {
        return ESP_FAIL;
    }
    return setup_wifi_adapter_close(&observer->adapter);
}

static bool _run_on_ui(app_manager_ui_call_fn callback, void *argument)
{
    return app_manager_mailbox_call(callback, argument,
                                    UI_TIMEOUT_MS) == ESP_OK;
}

static bool _wait_status(connectivity_manager_state_t state,
                         connectivity_manager_status_snapshot_t *output)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_status_snapshot_t snapshot;
        if (connectivity_manager_get_status(&snapshot) == ESP_OK &&
                snapshot.state == state)
        {
            if (output != NULL)
            {
                *output = snapshot;
            }
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_status_failure(
    connectivity_manager_state_t state,
    connectivity_manager_failure_t failure,
    connectivity_manager_status_snapshot_t *output)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_status_snapshot_t snapshot;
        if (connectivity_manager_get_status(&snapshot) == ESP_OK &&
                snapshot.state == state && snapshot.failure == failure)
        {
            if (output != NULL)
            {
                *output = snapshot;
            }
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_status_operation(
    connectivity_manager_operation_id_t operation_id, bool complete)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_status_snapshot_t snapshot;
        if (connectivity_manager_get_status(&snapshot) == ESP_OK &&
                snapshot.operation_id == operation_id &&
                snapshot.operation_complete == complete)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _radio_scan_running(void)
{
    wifi_service_scan_snapshot_t scan;
    return wifi_service_get_scan_snapshot(&scan) == ESP_OK &&
           scan.state == WIFI_SERVICE_SCAN_RUNNING;
}

static bool _wait_scan(bool running, esp_err_t result,
                       connectivity_manager_scan_snapshot_t *output)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_scan_snapshot_t snapshot;
        if (connectivity_manager_get_scan_snapshot(&snapshot) == ESP_OK &&
                snapshot.running == running &&
                (running ? _radio_scan_running() : snapshot.last_error == result))
        {
            if (output != NULL)
            {
                *output = snapshot;
            }
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_scan_operation(
    connectivity_manager_operation_id_t operation_id, bool running)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_scan_snapshot_t snapshot;
        if (connectivity_manager_get_scan_snapshot(&snapshot) == ESP_OK &&
                snapshot.operation_id == operation_id &&
                snapshot.running == running && (!running || _radio_scan_running()))
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_wifi_enabled(bool enabled)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_status_snapshot_t snapshot;
        if (connectivity_manager_get_status(&snapshot) == ESP_OK &&
                snapshot.wifi_enabled == enabled)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static esp_err_t _submit_event(wifi_service_port_event_type_t type,
                               wifi_service_failure_t failure,
                               uint32_t ipv4_address)
{
    const wifi_service_port_event_t event =
    {
        .type = type,
        .epoch = host_wifi_port_epoch(),
        .status = failure == WIFI_SERVICE_FAILURE_NONE ? ESP_OK : ESP_FAIL,
        .failure = failure,
        .ipv4_address = ipv4_address,
        .scan_id = host_wifi_port_scan_id(),
    };
    return wifi_service_port_submit_event(&event);
}

static esp_err_t _submit_event_with_epoch(
    wifi_service_port_event_type_t type, uint64_t epoch)
{
    const wifi_service_port_event_t event =
    {
        .type = type,
        .epoch = epoch,
        .status = ESP_OK,
        .scan_id = host_wifi_port_scan_id(),
    };
    return wifi_service_port_submit_event(&event);
}

static bool _wait_wifi_service_status(wifi_service_state_t state)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t snapshot;
        if (wifi_service_get_status(&snapshot) == ESP_OK &&
                snapshot.state == state)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_wifi_service_attempt(
    wifi_service_operation_id_t previous,
    wifi_service_operation_id_t *operation_id,
    connectivity_manager_status_snapshot_t *status)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t snapshot;
        if (wifi_service_get_status(&snapshot) == ESP_OK &&
                snapshot.operation_id != 0U &&
                snapshot.operation_id != previous &&
                snapshot.state == WIFI_SERVICE_STATE_CONNECTING &&
                connectivity_manager_get_status(status) == ESP_OK &&
                status->state == CONNECTIVITY_MANAGER_STATE_CONNECTING)
        {
            *operation_id = snapshot.operation_id;
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static void _set_scan_record(const char *ssid,
                             wifi_service_security_t security)
{
    wifi_service_port_scan_record_t record;
    memset(&record, 0, sizeof(record));
    const size_t length = strlen(ssid);
    memcpy(record.ssid, ssid, length);
    record.ssid_length = (uint8_t)length;
    record.rssi = -42;
    record.channel = 6U;
    record.security = security;
    host_wifi_port_set_scan_records(&record, 1U, false);
}

static bool _complete_connection(uint32_t ipv4_address)
{
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_CONNECTED,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_WAITING_IP, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_GOT_IP,
                        WIFI_SERVICE_FAILURE_NONE, ipv4_address) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IP_READY, NULL));
    return true;
}

static bool _wait_driver_credentials(
    wifi_service_port_credentials_t *credentials)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        if (host_wifi_port_last_credentials(credentials))
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _request_personal_connect(
    const char *ssid, const char *password,
    connectivity_manager_operation_id_t *operation_id)
{
    const connectivity_manager_credentials_t credentials =
    {
        .ssid = ssid,
        .ssid_length = strlen(ssid),
        .password = password,
        .password_length = strlen(password),
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    return connectivity_manager_request_connect(
               &credentials, operation_id) == ESP_OK;
}

static bool _test_wifi_cancel_dispositions(void)
{
    const wifi_service_config_t config =
    {
        .task_priority = 4U,
    };
    wifi_service_session_id_t session_id = 0U;
    wifi_service_operation_id_t disconnect_id = 0U;
    wifi_service_operation_id_t scan_id = 0U;
    wifi_service_cancel_disposition_t disposition =
        WIFI_SERVICE_CANCEL_FAILURE;

    host_wifi_port_reset();
    disposition = WIFI_SERVICE_CANCEL_ACCEPTED;
    CHECK(wifi_service_cancel(1U, 1U, &disposition) ==
          ESP_ERR_INVALID_STATE);
    CHECK(disposition == WIFI_SERVICE_CANCEL_FAILURE);
    disposition = WIFI_SERVICE_CANCEL_ACCEPTED;
    CHECK(wifi_service_cancel(0U, 1U, &disposition) ==
          ESP_ERR_INVALID_ARG);
    CHECK(disposition == WIFI_SERVICE_CANCEL_FAILURE);
    CHECK(wifi_service_init(&config) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_IDLE));
    CHECK(wifi_service_session_open(&session_id) == ESP_OK);
    CHECK(wifi_service_cancel(session_id, UINT64_MAX, &disposition) ==
          ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_NOT_FOUND);

    host_wifi_port_gate(HOST_WIFI_PORT_STOP, true);
    CHECK(wifi_service_request_disconnect(session_id, &disconnect_id) ==
          ESP_OK);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_STOP,
                                   TEST_TIMEOUT_MS));
    CHECK(wifi_service_cancel(session_id, disconnect_id, &disposition) ==
          ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_TERMINAL_ALREADY_CLAIMED);
    host_wifi_port_release_gate(HOST_WIFI_PORT_STOP);

    bool disconnect_complete = false;
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t snapshot;

        if (wifi_service_get_status(&snapshot) == ESP_OK &&
                snapshot.operation_id == disconnect_id && snapshot.operation_complete &&
                snapshot.operation_result == ESP_OK &&
                snapshot.operation_failure == WIFI_SERVICE_FAILURE_NONE)
        {
            CHECK(!snapshot.operation_canceled);
            disconnect_complete = true;
            break;
        }
        _sleep_one_ms();
    }
    CHECK(disconnect_complete);
    CHECK(wifi_service_cancel(session_id, disconnect_id, &disposition) ==
          ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_NOT_FOUND);

    CHECK(wifi_service_request_scan(session_id, &scan_id) == ESP_OK);
    CHECK(wifi_service_cancel(session_id, scan_id, &disposition) == ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_ACCEPTED);
    bool scan_canceled = false;
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_scan_snapshot_t snapshot;

        if (wifi_service_get_scan_snapshot(&snapshot) == ESP_OK &&
                snapshot.operation_id == scan_id &&
                snapshot.state == WIFI_SERVICE_SCAN_CANCELED)
        {
            CHECK(snapshot.operation_canceled);
            scan_canceled = true;
            break;
        }
        _sleep_one_ms();
    }
    CHECK(scan_canceled);
    CHECK(wifi_service_session_close(session_id) == ESP_OK);
    CHECK(wifi_service_deinit(WIFI_SERVICE_WAIT_FOREVER) == ESP_OK);
    disposition = WIFI_SERVICE_CANCEL_ACCEPTED;
    CHECK(wifi_service_cancel(session_id, scan_id, &disposition) == ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_NOT_FOUND);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _wait_driver_ssid(const char *ssid)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_port_credentials_t credentials;
        if (host_wifi_port_last_credentials(&credentials) &&
                credentials.ssid_length == strlen(ssid) &&
                memcmp(credentials.ssid, ssid,
                       credentials.ssid_length) == 0)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _test_operation_arbitration(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t first = 0U;
    connectivity_manager_operation_id_t pending = 0U;
    connectivity_manager_operation_id_t replacement = 0U;
    CHECK(_request_personal_connect("First AP", "password1", &first));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_request_personal_connect("Pending AP", "password2", &pending));
    CHECK(_request_personal_connect("Replacement AP", "password3",
                                    &replacement));
    CHECK(_wait_terminal(pending, ESP_ERR_NOT_FINISHED, false));
    CHECK(_wait_terminal(first, ESP_ERR_NOT_FINISHED, false));
    CHECK(_wait_driver_ssid("Replacement AP"));
    CHECK(_complete_connection(UINT32_C(0x0602a8c0)));
    CHECK(_wait_terminal(replacement, ESP_OK, false));
    CHECK(_terminal_observer_count(first, ESP_ERR_NOT_FINISHED, false) == 1U);
    CHECK(_terminal_observer_count(pending, ESP_ERR_NOT_FINISHED, false) == 1U);
    CHECK(_terminal_observer_count(replacement, ESP_OK, false) == 1U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(wifi_service_test_credentials_are_zero());

    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    connectivity_manager_operation_id_t active_scan = 0U;
    connectivity_manager_operation_id_t connect = 0U;
    connectivity_manager_operation_id_t rejected_scan = 0U;
    CHECK(connectivity_manager_request_scan(&active_scan) == ESP_OK);
    CHECK(_wait_scan_operation(active_scan, true));
    CHECK(_request_personal_connect("Priority AP", "password4", &connect));
    CHECK(connectivity_manager_request_scan(&rejected_scan) == ESP_OK);
    CHECK(_wait_terminal(rejected_scan, ESP_ERR_INVALID_STATE, true));
    CHECK(_wait_terminal(active_scan, ESP_ERR_NOT_FINISHED, true));
    CHECK(_wait_driver_ssid("Priority AP"));
    CHECK(_complete_connection(UINT32_C(0x0702a8c0)));
    CHECK(_wait_terminal(connect, ESP_OK, false));
    CHECK(_terminal_observer_count(active_scan, ESP_ERR_NOT_FINISHED, true) ==
          1U);
    CHECK(_terminal_observer_count(rejected_scan, ESP_ERR_INVALID_STATE,
                                   true) == 1U);
    CHECK(_terminal_observer_count(connect, ESP_OK, false) == 1U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_candidate_failure_terminal(
    wifi_service_failure_t service_failure,
    connectivity_manager_failure_t expected_failure)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t operation_id = 0U;
    CHECK(_request_personal_connect("Failure AP", "password1",
                                    &operation_id));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    if (service_failure == WIFI_SERVICE_FAILURE_DHCP_TIMEOUT)
    {
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_CONNECTED,
                            WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_WAITING_IP, NULL));
    }
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        service_failure, 0U) == ESP_OK);
    CHECK(_wait_terminal(operation_id, ESP_FAIL, false));
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               expected_failure, NULL));
    CHECK(_terminal_observer_count(operation_id, ESP_FAIL, false) == 1U);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_cancel_failure_terminal(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t operation_id = 0U;
    CHECK(_request_personal_connect("Cancel Failure AP", "password1",
                                    &operation_id));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_wait_driver_ssid("Cancel Failure AP"));

    /* Queue admission is not a cancellation acknowledgement.  Force the
     * worker's credential cleanup to fail and require a failed terminal. */
    host_wifi_port_gate(HOST_WIFI_PORT_STOP, true);
    CHECK(connectivity_manager_cancel(operation_id) == ESP_OK);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_STOP, TEST_TIMEOUT_MS));
    host_wifi_port_fail_next(HOST_WIFI_PORT_CLEAR_CREDENTIALS, 1U, ESP_FAIL);
    host_wifi_port_release_gate(HOST_WIFI_PORT_STOP);
    const bool cancel_terminal = _wait_terminal(operation_id, ESP_FAIL, false);
    CHECK(cancel_terminal);

    terminal_record_t terminal;
    CHECK(_terminal_observer_copy(operation_id, false, &terminal));
    CHECK(terminal.result == ESP_FAIL);
    CHECK(terminal.failure == CONNECTIVITY_MANAGER_FAILURE_RADIO_UNAVAILABLE);
    CHECK(!terminal.operation_canceled);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_save_profile_does_not_connect(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    const unsigned connects =
        host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    const connectivity_manager_credentials_t credentials =
    {
        .ssid = "Saved AP",
        .ssid_length = sizeof("Saved AP") - 1U,
        .password = "password1",
        .password_length = sizeof("password1") - 1U,
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    connectivity_manager_operation_id_t operation_id = 0U;
    connectivity_manager_status_snapshot_t status;

    CHECK(connectivity_manager_request_save_profile(
              &credentials, &operation_id) == ESP_OK);
    CHECK(_wait_terminal(operation_id, ESP_OK, false));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.saved_profile);
    CHECK(status.failure == CONNECTIVITY_MANAGER_FAILURE_NONE);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_missing_profile_terminals(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    setup_observer_t observer = {0};
    connectivity_manager_operation_id_t forget = 0U;
    CHECK(_run_on_ui(_setup_reconnect, &observer));
    CHECK(_wait_terminal(observer.requested, ESP_ERR_NOT_FOUND, false));
    CHECK(connectivity_manager_request_forget(&forget) == ESP_OK);
    CHECK(_wait_terminal(forget, ESP_ERR_NOT_FOUND, false));
    CHECK(_run_on_ui(_setup_close, &observer));

    const connectivity_manager_operation_id_t operations[] =
    {
        observer.requested,
        forget,
    };
    for (size_t index = 0U;
            index < sizeof(operations) / sizeof(operations[0]); ++index)
    {
        terminal_record_t terminal;
        CHECK(_terminal_observer_copy(operations[index], false, &terminal));
        CHECK(terminal.failure == CONNECTIVITY_MANAGER_FAILURE_NONE);
        CHECK(!terminal.operation_canceled);
    }
    CHECK(host_nv_storage_erase_count() == 0U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_power_on_without_profile(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    const unsigned stops_before =
        host_wifi_port_call_count(HOST_WIFI_PORT_STOP);
    connectivity_manager_operation_id_t power = 0U;
    CHECK(connectivity_manager_request_wifi_power_on(&power) == ESP_OK);
    CHECK(_wait_terminal(power, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.wifi_enabled);
    CHECK(!status.manual_hold);
    CHECK(!status.radio_idle_timeout);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IDLE);
    CHECK(!status.saved_profile);

    /* A foreground scan is allowed when the switch is on, and it refreshes
     * the idle window instead of letting it expire mid-interaction. */
    connectivity_manager_operation_id_t scan = 0U;
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_scan(false, ESP_OK, NULL));
    CHECK(_wait_terminal(scan, ESP_OK, true));
    CHECK(_wait_status_operation(0U, false));

    /* The worker polls every second; advancing past that wake-up lets the
     * policy check expire the window and stop the radio by itself. */
    host_freertos_advance_ticks(1200U);
    CHECK(_wait_wifi_enabled(false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.manual_hold);
    CHECK(status.radio_idle_timeout);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IDLE);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_STOP) > stops_before);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_power_on_with_profile(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    const connectivity_manager_credentials_t credentials =
    {
        .ssid = "Power On AP",
        .ssid_length = sizeof("Power On AP") - 1U,
        .password = "password1",
        .password_length = sizeof("password1") - 1U,
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    connectivity_manager_operation_id_t saved = 0U;
    CHECK(connectivity_manager_request_save_profile(
              &credentials, &saved) == ESP_OK);
    CHECK(_wait_terminal(saved, ESP_OK, false));
    _set_scan_record("Power On AP", WIFI_SERVICE_SECURITY_PERSONAL);

    connectivity_manager_operation_id_t power = 0U;
    CHECK(connectivity_manager_request_wifi_power_on(&power) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_wait_terminal(power, ESP_OK, false));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(power, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.wifi_enabled);
    CHECK(!status.manual_hold);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY);

    /* With a saved network the idle window does not apply: a completed
     * connection must survive an advance well past the configured window. */
    host_freertos_advance_ticks(1200U);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IP_READY, NULL));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.wifi_enabled);
    CHECK(!status.radio_idle_timeout);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_idle_window_activity_refresh(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 2000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t power = 0U;
    CHECK(connectivity_manager_request_wifi_power_on(&power) == ESP_OK);
    CHECK(_wait_terminal(power, ESP_OK, false));
    host_freertos_advance_ticks(1000U);
    CHECK(_wait_wifi_enabled(true));

    connectivity_manager_operation_id_t scan = 0U;
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_scan(false, ESP_OK, NULL));
    CHECK(_wait_terminal(scan, ESP_OK, true));
    CHECK(_wait_status_operation(0U, false));

    /* 1000 ms more is past the original window but inside the refreshed one. */
    host_freertos_advance_ticks(1000U);
    CHECK(_wait_wifi_enabled(true));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.radio_idle_timeout);

    host_freertos_advance_ticks(1500U);
    CHECK(_wait_wifi_enabled(false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.radio_idle_timeout);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_idle_window_suspend_resume(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t power = 0U;
    CHECK(connectivity_manager_request_wifi_power_on(&power) == ESP_OK);
    CHECK(_wait_terminal(power, ESP_OK, false));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    /* Standby must not count against the window: the radio is already off
     * while suspended, and the wake gives a fresh full window. */
    host_freertos_advance_ticks(1200U);
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_wifi_enabled(true));
    host_freertos_advance_ticks(1200U);
    CHECK(_wait_wifi_enabled(false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.radio_idle_timeout);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_idle_parking_ownership(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 0U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t power = 0U;
    CHECK(connectivity_manager_request_wifi_power_on(&power) == ESP_OK);
    CHECK(_wait_terminal(power, ESP_OK, false));

    connectivity_manager_set_idle(true);
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, &status));
    CHECK(status.wifi_enabled && !status.saved_profile);

    connectivity_manager_set_idle(false);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.wifi_enabled && status.radio_available);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STARTED);

    connectivity_manager_set_idle(true);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    connectivity_manager_set_idle(false);
    CHECK(host_freertos_wait_queues_empty(TEST_TIMEOUT_MS));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_SUSPENDED);
    CHECK(status.wifi_enabled);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);

    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.wifi_enabled && status.radio_available);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_scan_with_policy_off_stops_radio(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    const unsigned stops_before =
        host_wifi_port_call_count(HOST_WIFI_PORT_STOP);

    /* BLE provisioning scans before any profile exists; the manager must be
     * allowed to power the radio transiently and stop it again afterwards. */
    connectivity_manager_operation_id_t scan = 0U;
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_scan(false, ESP_OK, NULL));
    CHECK(_wait_terminal(scan, ESP_OK, true));
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.wifi_enabled);
    CHECK(status.manual_hold);
    CHECK(!status.radio_idle_timeout);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_STOP) > stops_before);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_hex_psk_recovery(void)
{
    static const char hex_psk[] =
        "0123456789abcdef0123456789ABCDEF0123456789abcdef0123456789ABCDEF";
    static const char ssid[] = "Hex PSK AP";
    const size_t hex_length = sizeof(hex_psk) - 1U;
    CHECK(hex_length == 64U);

    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    const connectivity_manager_credentials_t credentials =
    {
        .ssid = ssid,
        .ssid_length = sizeof(ssid) - 1U,
        .password = hex_psk,
        .password_length = hex_length,
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    connectivity_manager_operation_id_t operation_id = 0U;
    CHECK(connectivity_manager_request_connect(
              &credentials, &operation_id) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    wifi_service_port_credentials_t driver_credentials;
    CHECK(_wait_driver_credentials(&driver_credentials));
    CHECK(driver_credentials.password_length == hex_length);
    CHECK(memcmp(driver_credentials.password, hex_psk, hex_length) == 0);
    CHECK(_complete_connection(UINT32_C(0x0a02a8c0)));
    CHECK(_wait_terminal(operation_id, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IP_READY, &status));
    CHECK(status.saved_profile);
    CHECK(status.profile_persisted);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);

    /* A fresh service/radio instance must reload the same 64-byte ASCII PSK
     * through the scan-match cycle. */
    host_wifi_port_reset();
    _terminal_observer_reset();
    _set_scan_record("Hex PSK AP", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t auto_start = 0U;
    CHECK(connectivity_manager_request_wifi_enable(&auto_start) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_wait_driver_credentials(&driver_credentials));
    CHECK(driver_credentials.password_length == hex_length);
    CHECK(memcmp(driver_credentials.password, hex_psk, hex_length) == 0);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_profile_persistence_rollback(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    const char invalid_ssid[] = {'A', '\0', 'P'};
    const char invalid_password[] =
    {
        'p', 'a', 's', 's', '\0', 'o', 'r', 'd',
    };
    connectivity_manager_credentials_t credentials =
    {
        .ssid = invalid_ssid,
        .ssid_length = sizeof(invalid_ssid),
        .password = "password1",
        .password_length = sizeof("password1") - 1U,
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    connectivity_manager_operation_id_t invalid = 0U;
    CHECK(connectivity_manager_request_connect(&credentials, &invalid) ==
          ESP_ERR_INVALID_ARG);
    CHECK(invalid == 0U);
    credentials.ssid = "Persist AP";
    credentials.ssid_length = sizeof("Persist AP") - 1U;
    credentials.password = invalid_password;
    credentials.password_length = sizeof(invalid_password);
    CHECK(connectivity_manager_request_connect(&credentials, &invalid) ==
          ESP_ERR_INVALID_ARG);
    CHECK(invalid == 0U);

    connectivity_manager_operation_id_t connect = 0U;
    CHECK(_request_personal_connect("Persist AP", "password1", &connect));
    CHECK(_complete_connection(UINT32_C(0x0102a8c0)));
    CHECK(_wait_terminal(connect, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.saved_profile);
    CHECK(status.profile_persisted);
    CHECK(status.wifi_enabled);
    CHECK(status.profile_revision == 1U);
    const unsigned connect_writes = host_nv_storage_set_count();
    uint8_t saved[TEST_PROFILE_BYTES];
    size_t saved_size = 0U;
    CHECK(host_nv_storage_copy(saved, sizeof(saved), &saved_size));
    CHECK(saved_size == PROFILE_RECORD_BYTES);

    connectivity_manager_operation_id_t disable = 0U;
    CHECK(connectivity_manager_request_wifi_disable(&disable) == ESP_OK);
    CHECK(_wait_terminal(disable, ESP_OK, false));
    CHECK(_wait_wifi_enabled(false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.profile_revision == 1U);
    CHECK(host_nv_storage_set_count() == connect_writes + 1U);

    _set_scan_record("Persist AP", WIFI_SERVICE_SECURITY_PERSONAL);
    connectivity_manager_operation_id_t enable = 0U;
    CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_complete_connection(UINT32_C(0x0120a8c0)));
    CHECK(_wait_terminal(enable, ESP_OK, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.profile_revision == 1U);
    CHECK(host_nv_storage_set_count() == connect_writes + 2U);

    const unsigned policy_writes = host_nv_storage_set_count();
    connectivity_manager_operation_id_t unchanged = 0U;
    CHECK(connectivity_manager_request_wifi_enable(&unchanged) == ESP_OK);
    CHECK(_wait_terminal(unchanged, ESP_OK, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.link_operation_id == unchanged);
    CHECK(strcmp(status.requested_ssid, "Persist AP") == 0);
    CHECK(status.profile_revision == 1U);
    CHECK(host_nv_storage_set_count() == policy_writes);

    host_nv_storage_fail_next_set(ESP_FAIL);
    connectivity_manager_operation_id_t candidate = 0U;
    CHECK(_request_personal_connect("Candidate AP", "candidate1", &candidate));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_complete_connection(UINT32_C(0x0402a8c0)));
    CHECK(_wait_terminal(candidate, ESP_FAIL, false));
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IP_READY,
                               CONNECTIVITY_MANAGER_FAILURE_STORAGE,
                               &status));
    CHECK(strcmp(status.ssid, "Persist AP") == 0);
    CHECK(strcmp(status.connected_ssid, "Candidate AP") == 0);
    CHECK(status.link_operation_id == 0U && status.requested_ssid[0] == '\0');
    CHECK(status.attempt_ssid[0] == '\0');
    CHECK(status.saved_profile);
    CHECK(!status.profile_persisted);
    uint8_t retained[TEST_PROFILE_BYTES];
    size_t retained_size = 0U;
    CHECK(host_nv_storage_copy(retained, sizeof(retained), &retained_size));
    CHECK(retained_size == saved_size);
    CHECK(memcmp(retained, saved, retained_size) == 0);
    CHECK(_terminal_observer_count(candidate, ESP_FAIL, false) == 1U);

    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_profile_snapshot_t profiles;
    CHECK(connectivity_manager_get_profiles(&profiles) == ESP_OK);
    CHECK(profiles.count == 1U);
    CHECK(strcmp(profiles.profiles[0].ssid, "Persist AP") == 0);
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.saved_profile);
    CHECK(status.profile_revision == 1U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_active_radio_failure_terminal(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t saved = 0U;
    CHECK(_save_profile("Radio Fail", "radiofail1", &saved));
    CHECK(_wait_terminal(saved, ESP_OK, false));

    host_wifi_port_fail_next(HOST_WIFI_PORT_INIT, 1U, ESP_FAIL);
    connectivity_manager_operation_id_t reconnect = 0U;
    CHECK(connectivity_manager_request_wifi_enable(&reconnect) == ESP_OK);
    CHECK(_wait_terminal(reconnect, ESP_FAIL, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_RADIO_UNAVAILABLE,
                               &status));
    CHECK(!status.radio_available);
    CHECK(!status.wifi_enabled);
    CHECK(status.manual_hold);
    CHECK(_terminal_observer_count(reconnect, ESP_FAIL, false) == 1U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_scan_suspend_resume(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t saved = 0U;
    CHECK(_save_profile("Suspend Scan", "suspend1", &saved));
    CHECK(_wait_terminal(saved, ESP_OK, false));
    _set_scan_record("Suspend Scan", WIFI_SERVICE_SECURITY_PERSONAL);

    connectivity_manager_operation_id_t enable = 0U;
    CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    CHECK(_wait_scan(true, ESP_OK, NULL));

    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    CHECK(_wait_terminal(enable, ESP_ERR_NOT_FINISHED, true));
    const unsigned suspended_connects =
        host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);

    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) ==
          suspended_connects);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_complete_connection(UINT32_C(0x0802a8c0)));
    CHECK(_wait_terminal(enable, ESP_OK, false));
    CHECK(_terminal_observer_count(enable, ESP_OK, false) == 1U);
    CHECK(_terminal_observer_count(enable, ESP_ERR_NOT_FINISHED, true) == 1U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_invalid_profile_record(const uint8_t record[], size_t size)
{
    host_nv_storage_reset();
    host_nv_storage_seed(record, size);
    const unsigned connect_before =
        host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_INTERNAL,
                               &status));
    CHECK(!status.saved_profile);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connect_before);
    CHECK(host_nv_storage_erase_count() == 0U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    uint8_t retained[TEST_PROFILE_BYTES];
    size_t retained_size = 0U;
    CHECK(host_nv_storage_copy(retained, sizeof(retained), &retained_size));
    CHECK(retained_size == size);
    CHECK(memcmp(retained, record, size) == 0);
    return true;
}

static bool _test_profile_read_failure_classification(void)
{
    host_nv_storage_reset();
    host_nv_storage_fail_next_get(ESP_FAIL);
    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_status_snapshot_t status;

    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_STORAGE,
                               &status));
    CHECK(status.last_error == ESP_FAIL);
    CHECK(!status.saved_profile);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_invalid_profile(const uint8_t saved_record[],
                                  size_t saved_size)
{
    connectivity_manager_status_snapshot_t status;
    uint8_t corrupted[TEST_PROFILE_BYTES];
    CHECK(saved_size == PROFILE_RECORD_BYTES);
    CHECK(saved_size <= sizeof(corrupted));

    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_VERSION_OFFSET] ^= UINT8_C(0x7f);
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ENABLED_OFFSET] = 2U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    /* A saved slot whose SSID is empty must be rejected. */
    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ENTRY_SSID_OFFSET] = 0U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    /* A personal entry with an empty password must be rejected. */
    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ENTRY_PASSWORD_OFFSET] = 0U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ENTRY_RESERVED_OFFSET] = 1U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ENTRY_TRAILING_OFFSET] = 1U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    /* The count must stay inside the reserved slot array. */
    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_COUNT_OFFSET] = 6U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    /* An empty list cannot select an active entry. */
    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_COUNT_OFFSET] = 0U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    /* The active index must address a saved entry. */
    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_ACTIVE_OFFSET] = 1U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    memcpy(corrupted, saved_record, saved_size);
    corrupted[PROFILE_RESERVED_OFFSET] = 1U;
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    memcpy(corrupted, saved_record, saved_size);
    memset(corrupted + PROFILE_REVISION_OFFSET, 0,
           sizeof(uint64_t));
    CHECK(_test_invalid_profile_record(corrupted, saved_size));

    host_nv_storage_seed(saved_record, saved_size - 1U);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_INTERNAL,
                               &status));
    CHECK(!status.saved_profile);
    size_t retained_size = 0U;
    CHECK(host_nv_storage_copy(NULL, 0U, &retained_size));
    CHECK(retained_size == saved_size - 1U);
    CHECK(host_nv_storage_erase_count() == 0U);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);

    memcpy(corrupted, saved_record, saved_size);
    corrupted[saved_size] = 0U;
    host_nv_storage_seed(corrupted, saved_size + 1U);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_INTERNAL,
                               &status));
    CHECK(!status.saved_profile);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_manager_deinit_retry(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    /* Lazy initialization means deinit alone cannot exercise the port gate:
     * start one scan first so the radio executor is actually present. */
    connectivity_manager_operation_id_t scan_start = 0U;
    CHECK(connectivity_manager_request_scan(&scan_start) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    host_wifi_port_gate(HOST_WIFI_PORT_DEINIT, true);
    CHECK(connectivity_manager_deinit(20U) == ESP_ERR_TIMEOUT);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_DEINIT, TEST_TIMEOUT_MS));
    connectivity_manager_operation_id_t operation_id = 0U;
    CHECK(connectivity_manager_request_scan(&operation_id) ==
          ESP_ERR_INVALID_STATE);
    CHECK(operation_id == 0U);
    host_wifi_port_release_gate(HOST_WIFI_PORT_DEINIT);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());

    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    CHECK(connectivity_manager_request_scan(&scan_start) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    host_wifi_port_fail_next(HOST_WIFI_PORT_DEINIT, 1U, ESP_FAIL);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_FAIL);
    CHECK(connectivity_manager_request_scan(&operation_id) ==
          ESP_ERR_INVALID_STATE);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_manager_deinit_terminal(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t connect = 0U;
    CHECK(_request_personal_connect("Deinit AP", "password1", &connect));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_wait_terminal(connect, ESP_ERR_NOT_FINISHED, false));
    CHECK(_terminal_observer_count(connect, ESP_ERR_NOT_FINISHED, false) ==
          1U);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_terminal_outbox_deinit_barrier(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    atomic_store_explicit(&s_block_ui_dispatch, false, memory_order_release);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t connect = 0U;
    CHECK(_request_personal_connect("Outbox AP", "password1", &connect));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    atomic_store_explicit(&s_block_ui_dispatch, true, memory_order_release);
    connectivity_manager_operation_id_t scans[CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH];
    host_freertos_pause_queue_receive(true);
    for (size_t index = 0U; index < CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH; ++index)
    {
        CHECK(connectivity_manager_request_scan(&scans[index]) == ESP_OK);
    }
    host_freertos_pause_queue_receive(false);
    const connectivity_manager_operation_id_t last = scans[CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH - 1U];
    connectivity_manager_scan_snapshot_t cached;
    CHECK(_wait_scan_operation(last, false));
    CHECK(connectivity_manager_get_scan_snapshot(&cached) == ESP_OK);
    CHECK(cached.operation_id == last);
    CHECK(cached.last_error == ESP_ERR_INVALID_STATE);
    CHECK(_terminal_observer_count(scans[0], ESP_ERR_INVALID_STATE,
                                   true) == 0U);

    CHECK(connectivity_manager_deinit(20U) == ESP_ERR_TIMEOUT);
    atomic_store_explicit(&s_block_ui_dispatch, false, memory_order_release);
    CHECK(_wait_terminal(last, ESP_ERR_INVALID_STATE, true));
    CHECK(_terminal_observer_generation(last, true) == cached.generation);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_wait_terminal(connect, ESP_ERR_NOT_FINISHED, false));
    for (size_t index = 0U; index < CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH; ++index)
    {
        CHECK(_terminal_observer_count(scans[index], ESP_ERR_INVALID_STATE, true) == 1U);
    }
    CHECK(_terminal_observer_count(connect, ESP_ERR_NOT_FINISHED, false) ==
          1U);
    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(wifi_service_test_credentials_are_zero());
    return true;
}

static bool _test_manager_init_resource_failures(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    const unsigned live_semaphores = host_freertos_live_semaphores();
    const unsigned live_queues = host_freertos_live_queues();
    const unsigned live_tasks = host_freertos_live_tasks();
    const unsigned init_calls =
        host_wifi_port_call_count(HOST_WIFI_PORT_INIT);

    connectivity_manager_config_t invalid = s_manager_config;
    invalid.task_priority = configMAX_PRIORITIES;
    CHECK(connectivity_manager_init(&invalid) == ESP_ERR_INVALID_ARG);
    invalid = s_manager_config;
    invalid.wifi_task_priority = configMAX_PRIORITIES;
    CHECK(connectivity_manager_init(&invalid) == ESP_ERR_INVALID_ARG);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_INIT) == init_calls);
    CHECK(host_freertos_live_semaphores() == live_semaphores);
    CHECK(host_freertos_live_queues() == live_queues);
    CHECK(host_freertos_live_tasks() == live_tasks);

    host_freertos_fail_semaphore_create_after(1U);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_ERR_NO_MEM);
    CHECK(host_freertos_live_semaphores() == live_semaphores);
    CHECK(host_freertos_live_queues() == live_queues);
    CHECK(host_freertos_live_tasks() == live_tasks);

    host_freertos_reset_controls();
    host_freertos_fail_next_queue_creates(1U);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_ERR_NO_MEM);
    CHECK(host_freertos_live_semaphores() == live_semaphores);
    CHECK(host_freertos_live_queues() == live_queues);
    CHECK(host_freertos_live_tasks() == live_tasks);

    host_freertos_reset_controls();
    host_freertos_fail_next_task_creates(1U);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_ERR_NO_MEM);
    CHECK(host_freertos_live_semaphores() == live_semaphores);
    CHECK(host_freertos_live_queues() == live_queues);
    CHECK(host_freertos_live_tasks() == live_tasks);
    host_freertos_reset_controls();
    return true;
}

static bool _test_clear_persisted_profile_lifecycle(void)
{
    static const uint8_t stored_profile[] =
    {
        0x57U, 0x46U, 0x50U, 0x31U,
    };
    uint8_t retained[sizeof(stored_profile)];
    size_t retained_size = 0U;

    host_nv_storage_reset();
    host_wifi_port_reset();
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_OK);
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_OK);
    CHECK(host_nv_storage_erase_count() == 0U);

    host_nv_storage_seed(stored_profile, sizeof(stored_profile));
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_OK);
    CHECK(host_nv_storage_erase_count() == 1U);
    CHECK(!host_nv_storage_copy(NULL, 0U, NULL));
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_OK);
    CHECK(host_nv_storage_erase_count() == 1U);

    host_nv_storage_seed(stored_profile, sizeof(stored_profile));
    host_nv_storage_fail_next_erase(ESP_FAIL);
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_FAIL);
    CHECK(host_nv_storage_erase_count() == 1U);
    CHECK(host_nv_storage_copy(retained, sizeof(retained), &retained_size));
    CHECK(retained_size == sizeof(stored_profile));
    CHECK(memcmp(retained, stored_profile, sizeof(stored_profile)) == 0);
    CHECK(connectivity_manager_clear_persisted_profile() == ESP_OK);
    CHECK(host_nv_storage_erase_count() == 2U);

    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    host_nv_storage_seed(stored_profile, sizeof(stored_profile));
    CHECK(connectivity_manager_clear_persisted_profile() ==
          ESP_ERR_INVALID_STATE);
    CHECK(host_nv_storage_erase_count() == 2U);
    CHECK(host_nv_storage_copy(retained, sizeof(retained), &retained_size));
    CHECK(retained_size == sizeof(stored_profile));
    CHECK(memcmp(retained, stored_profile, sizeof(stored_profile)) == 0);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static bool _test_queue_overflow(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    host_freertos_pause_queue_receive(true);
    for (size_t index = 0U;
            index < CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH; ++index)
    {
        connectivity_manager_operation_id_t operation_id = 0U;
        CHECK(connectivity_manager_request_scan(&operation_id) == ESP_OK);
        CHECK(operation_id != 0U);
    }
    connectivity_manager_operation_id_t rejected_operation_id = 0U;
    CHECK(connectivity_manager_request_scan(&rejected_operation_id) ==
          ESP_ERR_NO_MEM);
    CHECK(rejected_operation_id == 0U);
    host_freertos_pause_queue_receive(false);
    CHECK(host_freertos_wait_queues_empty(TEST_TIMEOUT_MS));
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());

    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    connectivity_manager_operation_id_t scan = 0U;
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan_operation(scan, true));
    CHECK(host_freertos_wait_queues_empty(TEST_TIMEOUT_MS));
    host_freertos_pause_queue_receive(true);
    for (size_t index = 0U; index < CONFIG_WIFI_SERVICE_QUEUE_DEPTH; ++index)
    {
        CHECK(_submit_event_with_epoch(
                  WIFI_SERVICE_PORT_EVENT_LOST_IP,
                  host_wifi_port_epoch()) == ESP_OK);
    }
    CHECK(_submit_event_with_epoch(
              WIFI_SERVICE_PORT_EVENT_LOST_IP,
              host_wifi_port_epoch()) == ESP_ERR_NO_MEM);
    host_freertos_pause_queue_receive(false);
    CHECK(host_freertos_wait_queues_empty(TEST_TIMEOUT_MS));
    CHECK(_wait_terminal(scan, ESP_ERR_NO_MEM, true));
    connectivity_manager_scan_snapshot_t scan_snapshot;
    CHECK(_wait_scan(false, ESP_ERR_NO_MEM, &scan_snapshot));
    CHECK(scan_snapshot.operation_id == scan);
    CHECK(connectivity_manager_get_scan_snapshot(&scan_snapshot) == ESP_OK);
    CHECK(scan_snapshot.operation_id == scan);
    CHECK(!scan_snapshot.running);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    return true;
}

static void *_release_binary_give(void *argument)
{
    (void)argument;
    for (unsigned attempt = 0U; attempt < 10U; ++attempt)
    {
        _sleep_one_ms();
    }
    host_freertos_release_binary_give();
    return NULL;
}

static bool _test_control_completion_generation(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    /* Lazy radio initialization needs one real operation before the control
     * handshake can be exercised. */
    connectivity_manager_operation_id_t scan_start = 0U;
    CHECK(connectivity_manager_request_scan(&scan_start) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));

    host_freertos_block_next_binary_give();
    CHECK(connectivity_manager_suspend(20U) == ESP_ERR_TIMEOUT);
    CHECK(host_freertos_wait_binary_give_blocked(TEST_TIMEOUT_MS));
    pthread_t releaser;
    CHECK(pthread_create(&releaser, NULL,
                         _release_binary_give, NULL) == 0);
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(pthread_join(releaser, NULL) == 0);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(host_wifi_port_is_clean_snapshot());
    host_freertos_reset_controls();
    return true;
}

static bool _wait_radio_terminal(wifi_service_operation_id_t operation,
                                 wifi_service_status_snapshot_t *output)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t snapshot;
        if (wifi_service_get_status(&snapshot) == ESP_OK &&
                snapshot.operation_id == operation && snapshot.operation_complete)
        {
            *output = snapshot;
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _wait_radio_connecting_with_new_operation(
    wifi_service_operation_id_t previous_operation,
    wifi_service_status_snapshot_t *output)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t snapshot;
        if (wifi_service_get_status(&snapshot) == ESP_OK &&
                snapshot.state == WIFI_SERVICE_STATE_CONNECTING &&
                snapshot.operation_id != 0U &&
                snapshot.operation_id != previous_operation)
        {
            if (output != NULL)
            {
                *output = snapshot;
            }
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _test_radio_transition_failures(void)
{
    const wifi_service_config_t config = { .task_priority = 4U };
    const wifi_service_credentials_t credentials =
    {
        .ssid = "Transition AP", .ssid_length = 13U,
        .password = "password1", .password_length = 9U,
        .security = WIFI_SERVICE_SECURITY_PERSONAL,
    };
    for (unsigned mode = 0U; mode < 6U; ++mode)
    {
        host_wifi_port_reset();
        CHECK(wifi_service_init(&config) == ESP_OK);
        wifi_service_session_id_t session = 0U;
        wifi_service_operation_id_t operation = 0U;
        CHECK(wifi_service_session_open(&session) == ESP_OK);
        if (mode == 0U || mode == 4U)
        {
            host_wifi_port_fail_next(HOST_WIFI_PORT_STOP, 1U, ESP_FAIL);
            if (mode == 4U)
            {
                host_wifi_port_leave_stopped_after_next_stop_failure();
            }
        }
        else if (mode == 1U)
        {
            host_wifi_port_fail_next(HOST_WIFI_PORT_CLEAR_CREDENTIALS, 1U, ESP_FAIL);
        }
        else
        {
            host_wifi_port_fail_next(HOST_WIFI_PORT_START, 1U, ESP_FAIL);
            if (mode == 3U)
            {
                host_wifi_port_leave_partial_after_next_start_failure();
            }
            else if (mode == 5U)
            {
                host_wifi_port_leave_started_after_next_start_failure();
            }
        }
        CHECK(wifi_service_request_connect(session, &credentials, &operation) == ESP_OK);
        wifi_service_status_snapshot_t terminal;
        CHECK(_wait_radio_terminal(operation, &terminal));
        CHECK(terminal.session_id == session);
        CHECK(terminal.operation_result == ESP_FAIL &&
              terminal.operation_failure == WIFI_SERVICE_FAILURE_DRIVER &&
              !terminal.operation_canceled && terminal.ipv4_address == 0U);
        CHECK(terminal.available == (mode >= 4U));
        CHECK(terminal.state == (mode >= 4U ? WIFI_SERVICE_STATE_IDLE :
                                 WIFI_SERVICE_STATE_OFFLINE));
        CHECK(wifi_service_test_credentials_are_zero());
        CHECK(wifi_service_deinit(WIFI_SERVICE_WAIT_FOREVER) == ESP_OK);
        CHECK(host_wifi_port_credentials_are_zero());
        printf("radio transition mode=%u operation=%llu failed=%d available=%u\n",
               mode, (unsigned long long)operation, terminal.operation_result,
               terminal.available);
    }
    return true;
}

static bool _test_radio_suspend_releases_without_terminal(void)
{
    host_wifi_port_reset();
    const wifi_service_config_t config = { .task_priority = 4U };
    const wifi_service_credentials_t credentials =
    {
        .ssid = "Suspend AP", .ssid_length = 10U,
        .password = "password1", .password_length = 9U,
        .security = WIFI_SERVICE_SECURITY_PERSONAL,
    };
    CHECK(wifi_service_init(&config) == ESP_OK);
    wifi_service_session_id_t session = 0U;
    wifi_service_operation_id_t operation = 0U;
    CHECK(wifi_service_session_open(&session) == ESP_OK);
    CHECK(wifi_service_request_connect(session, &credentials, &operation) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    host_wifi_port_fail_next(HOST_WIFI_PORT_STOP, 1U, ESP_FAIL);
    host_wifi_port_leave_stopped_after_next_stop_failure();
    CHECK(wifi_service_suspend(TEST_TIMEOUT_MS) == ESP_FAIL);
    wifi_service_status_snapshot_t suspended;
    CHECK(wifi_service_get_status(&suspended) == ESP_OK);
    CHECK(suspended.state == WIFI_SERVICE_STATE_SUSPENDED &&
          suspended.ipv4_address == 0U && !suspended.operation_complete);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(host_wifi_port_credentials_are_zero());
    CHECK(wifi_service_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_IDLE));
    CHECK(wifi_service_request_connect(session, &credentials, &operation) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    wifi_service_cancel_disposition_t disposition;
    CHECK(wifi_service_cancel(session, operation, &disposition) == ESP_OK);
    CHECK(disposition == WIFI_SERVICE_CANCEL_ACCEPTED);
    wifi_service_status_snapshot_t terminal;
    CHECK(_wait_radio_terminal(operation, &terminal));
    CHECK(terminal.operation_canceled && terminal.operation_result == ESP_ERR_INVALID_STATE &&
          terminal.operation_failure == WIFI_SERVICE_FAILURE_NONE);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(host_wifi_port_credentials_are_zero());
    CHECK(wifi_service_deinit(WIFI_SERVICE_WAIT_FOREVER) == ESP_OK);
    puts("radio suspend: physical SUSPENDED retains original error, release-only; cancel erases credentials");
    return true;
}

static bool _wait_ipv4(uint32_t address, wifi_service_state_t radio_state)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_status_snapshot_t radio;
        connectivity_manager_status_snapshot_t manager;
        if (wifi_service_get_status(&radio) == ESP_OK &&
                connectivity_manager_get_status(&manager) == ESP_OK &&
                radio.ipv4_address == address && manager.ipv4_address == address &&
                radio.state == radio_state)
        {
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _test_ipv4_renewal_preserves_operation(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t connect = 0U;
    CHECK(_request_personal_connect("Renew AP", "password1", &connect));
    CHECK(_complete_connection(UINT32_C(0x01020304)));
    CHECK(_wait_terminal(connect, ESP_OK, false));
    const unsigned writes = host_nv_storage_set_count();
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_GOT_IP,
                        WIFI_SERVICE_FAILURE_NONE, UINT32_C(0x05060708)) == ESP_OK);
    CHECK(_wait_ipv4(UINT32_C(0x05060708), WIFI_SERVICE_STATE_IP_READY));
    CHECK(_terminal_observer_count(connect, ESP_OK, false) == 1U);
    CHECK(host_nv_storage_set_count() == writes);
    _set_scan_record("Renew AP", WIFI_SERVICE_SECURITY_PERSONAL);
    connectivity_manager_operation_id_t scan = 0U;
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan_operation(scan, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_GOT_IP,
                        WIFI_SERVICE_FAILURE_NONE, UINT32_C(0x090A0B0C)) == ESP_OK);
    CHECK(_wait_ipv4(UINT32_C(0x090A0B0C), WIFI_SERVICE_STATE_SCANNING));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_terminal(scan, ESP_OK, true));
    CHECK(_wait_ipv4(UINT32_C(0x090A0B0C), WIFI_SERVICE_STATE_IP_READY));
    CHECK(_terminal_observer_count(connect, ESP_OK, false) == 1U);
    CHECK(host_nv_storage_set_count() == writes);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    puts("IPv4 renewal: connected and scanning update IP without new terminal/profile write");
    return true;
}

static bool _test_candidate_restart_failure_preserves_profile(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t first = 0U;
    CHECK(_request_personal_connect("Durable A", "password1", &first));
    CHECK(_complete_connection(UINT32_C(0x01020304)));
    CHECK(_wait_terminal(first, ESP_OK, false));
    uint8_t saved[TEST_PROFILE_BYTES];
    size_t saved_size = 0U;
    CHECK(host_nv_storage_copy(saved, sizeof(saved), &saved_size));
    const unsigned writes = host_nv_storage_set_count();
    host_wifi_port_fail_next(HOST_WIFI_PORT_STOP, 1U, ESP_FAIL);
    connectivity_manager_operation_id_t second = 0U;
    CHECK(_request_personal_connect("Candidate B", "password2", &second));
    CHECK(_wait_terminal(second, ESP_FAIL, false));
    CHECK(_terminal_observer_count(second, ESP_OK, false) == 0U);
    CHECK(_terminal_observer_count(second, ESP_FAIL, false) == 1U);
    CHECK(host_nv_storage_set_count() == writes);
    uint8_t retained[TEST_PROFILE_BYTES];
    size_t retained_size = 0U;
    CHECK(host_nv_storage_copy(retained, sizeof(retained), &retained_size));
    CHECK(retained_size == saved_size && memcmp(retained, saved, saved_size) == 0);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    puts("candidate restart failure: unique failure, durable A unchanged, no false B success");
    return true;
}

/* Exercise the public manager contract, retaining only hardware-boundary IDs. */
static bool _test_candidate_suspend_resume(bool waiting_ip,
        bool stop_error, bool resume_error)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    host_wifi_port_set_clear_requires_stopped(true);
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    const connectivity_manager_credentials_t credentials =
    {
        .ssid = "Parked candidate", .ssid_length = 16U,
        .password = "password1", .password_length = 9U,
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    connectivity_manager_operation_id_t operation = 0U;
    CHECK(connectivity_manager_request_connect(&credentials, &operation) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    if (waiting_ip)
    {
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_CONNECTED,
                            WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_WAITING_IP, NULL));
    }
    wifi_service_status_snapshot_t old_radio;
    CHECK(wifi_service_get_status(&old_radio) == ESP_OK);
    const uint64_t old_epoch = host_wifi_port_epoch();
    const unsigned connects = host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    if (stop_error)
    {
        host_wifi_port_fail_next(HOST_WIFI_PORT_STOP, 1U, ESP_FAIL);
        host_wifi_port_leave_stopped_after_next_stop_failure();
    }
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) ==
          (stop_error ? ESP_FAIL : ESP_OK));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(wifi_service_test_credentials_are_zero());
    CHECK(host_wifi_port_credentials_are_zero());
    CHECK(host_nv_storage_set_count() == 0U);
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 0U);
    if (resume_error)
    {
        host_wifi_port_fail_next(HOST_WIFI_PORT_START, 1U, ESP_FAIL);
        CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_FAIL);
        CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
        CHECK(host_nv_storage_set_count() == 0U);
    }
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_driver_ssid("Parked candidate"));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_CONNECT, connects + 1U,
                                    TEST_TIMEOUT_MS));
    wifi_service_status_snapshot_t new_radio;
    CHECK(_wait_radio_connecting_with_new_operation(old_radio.operation_id,
            &new_radio));
    CHECK(host_wifi_port_epoch() != old_epoch);
    CHECK(_wait_status_operation(operation, false));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    const wifi_service_port_event_t stale =
    {
        .type = WIFI_SERVICE_PORT_EVENT_GOT_IP, .epoch = old_epoch,
        .status = ESP_OK, .ipv4_address = UINT32_C(0x01020304),
    };
    CHECK(wifi_service_port_submit_event(&stale) == ESP_OK);
    /* A current association event is a FIFO barrier behind the stale IP. */
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_CONNECTED,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_WAITING_IP, NULL));
    CHECK(_wait_status_operation(operation, false));
    CHECK(host_nv_storage_set_count() == 0U);
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 0U);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_GOT_IP,
                        WIFI_SERVICE_FAILURE_NONE, UINT32_C(0x05060708)) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 1U);
    CHECK(host_nv_storage_set_count() == 1U);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects + 1U);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.saved_profile && strcmp(status.ssid, "Parked candidate") == 0);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.saved_profile && status.wifi_enabled);
    CHECK(host_nv_storage_set_count() == 1U);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects + 1U);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    printf("candidate recovery: %s/%s id=%llu radio=%llu->%llu stop_error=%u resume_error=%u unique success, one commit\n",
           "CONNECT", waiting_ip ? "WAITING_IP" : "CONNECTING",
           (unsigned long long)operation, (unsigned long long)old_radio.operation_id,
           (unsigned long long)new_radio.operation_id, stop_error, resume_error);
    return true;
}

static bool _test_suspended_candidate_preemption(bool cancel, bool forget)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t first = 0U;
    CHECK(_request_personal_connect("Parked A", "password1", &first));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, NULL));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    const unsigned connects = host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    connectivity_manager_operation_id_t replacement = 0U;
    if (cancel)
    {
        CHECK(connectivity_manager_cancel(first) == ESP_OK);
    }
    else if (forget)
    {
        CHECK(connectivity_manager_request_forget(&replacement) == ESP_OK);
    }
    else
    {
        CHECK(_request_personal_connect("Replacement B", "password2", &replacement));
    }
    CHECK(_wait_terminal(first, ESP_ERR_NOT_FINISHED, false));
    CHECK(_terminal_observer_count(first, ESP_ERR_NOT_FINISHED, false) == 1U);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
    CHECK(host_nv_storage_set_count() == 0U);
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    if (!cancel && !forget)
    {
        CHECK(_wait_driver_ssid("Replacement B"));
        CHECK(_complete_connection(UINT32_C(0x09080706)));
        CHECK(_wait_terminal(replacement, ESP_OK, false));
        CHECK(_terminal_observer_count(replacement, ESP_OK, false) == 1U);
        CHECK(host_nv_storage_set_count() == 1U);
    }
    else
    {
        if (forget)
        {
            CHECK(_wait_terminal(replacement, ESP_ERR_NOT_FOUND, false));
        }
        CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
        CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
        CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
        CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
        CHECK(_terminal_observer_count(first, ESP_OK, false) == 0U);
    }
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    printf("suspended candidate: id=%llu %s, unique local cancellation, no retired attempt revival\n",
           (unsigned long long)first, cancel ? "cancel" : forget ? "forget" : "replace");
    return true;
}

/* Save one profile without connecting so several entries can accumulate. */
static bool _save_profile(const char *ssid, const char *password,
                          connectivity_manager_operation_id_t *operation_id)
{
    const connectivity_manager_credentials_t credentials =
    {
        .ssid = ssid,
        .ssid_length = strlen(ssid),
        .password = password,
        .password_length = strlen(password),
        .security = CONNECTIVITY_MANAGER_SECURITY_PERSONAL,
    };
    return connectivity_manager_request_save_profile(
               &credentials, operation_id) == ESP_OK;
}

static bool _wait_profile_count(uint8_t expected,
                                connectivity_manager_profile_snapshot_t *out)
{
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_profile_snapshot_t snapshot;

        if (connectivity_manager_get_profiles(&snapshot) == ESP_OK &&
                snapshot.count == expected)
        {
            if (out != NULL)
            {
                *out = snapshot;
            }
            return true;
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _test_scan_retry_standby(bool exhaust)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.recovery_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t save;
    connectivity_manager_operation_id_t enable;
    CHECK(_save_profile("Home", "password1", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    host_wifi_port_fail_next(HOST_WIFI_PORT_SCAN_START, 1U, ESP_FAIL);
    CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
    CHECK(_wait_scan(false, ESP_FAIL, NULL));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    host_freertos_advance_ticks(400000U);
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_status_operation(enable, false));
    if (exhaust)
    {
        host_wifi_port_fail_next(HOST_WIFI_PORT_SCAN_START, 1U, ESP_FAIL);
    }
    host_freertos_advance_ticks(1100U);
    if (exhaust)
    {
        CHECK(_wait_terminal(enable, ESP_FAIL, false));
        CHECK(_wait_wifi_enabled(false));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == 2U);
        CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
        CHECK(_terminal_observer_count(enable, ESP_FAIL, false) == 1U);
        return true;
    }
    CHECK(_wait_scan_operation(enable, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(enable, ESP_OK, false));
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_terminal_observer_count(enable, ESP_OK, false) == 1U);
    CHECK(_terminal_observer_count(enable, ESP_ERR_NOT_FINISHED, false) == 0U);
    return true;
}

static bool _test_retry_wait_resume(bool expire)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t save;
    connectivity_manager_operation_id_t enable;
    connectivity_manager_operation_id_t scan;
    CHECK(_save_profile("Home", "password1", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
    CHECK(_wait_scan_operation(enable, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, NULL));
    if (!expire)
    {
        CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
        host_freertos_advance_ticks(400000U);
        CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    }
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_wait_scan_operation(scan, true));
    if (expire)
    {
        host_freertos_advance_ticks(361000U);
        CHECK(_wait_terminal(enable, ESP_ERR_TIMEOUT, false));
        CHECK(_wait_wifi_enabled(false));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 1U);
    }
    else
    {
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(_wait_terminal(scan, ESP_OK, true));
        host_freertos_advance_ticks(1100U);
        CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
        CHECK(_complete_connection(UINT32_C(0x0100000a)));
        CHECK(_wait_terminal(enable, ESP_OK, false));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 2U);
    }
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == 2U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_foreground_scan_keeps_candidates(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t save;
    connectivity_manager_operation_id_t enable;
    connectivity_manager_operation_id_t scan;
    CHECK(_save_profile("Work", "password1", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    CHECK(_save_profile("Home", "password2", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    const wifi_service_port_scan_record_t records[] =
    {
        {.ssid = "Home", .ssid_length = 4U, .security = WIFI_SERVICE_SECURITY_PERSONAL},
        {.ssid = "Work", .ssid_length = 4U, .security = WIFI_SERVICE_SECURITY_PERSONAL},
    };
    host_wifi_port_set_scan_records(records, 2U, false);
    CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
    CHECK(_wait_scan_operation(enable, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_driver_ssid("Home"));
    CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AUTHENTICATION, 0U) == ESP_OK);
    CHECK(_wait_scan_operation(scan, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_terminal(scan, ESP_OK, true));
    CHECK(_wait_driver_ssid("Work"));
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, &status));
    CHECK(status.operation_id == enable && status.attempt_ordinal == 2U && status.attempt_total == 2U);
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(enable, ESP_OK, false));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 2U);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == 2U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _check_idle_shutdown(void)
{
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.wifi_enabled && !status.manual_hold && !status.recovery_waiting);
    CHECK(!status.radio_idle_timeout && status.ipv4_address == 0U);
    CHECK(status.connected_ssid[0] == '\0' && status.attempt_ssid[0] == '\0');
    CHECK(status.attempt_total == 0U && status.retry_count == 0U && status.retry_delay_ms == 0U);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STARTED);
    const unsigned connects = host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    const unsigned scans = host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START);
    host_freertos_advance_ticks(301000U);
    CHECK(_wait_wifi_enabled(false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.manual_hold && status.radio_idle_timeout);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == scans);
    return true;
}

static bool _test_save_during_scan_retry(void)
{
    const esp_err_t results[] = {ESP_OK, ESP_FAIL, ESP_ERR_NO_MEM};
    const char *names[] = {"Home", "Office", "Cafe", "Library", "Park"};
    for (size_t index = 0; index < sizeof(results) / sizeof(results[0]); ++index)
    {
        host_nv_storage_reset();
        host_wifi_port_reset();
        _terminal_observer_reset();
        connectivity_manager_config_t config = s_manager_config;
        config.no_profile_radio_window_ms = 300000U;
        config.recovery_window_ms = 300000U;
        CHECK(connectivity_manager_init(&config) == ESP_OK);
        connectivity_manager_operation_id_t save;
        const unsigned count = results[index] == ESP_ERR_NO_MEM ? CONNECTIVITY_MANAGER_MAX_PROFILES : 1U;
        for (unsigned slot = 0; slot < count; ++slot)
        {
            CHECK(_save_profile(names[slot], "password1", &save));
            CHECK(_wait_terminal(save, ESP_OK, false));
        }
        host_wifi_port_fail_next(HOST_WIFI_PORT_SCAN_START, 1U, ESP_FAIL);
        connectivity_manager_operation_id_t enable;
        CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
        CHECK(_wait_scan(false, ESP_FAIL, NULL));
        if (results[index] == ESP_FAIL)
        {
            host_nv_storage_fail_next_set(ESP_FAIL);
        }
        CHECK(_save_profile("New", "password2", &save));
        CHECK(_wait_terminal(enable, ESP_ERR_NOT_FINISHED, false));
        CHECK(_wait_terminal(save, results[index], false));
        CHECK(_check_idle_shutdown());
        CHECK(_terminal_observer_count(enable, ESP_ERR_NOT_FINISHED, false) == 1U);
        CHECK(_terminal_observer_count(save, results[index], false) == 1U);
        CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    }
    return true;
}

static bool _test_edit_during_recovery(bool connecting)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.recovery_window_ms = 300000U;
    config.no_profile_radio_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_scan_operation(0U, true));
    host_freertos_advance_ticks(1000U);
    if (connecting)
    {
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    }
    CHECK(_save_profile("Office", "password2", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_SCAN_START, 2U, TEST_TIMEOUT_MS));
    CHECK(_wait_scan_operation(0U, true));
    host_freertos_advance_ticks(299500U);
    CHECK(_wait_wifi_enabled(false));
    CHECK(_wait_scan(false, ESP_ERR_TIMEOUT, NULL));
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_save_queued_during_standby(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    config.recovery_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_request_personal_connect("Home", "password1", &operation));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    _set_scan_record("Office", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(_save_profile("Office", "password2", &operation));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_scan_operation(0U, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_driver_ssid("Office"));
    CHECK(_complete_connection(UINT32_C(0x0200000a)));
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_saved_connect_policy(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    const unsigned writes = host_nv_storage_set_count();
    CHECK(_request_personal_connect("Other", "password2", &operation));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AUTHENTICATION, 0U) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(host_nv_storage_set_count() == writes);
    CHECK(connectivity_manager_request_connect_network("Home", 4U, &operation) == ESP_OK);
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(host_nv_storage_set_count() == writes + 1U);
    connectivity_manager_profile_snapshot_t profiles;
    CHECK(connectivity_manager_get_profiles(&profiles) == ESP_OK);
    const uint64_t generation = profiles.generation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(host_nv_storage_set_count() == writes + 1U);
    CHECK(connectivity_manager_get_profiles(&profiles) == ESP_OK && profiles.generation == generation);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.wifi_enabled && !status.manual_hold && strcmp(status.ssid, "Home") == 0);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_selection_write_failure(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_request_personal_connect("Work", "password2", &operation));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    connectivity_manager_profile_snapshot_t before;
    CHECK(connectivity_manager_get_profiles(&before) == ESP_OK);
    host_nv_storage_fail_next_set(ESP_FAIL);
    CHECK(connectivity_manager_request_connect_network("Home", 4U, &operation) == ESP_OK);
    CHECK(_complete_connection(UINT32_C(0x0200000a)));
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY && status.profile_persisted);
    CHECK(status.failure == CONNECTIVITY_MANAGER_FAILURE_STORAGE && status.wifi_enabled);
    CHECK(strcmp(status.connected_ssid, "Home") == 0 && strcmp(status.ssid, "Work") == 0);
    connectivity_manager_profile_snapshot_t after;
    CHECK(connectivity_manager_get_profiles(&after) == ESP_OK);
    CHECK(after.generation == before.generation && after.active_index == before.active_index);
    CHECK(memcmp(before.order, after.order, sizeof(before.order)) == 0);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_cancel_cycle_idle_window(void)
{
    enum
    {
        SCAN_ACTIVE,
        SCAN_RETRY,
        ASSOCIATING,
        ASSOCIATION_RETRY,
        FOREGROUND_SCAN,
        SUSPENDED_RETRY,
        CASE_COUNT
    };
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    config.recovery_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t save;
    CHECK(_save_profile("Home", "password1", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    for (unsigned pass = 0U; pass < CASE_COUNT; ++pass)
    {
        connectivity_manager_operation_id_t enable;
        connectivity_manager_operation_id_t scan = 0U;
        if (pass == SCAN_RETRY)
        {
            host_wifi_port_fail_next(HOST_WIFI_PORT_SCAN_START, 1U, ESP_FAIL);
        }
        CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
        if (pass == SCAN_RETRY)
        {
            CHECK(_wait_scan(false, ESP_FAIL, NULL));
        }
        else
        {
            CHECK(_wait_scan_operation(enable, true));
        }
        if (pass >= ASSOCIATING)
        {
            CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
            CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
        }
        if (pass >= ASSOCIATION_RETRY)
        {
            CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                                WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
            CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, NULL));
            if (pass == FOREGROUND_SCAN)
            {
                CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
                CHECK(_wait_scan_operation(scan, true));
            }
            else if (pass == SUSPENDED_RETRY)
            {
                CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
            }
        }
        CHECK(connectivity_manager_cancel(enable) == ESP_OK);
        CHECK(_wait_terminal(enable, ESP_ERR_NOT_FINISHED, false));
        if (scan != 0U)
        {
            CHECK(_wait_scan_operation(scan, true));
            CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
            CHECK(_wait_terminal(scan, ESP_OK, true));
            CHECK(_terminal_observer_count(scan, ESP_OK, true) == 1U);
        }
        if (pass == SUSPENDED_RETRY)
        {
            host_freertos_advance_ticks(401000U);
            CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
        }
        CHECK(_check_idle_shutdown());
        CHECK(_terminal_observer_count(enable, ESP_ERR_NOT_FINISHED, false) == 1U);
    }
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_active_removal_rollback(bool last)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    config.recovery_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    if (!last)
    {
        CHECK(_save_profile("Work", "password1", &operation));
        CHECK(_wait_terminal(operation, ESP_OK, false));
    }
    CHECK(_request_personal_connect("Home", "password2", &operation));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    connectivity_manager_profile_snapshot_t before;
    CHECK(connectivity_manager_get_profiles(&before) == ESP_OK);
    if (last)
    {
        host_nv_storage_fail_next_erase(ESP_FAIL);
    }
    else
    {
        host_nv_storage_fail_next_set(ESP_FAIL);
    }
    CHECK(connectivity_manager_request_forget_network_if_current("Home", 4U,
            before.generation, &operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.failure == CONNECTIVITY_MANAGER_FAILURE_STORAGE);
    CHECK(strcmp(status.ssid, "Home") == 0 && status.profile_count == before.count);
    connectivity_manager_profile_snapshot_t after;
    CHECK(connectivity_manager_get_profiles(&after) == ESP_OK);
    CHECK(after.generation == before.generation);
    CHECK(after.active_index == before.active_index && after.count == before.count);
    CHECK(memcmp(after.order, before.order, sizeof(after.order)) == 0);
    CHECK(_check_idle_shutdown());
    CHECK(_terminal_observer_count(operation, ESP_FAIL, false) == 1U);
    if (!last)
    {
        CHECK(connectivity_manager_request_forget_network_if_current("Home", 4U,
                before.generation, &operation) == ESP_OK);
        CHECK(_wait_terminal(operation, ESP_OK, false));
        CHECK(_wait_profile_count(1U, &after));
        CHECK(after.generation != before.generation);
        CHECK(strcmp(after.profiles[0].ssid, "Work") == 0);
    }
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.wifi_enabled && status.profile_count == 1U);
    CHECK(strcmp(status.ssid, last ? "Home" : "Work") == 0);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_link_credential_changes(bool temporary)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    if (temporary)
    {
        host_nv_storage_fail_next_set(ESP_FAIL);
    }
    CHECK(_request_personal_connect("Home", "password2", &operation));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, temporary ? ESP_FAIL : ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.profile_persisted == !temporary);
    const unsigned connects = host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    host_nv_storage_fail_next_set(ESP_FAIL);
    CHECK(_save_profile("Home", temporary ? "password2" : "password3", &operation));
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.profile_persisted == !temporary);
    const char *updates[] = {"password3", "password2"};
    for (size_t index = 0U; index < 2U; ++index)
    {
        CHECK(_save_profile("Home", updates[index], &operation));
        CHECK(_wait_terminal(operation, ESP_OK, false));
        CHECK(connectivity_manager_get_status(&status) == ESP_OK);
        CHECK(status.profile_persisted == (index == 1U));
        CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY);
        CHECK(strcmp(status.connected_ssid, "Home") == 0 && status.ipv4_address == UINT32_C(0x0100000a));
    }
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_unsaved_link_profile_changes(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    host_nv_storage_fail_next_set(ESP_FAIL);
    CHECK(_request_personal_connect("Guest", "password2", &operation));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(_save_profile("Work", "password3", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.profile_persisted && strcmp(status.ssid, "Work") == 0);
    const unsigned stops = host_wifi_port_call_count(HOST_WIFI_PORT_STOP);
    const char *names[] = {"Work", "Home"};
    for (size_t index = 0U; index < 2U; ++index)
    {
        CHECK(connectivity_manager_request_forget_network(names[index], 4U, &operation) == ESP_OK);
        CHECK(_wait_terminal(operation, ESP_OK, false));
        CHECK(connectivity_manager_get_status(&status) == ESP_OK);
        CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY && status.wifi_enabled);
        CHECK(status.ipv4_address == UINT32_C(0x0100000a) && !status.manual_hold);
        CHECK(!status.profile_persisted && strcmp(status.connected_ssid, "Guest") == 0);
    }
    CHECK(!status.saved_profile && status.ssid[0] == '\0');
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_STOP) == stops);
    CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_ERR_NOT_FOUND, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY && strcmp(status.connected_ssid, "Guest") == 0);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_STOP) == stops);
    /* Without a saved profile the running station is the only copy of Guest. */
    connectivity_manager_set_idle(true);
    CHECK(!host_wifi_port_wait_calls(HOST_WIFI_PORT_STOP, stops + 1U, 100U));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY && !status.profile_persisted);
    CHECK(status.ipv4_address == UINT32_C(0x0100000a) && strcmp(status.connected_ssid, "Guest") == 0);
    connectivity_manager_set_idle(false);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_LINK_LOST, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.wifi_enabled && status.connected_ssid[0] == '\0');
    host_freertos_advance_ticks(301000U);
    CHECK(_wait_wifi_enabled(false));
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_paused_cycle_terminal(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    for (unsigned pass = 0U; pass < 3U; ++pass)
    {
        connectivity_manager_operation_id_t enable;
        connectivity_manager_operation_id_t scan;
        CHECK(connectivity_manager_request_wifi_enable(&enable) == ESP_OK);
        CHECK(_wait_scan_operation(enable, true));
        if (pass != 0U)
        {
            CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                                WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
            CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
        }
        CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
        if (pass != 0U)
        {
            CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                                WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
        }
        CHECK(_wait_scan_operation(scan, true));
        if (pass == 1U)
        {
            CHECK(connectivity_manager_request_connect_network("Home", 4U, &operation) == ESP_OK);
            CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
            CHECK(_complete_connection(UINT32_C(0x0100000a)));
            CHECK(_wait_terminal(operation, ESP_OK, false));
        }
        else
        {
            if (pass == 2U)
            {
                CHECK(connectivity_manager_cancel(enable) == ESP_OK);
                CHECK(_wait_terminal(enable, ESP_ERR_NOT_FINISHED, false));
            }
            CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
            CHECK(_wait_terminal(operation, ESP_OK, false));
        }
        CHECK(_wait_terminal(scan, ESP_ERR_NOT_FINISHED, true));
        CHECK(_wait_terminal(enable, ESP_ERR_NOT_FINISHED, false));
        CHECK(_terminal_observer_count(enable, ESP_ERR_NOT_FINISHED, false) == 1U);
        CHECK(_terminal_observer_count(enable, ESP_OK, false) == 0U);
        if (pass == 1U)
        {
            CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
            CHECK(_wait_terminal(operation, ESP_OK, false));
        }
    }
    CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_ERR_NOT_FINISHED, false));
    CHECK(_terminal_observer_count(operation, ESP_ERR_NOT_FINISHED, false) == 1U);
    return true;
}

static bool _test_guarded_removal(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_operation_id_t save;
    connectivity_manager_operation_id_t remove;
    connectivity_manager_profile_snapshot_t profiles;
    CHECK(_save_profile("Home", "password1", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    CHECK(_wait_profile_count(1U, &profiles));
    CHECK(_save_profile("Home", "password2", &save));
    CHECK(connectivity_manager_request_forget_network_if_current("Home", 4U,
            profiles.generation, &remove) == ESP_OK);
    CHECK(_wait_terminal(save, ESP_OK, false));
    CHECK(_wait_terminal(remove, ESP_ERR_INVALID_STATE, false));
    CHECK(_wait_profile_count(1U, &profiles));
    CHECK(_save_profile("Work", "password3", &save));
    CHECK(connectivity_manager_request_forget_if_current(profiles.generation, &remove) == ESP_OK);
    CHECK(_wait_terminal(save, ESP_OK, false));
    CHECK(_wait_terminal(remove, ESP_ERR_INVALID_STATE, false));
    CHECK(_wait_profile_count(2U, &profiles));
    CHECK(connectivity_manager_request_forget_network_if_current("Home", 4U,
            profiles.generation, &remove) == ESP_OK);
    CHECK(_wait_terminal(remove, ESP_OK, false));
    CHECK(_wait_profile_count(1U, &profiles));
    CHECK(strcmp(profiles.profiles[0].ssid, "Work") == 0);
    CHECK(connectivity_manager_request_forget_if_current(profiles.generation, &remove) == ESP_OK);
    CHECK(_wait_terminal(remove, ESP_OK, false));
    CHECK(_wait_profile_count(0U, &profiles));
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static _Atomic(TaskHandle_t) s_sharing_worker;
static atomic_bool s_shared;
static atomic_bool s_idle;

static bool _test_sharing(void)
{
    atomic_store(&s_sharing_worker, xTaskGetCurrentTaskHandle());
    return atomic_load(&s_shared);
}

static bool _test_idle(void)
{
    return atomic_load(&s_idle);
}

static bool _wait_parked(void)
{
    for (unsigned attempt = 0; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        connectivity_manager_status_snapshot_t status;
        if (connectivity_manager_get_status(&status) == ESP_OK && status.recovery_waiting &&
                status.retry_delay_ms > 590000U && status.wifi_enabled && !status.manual_hold)
        {
            /* The snapshot precedes ulTaskNotifyTake. Advancing the host
             * clock before the worker arms its wait can skip the wake. */
            const TickType_t wait = host_freertos_notification_wait(atomic_load(&s_sharing_worker));
            if (wait != portMAX_DELAY && wait > pdMS_TO_TICKS(590000U))
            {
                return true;
            }
        }
        _sleep_one_ms();
    }
    return false;
}

static bool _test_shared_wifi_recovery(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.recovery_window_ms = 300000U;
    config.sharing_available = _test_sharing;
    config.recovery_idle = _test_idle;
    atomic_store(&s_shared, true);
    atomic_store(&s_idle, false);
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation = 0U;
    CHECK(_save_profile("Saved", "synthetic", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    _set_scan_record("Other", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, NULL));
    host_freertos_advance_ticks(301000U);
    CHECK(_wait_parked());
    const unsigned scans = host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START);
    host_freertos_advance_ticks(601000U);
    CHECK(_wait_parked());
    atomic_store(&s_shared, false);
    atomic_store(&s_idle, true);
    host_freertos_advance_ticks(601000U);
    CHECK(_wait_parked());
    atomic_store(&s_shared, true);
    CHECK(connectivity_manager_suspend(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    host_freertos_advance_ticks(601000U);
    CHECK(connectivity_manager_resume(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_wait_parked());
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == scans);
    host_freertos_advance_ticks(601000U);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_parked());
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    host_freertos_advance_ticks(601000U);
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.wifi_enabled && status.manual_hold && !status.recovery_waiting);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == scans + 1U);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.wifi_enabled && status.saved_profile);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_recovery_window(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.recovery_window_ms = 300000U;
    config.recovery_initial_delay_ms = 10000U;
    config.recovery_max_delay_ms = 60000U;
    config.no_profile_radio_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    connectivity_manager_operation_id_t operation = 0U;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Office", "password2", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    _set_scan_record("Other", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, &status));
    CHECK(status.wifi_enabled && status.recovery_waiting && status.retry_delay_ms <= 10000U);
    CHECK(connectivity_manager_suspend(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    host_freertos_advance_ticks(310000U);
    CHECK(connectivity_manager_resume(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, &status));
    _set_scan_record("Home", WIFI_SERVICE_SECURITY_PERSONAL);
    host_freertos_advance_ticks(11000U);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_driver_ssid("Home"));
    CHECK(_complete_connection(UINT32_C(0x0100000a)));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(strcmp(status.connected_ssid, "Home") == 0 && !status.recovery_waiting);
    CHECK(_terminal_observer_count(operation, ESP_OK, false) == 1U);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_LINK_LOST, 0U) == ESP_OK);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AUTHENTICATION, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, &status));
    const unsigned attempts = host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    host_freertos_advance_ticks(11000U);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, &status));
    CHECK(status.retry_delay_ms > 10000U && !status.recovery_closing);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == attempts);
    host_freertos_advance_ticks(274000U);
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_RETRY_WAIT, &status));
    CHECK(status.recovery_closing && status.retry_delay_ms <= 15000U);
    const unsigned scans = host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START);
    host_freertos_advance_ticks(16000U);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.recovery_closing && host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == scans);
    CHECK(!status.wifi_enabled && status.radio_idle_timeout);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.wifi_enabled && strcmp(status.ssid, "Home") == 0);
    CHECK(connectivity_manager_request_connect_network("Office", 6U, &operation) == ESP_OK);
    CHECK(_wait_driver_ssid("Office"));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_CONNECTING, &status));
    CHECK(strcmp(status.ssid, "Home") == 0 && strcmp(status.attempt_ssid, "Office") == 0);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(status.wifi_enabled && !status.recovery_waiting);
    CHECK(strcmp(status.ssid, "Home") == 0 && status.attempt_ssid[0] == '\0');
    host_freertos_advance_ticks(301000U);
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_NONE, &status));
    CHECK(!status.wifi_enabled && status.radio_idle_timeout);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == attempts + 1U);
    const wifi_service_port_scan_record_t records[] =
    {
        {
            .ssid = "Home", .ssid_length = 4U, .rssi = -40, .channel = 1U,
            .security = WIFI_SERVICE_SECURITY_PERSONAL
        },
        {
            .ssid = "Office", .ssid_length = 6U, .rssi = -50, .channel = 6U,
            .security = WIFI_SERVICE_SECURITY_PERSONAL
        },
    };
    host_wifi_port_set_scan_records(records, 2U, false);
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_driver_ssid("Home"));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                        WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
    CHECK(_wait_driver_ssid("Office"));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == attempts + 3U);
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    host_freertos_advance_ticks(310000U);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, &status));
    CHECK(!status.wifi_enabled && !status.recovery_waiting && !status.radio_idle_timeout);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == attempts + 3U);
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    return true;
}

static bool _test_profile_list(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_profile_snapshot_t profiles;
    CHECK(_wait_profile_count(0U, &profiles));
    CHECK(profiles.active_index == UINT8_MAX);

    connectivity_manager_operation_id_t operation = 0U;
    CHECK(_save_profile("Alpha", "alphapass", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_profile_count(1U, &profiles));
    CHECK(strcmp(profiles.profiles[0].ssid, "Alpha") == 0);
    CHECK(profiles.profiles[0].active == 1U);
    CHECK(profiles.active_index == 0U);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.saved_profile);
    CHECK(status.profile_count == 1U);
    CHECK(strcmp(status.ssid, "Alpha") == 0);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 0U);

    /* The same SSID replaces the entry instead of appending a duplicate. */
    CHECK(_save_profile("Alpha", "newalphapass", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_profile_count(1U, &profiles));
    CHECK(strcmp(profiles.profiles[0].ssid, "Alpha") == 0);

    CHECK(_save_profile("Bravo", "bravopass1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_profile_count(2U, &profiles));
    /* Saving a network selects it, like the contract's SET_CREDENTIALS. */
    CHECK(profiles.profiles[0].active == 0U);
    CHECK(profiles.profiles[1].active == 1U);
    CHECK(profiles.active_index == 1U);
    CHECK(profiles.order[0] == 1U);
    CHECK(profiles.order[1] == 0U);

    const uint64_t saved_generation = profiles.generation;
    host_nv_storage_fail_next_set(ESP_FAIL);
    CHECK(_save_profile("Alpha", "rejectedpass", &operation));
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(connectivity_manager_get_profiles(&profiles) == ESP_OK);
    CHECK(profiles.generation == saved_generation && profiles.active_index == 1U);
    CHECK(_save_profile("Charlie", "charliepw1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_profile_count(3U, &profiles));
    CHECK(profiles.order[0] == 2U && profiles.order[1] == 1U && profiles.order[2] == 0U);
    CHECK(_save_profile("Delta", "deltapass1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Echo", "echopass12", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_wait_profile_count(
              (uint8_t)CONNECTIVITY_MANAGER_MAX_PROFILES, &profiles));

    /* Every slot is full: a further distinct network is refused instead of
     * silently evicting one. */
    CHECK(_save_profile("Foxtrot", "foxtrotpw1", &operation));
    CHECK(_wait_terminal(operation, ESP_ERR_NO_MEM, false));
    CHECK(_wait_profile_count(
              (uint8_t)CONNECTIVITY_MANAGER_MAX_PROFILES, &profiles));

    /* Targeted connect selects the named network, not the active one. */
    connectivity_manager_operation_id_t connect = 0U;
    _set_scan_record("Echo", WIFI_SERVICE_SECURITY_PERSONAL);
    CHECK(connectivity_manager_request_connect_network("Bravo",
            strlen("Bravo"), &connect) == ESP_OK);
    CHECK(_wait_driver_ssid("Bravo"));
    CHECK(_complete_connection(UINT32_C(0x0a0b0c0d)));
    CHECK(_wait_terminal(connect, ESP_OK, false));
    CHECK(_wait_profile_count(
              (uint8_t)CONNECTIVITY_MANAGER_MAX_PROFILES, &profiles));
    CHECK(profiles.profiles[0].active == 0U);
    CHECK(profiles.profiles[1].active == 1U);
    CHECK(profiles.active_index == 1U);
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(strcmp(status.ssid, "Bravo") == 0);
    const unsigned writes = host_nv_storage_set_count();

    /* An unknown SSID completes with NOT_FOUND and leaves the list intact. */
    connectivity_manager_operation_id_t missing = 0U;
    CHECK(connectivity_manager_request_connect_network("Missing",
            strlen("Missing"), &missing) == ESP_OK);
    CHECK(_wait_terminal(missing, ESP_ERR_NOT_FOUND, false));
    CHECK(host_nv_storage_set_count() == writes);
    CHECK(_wait_profile_count(
              (uint8_t)CONNECTIVITY_MANAGER_MAX_PROFILES, &profiles));

    /* Removing an inactive entry must not disturb the link or its profile. */
    const unsigned connects =
        host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    connectivity_manager_operation_id_t forget = 0U;
    CHECK(connectivity_manager_request_forget_network("Delta",
            strlen("Delta"), &forget) == ESP_OK);
    CHECK(_wait_terminal(forget, ESP_OK, false));
    CHECK(_wait_profile_count(
              (uint8_t)(CONNECTIVITY_MANAGER_MAX_PROFILES - 1U), &profiles));
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == connects);
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY);
    CHECK(status.wifi_enabled && !status.manual_hold);
    CHECK(status.ipv4_address == UINT32_C(0x0a0b0c0d));
    CHECK(strcmp(status.ssid, "Bravo") == 0);
    CHECK(profiles.active_index == 1U);
    CHECK(profiles.profiles[1].active == 1U);

    _set_scan_record("Bravo", WIFI_SERVICE_SECURITY_PERSONAL);
    for (unsigned pass = 0U; pass < 2U; ++pass)
    {
        connectivity_manager_operation_id_t scan = 0U;
        if (pass == 0U)
        {
            CHECK(connectivity_manager_request_scan(&scan) == ESP_OK);
            CHECK(_wait_scan_operation(scan, true));
        }
        const unsigned scans = host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START);
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                            WIFI_SERVICE_FAILURE_LINK_LOST, 0U) == ESP_OK);
        if (scan != 0U)
        {
            CHECK(_wait_terminal(scan, ESP_ERR_NOT_FINISHED, true));
        }
        CHECK(_wait_scan_operation(0U, true));
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                            WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_CONNECT, connects + pass + 1U,
                                        TEST_TIMEOUT_MS));
        CHECK(_wait_driver_ssid("Bravo"));
        CHECK(_complete_connection(UINT32_C(0x0a0b0c0e) + pass));
        CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_SCAN_START) == scans + 1U);
        CHECK(_terminal_observer_count(connect, ESP_OK, false) == 1U);
    }

    /* Removing the active entry disconnects and keeps the remaining entries;
     * the manager does not pick another network on its own. */
    const unsigned before_removal =
        host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT);
    CHECK(connectivity_manager_request_forget_network("Bravo",
            strlen("Bravo"), &forget) == ESP_OK);
    CHECK(_wait_terminal(forget, ESP_OK, false));
    const uint8_t remaining = (uint8_t)(CONNECTIVITY_MANAGER_MAX_PROFILES - 2U);

    CHECK(_wait_profile_count(remaining, &profiles));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IDLE);
    CHECK(status.saved_profile);
    CHECK(status.profile_count == remaining);
    for (size_t index = 0U; index < profiles.count; ++index)
    {
        CHECK(strcmp(profiles.profiles[index].ssid, "Bravo") != 0);
        CHECK(strcmp(profiles.profiles[index].ssid, "Delta") != 0);
    }
    /* No reconnect is started behind the removal. */
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == before_removal);
    CHECK(wifi_service_test_credentials_are_zero());

    /* The list survives a full manager restart unchanged. */
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_profile_count(remaining, &profiles));
    CHECK(strcmp(profiles.profiles[0].ssid, "Alpha") == 0);
    CHECK(strcmp(profiles.profiles[1].ssid, "Charlie") == 0);
    CHECK(strcmp(profiles.profiles[2].ssid, "Echo") == 0);

    /* FORGET clears every entry, which is what the contract's profile_ssid
       absence depends on. */
    connectivity_manager_operation_id_t forget_all = 0U;
    CHECK(connectivity_manager_request_forget(&forget_all) == ESP_OK);
    CHECK(forget_all > forget);
    CHECK(_wait_terminal(forget_all, ESP_OK, false));
    CHECK(_wait_profile_count(0U, &profiles));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.saved_profile);
    CHECK(status.profile_count == 0U);
    CHECK(status.ssid[0] == '\0');
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    puts("profile list: upsert, capacity, targeted removal, restart, forget-all");
    return true;
}

/* A refused removal write must not leave the RAM list advertising a deletion
 * that never reached flash. */
static bool _test_forget_store_failure_rolls_back(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t operation = 0U;
    CHECK(_save_profile("Roll A", "rolla123", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Roll B", "rollb123", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    connectivity_manager_profile_snapshot_t profiles;
    CHECK(_wait_profile_count(2U, &profiles));

    uint8_t before[TEST_PROFILE_BYTES];
    size_t before_size = 0U;
    CHECK(host_nv_storage_copy(before, sizeof(before), &before_size));

    host_nv_storage_fail_next_set(ESP_FAIL);
    connectivity_manager_operation_id_t forget = 0U;
    CHECK(connectivity_manager_request_forget_network("Roll A",
            strlen("Roll A"), &forget) == ESP_OK);
    CHECK(_wait_terminal(forget, ESP_FAIL, false));

    /* RAM and flash agree: both still hold the entry the removal tried to drop. */
    CHECK(_wait_profile_count(2U, &profiles));
    uint8_t after[TEST_PROFILE_BYTES];
    size_t after_size = 0U;
    CHECK(host_nv_storage_copy(after, sizeof(after), &after_size));
    CHECK(after_size == before_size);
    CHECK(memcmp(before, after, before_size) == 0);
    CHECK(strcmp(profiles.profiles[0].ssid, "Roll A") == 0);
    CHECK(strcmp(profiles.profiles[1].ssid, "Roll B") == 0);

    /* A reboot observes the same list, so the rolled-back removal is invisible.
     * The record keeps automatic connection enabled, so the boot may start an
     * attempt; only the list contents matter here. */
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    host_wifi_port_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_profile_count(2U, &profiles));
    CHECK(strcmp(profiles.profiles[0].ssid, "Roll A") == 0);
    CHECK(strcmp(profiles.profiles[1].ssid, "Roll B") == 0);
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    puts("profile forget: refused write rolls the removal back");
    return true;
}

static bool _test_status_payload(void)
{
    const connectivity_manager_status_snapshot_t valid =
    {
        .generation = 1U, .state = CONNECTIVITY_MANAGER_STATE_IP_READY, .connected_ssid = "Home"
    };
    connectivity_manager_status_snapshot_t decoded = valid;
    CHECK(connectivity_manager_decode_status(&decoded, sizeof(decoded), &decoded));
    CHECK(decoded.generation == valid.generation && strcmp(decoded.connected_ssid, "Home") == 0);
    CHECK(!connectivity_manager_decode_status(NULL, sizeof(valid), &decoded));
    CHECK(!connectivity_manager_decode_status(&valid, sizeof(valid) - 1U, &decoded));
    CHECK(!connectivity_manager_decode_status(&valid, sizeof(valid), NULL));

    uint8_t bytes[sizeof(valid)];
    memcpy(bytes, &valid, sizeof(bytes));
    bytes[offsetof(connectivity_manager_status_snapshot_t, available)] = 2U;
    CHECK(!connectivity_manager_decode_status(bytes, sizeof(bytes), &decoded));

    connectivity_manager_status_snapshot_t malformed = valid;
    malformed.generation = 0U;
    CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));
    malformed = valid;
    malformed.state = (connectivity_manager_state_t)(CONNECTIVITY_MANAGER_STATE_SUSPENDED + 1);
    CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));
    malformed = valid;
    malformed.failure = (connectivity_manager_failure_t)(CONNECTIVITY_MANAGER_FAILURE_INTERNAL + 1);
    CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));
    malformed = valid;
    malformed.connected_security = (connectivity_manager_security_t)(CONNECTIVITY_MANAGER_SECURITY_UNSUPPORTED + 1);
    CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));
    malformed = valid;
    malformed.operation_complete = true;
    CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));

    char *ssids[] = {malformed.ssid, malformed.requested_ssid, malformed.attempt_ssid, malformed.connected_ssid};
    for (size_t i = 0U; i < sizeof(ssids) / sizeof(ssids[0]); ++i)
    {
        malformed = valid;
        memset(ssids[i], 'A', sizeof(malformed.ssid));
        CHECK(!connectivity_manager_decode_status(&malformed, sizeof(malformed), &decoded));
    }
    return true;
}

/* The reported cursor follows the sweep while the reported SSID keeps naming the
 * selected profile, so a failed sweep cannot look like a reselection. */
static bool _test_status_reports_attempt_cursor(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));

    connectivity_manager_operation_id_t operation = 0U;
    CHECK(_save_profile("Cursor A", "cursorA12", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Cursor B", "cursorB12", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Cursor C", "cursorC12", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));

    connectivity_manager_profile_snapshot_t profiles;
    CHECK(_wait_profile_count(3U, &profiles));
    const uint8_t selected = profiles.active_index;
    wifi_service_port_scan_record_t records[3];
    memset(records, 0, sizeof(records));
    for (size_t index = 0U; index < 3U; ++index)
    {
        const char *ssid = index == 0U ? "Cursor A" :
                           index == 1U ? "Cursor B" : "Cursor C";
        records[index].ssid_length = (uint8_t)strlen(ssid);
        memcpy(records[index].ssid, ssid, records[index].ssid_length);
        records[index].rssi = (int8_t)(-40 - (int)index * 5);
        records[index].channel = (uint8_t)(1U + index * 5U);
        records[index].security = WIFI_SERVICE_SECURITY_PERSONAL;
    }
    host_wifi_port_set_scan_records(records, 3U, false);

    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    /* No sweep yet: the cursor is absent. */
    CHECK(status.attempt_index == UINT8_MAX);
    CHECK(status.attempt_total == 0U);

    connectivity_manager_operation_id_t reconnect = 0U;
    wifi_service_status_snapshot_t service_status;
    CHECK(wifi_service_get_status(&service_status) == ESP_OK);
    wifi_service_operation_id_t service_operation = service_status.operation_id;
    CHECK(connectivity_manager_request_wifi_enable(&reconnect) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SCANNING, NULL));
    CHECK(_wait_scan(true, ESP_OK, NULL));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE,
                        WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_wait_wifi_service_attempt(service_operation, &service_operation, &status));
    CHECK(status.attempt_total == 3U);
    CHECK(status.attempt_index == selected);
    /* The reported SSID still names the selection, not the cursor. */
    CHECK(strcmp(status.ssid, "Cursor C") == 0);

    /* Each matched profile gets three attempts. The cursor stays on the
     * selected profile for its retries, then follows the attempt order. */
    for (unsigned step = 1U; step <= 9U; ++step)
    {
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                            WIFI_SERVICE_FAILURE_AP_NOT_FOUND, 0U) == ESP_OK);
        if (step < 9U)
        {
            CHECK(_wait_wifi_service_attempt(service_operation, &service_operation, &status));
            CHECK(status.attempt_total == 3U);
            CHECK(status.attempt_index < profiles.count);
            CHECK(strcmp(status.ssid, "Cursor C") == 0);
            if (step < 3U)
            {
                CHECK(status.attempt_index == selected);
            }
            else
            {
                CHECK(status.attempt_index != selected);
            }
        }
    }

    /* Once the sweep gives up the cursor is absent again. */
    CHECK(_wait_status_failure(CONNECTIVITY_MANAGER_STATE_IDLE,
                               CONNECTIVITY_MANAGER_FAILURE_AP_NOT_FOUND,
                               &status));
    CHECK(!status.wifi_enabled);
    CHECK(status.manual_hold);
    CHECK(status.attempt_index == UINT8_MAX);
    CHECK(status.attempt_total == 0U);
    CHECK(strcmp(status.ssid, "Cursor C") == 0);
    CHECK(_wait_terminal(reconnect, ESP_FAIL, false));
    CHECK(connectivity_manager_deinit(
              CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    puts("status cursor: attempt_index follows the sweep, ssid keeps the selection");
    return true;
}

static bool _race_init(void)
{
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    connectivity_manager_config_t config = s_manager_config;
    config.no_profile_radio_window_ms = 300000U;
    config.recovery_window_ms = 300000U;
    CHECK(connectivity_manager_init(&config) == ESP_OK);
    return true;
}

static bool _race_home(void)
{
    connectivity_manager_operation_id_t operation;
    CHECK(_request_personal_connect("Home", "password1", &operation));
    CHECK(_complete_connection(15U));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    return true;
}

static bool _manager_barrier(void)
{
    connectivity_manager_operation_id_t barrier;
    CHECK(connectivity_manager_request_connect_network("Missing", 7U, &barrier) == ESP_OK);
    CHECK(_wait_terminal(barrier, ESP_ERR_NOT_FOUND, false));
    return true;
}

static bool _test_late_start(bool resume)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation;
    if (resume)
    {
        CHECK(_race_home());
        CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
        CHECK(_wait_terminal(operation, ESP_OK, false));
    }
    const host_wifi_port_operation_t gate = resume ? HOST_WIFI_PORT_START : HOST_WIFI_PORT_INIT;
    host_wifi_port_gate(gate, true);
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(host_wifi_port_wait_gate(gate, TEST_TIMEOUT_MS));
    CHECK(_wait_terminal(operation, ESP_ERR_TIMEOUT, false));
    CHECK(connectivity_manager_suspend(30U) != ESP_OK);
    const unsigned stops = host_wifi_port_call_count(HOST_WIFI_PORT_STOP);
    host_wifi_port_release_gate(gate);
    CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_STOP, stops + 1U, TEST_TIMEOUT_MS));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_SUSPENDED));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_strict_start_timeout_policy(void)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    host_wifi_port_gate(HOST_WIFI_PORT_INIT, true);
    CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_INIT, TEST_TIMEOUT_MS));
    CHECK(_wait_terminal(operation, ESP_ERR_TIMEOUT, false));
    host_wifi_port_release_gate(HOST_WIFI_PORT_INIT);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_SUSPENDED));
    CHECK(_manager_barrier());
    CHECK(_wait_wifi_enabled(false));
    CHECK(_terminal_observer_count(operation, ESP_ERR_TIMEOUT, false) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.wifi_enabled && status.manual_hold && status.saved_profile);
    CHECK(strcmp(status.ssid, "Home") == 0);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_manual_start_failure(bool saved)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation;
    if (saved)
    {
        CHECK(_race_home());
        CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
        CHECK(_wait_terminal(operation, ESP_OK, false));
        host_wifi_port_fail_next(HOST_WIFI_PORT_START, 1U, ESP_FAIL);
        CHECK(connectivity_manager_request_connect_network("Home", 4U, &operation) == ESP_OK);
    }
    else
    {
        host_wifi_port_fail_next(HOST_WIFI_PORT_INIT, 1U, ESP_FAIL);
        CHECK(_request_personal_connect("Home", "password1", &operation));
    }
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.failure == CONNECTIVITY_MANAGER_FAILURE_RADIO_UNAVAILABLE);
    CHECK(!status.wifi_enabled && status.manual_hold && !status.radio_idle_timeout);
    CHECK(status.saved_profile == saved && !status.ipv4_address);
    host_freertos_advance_ticks(301000U);
    CHECK(_manager_barrier());
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.radio_idle_timeout && !status.wifi_enabled);
    CHECK(_terminal_observer_count(operation, ESP_FAIL, false) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_late_suspend(bool connected)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation = 0U;
    if (connected)
    {
        CHECK(_race_home());
    }
    else
    {
        CHECK(_request_personal_connect("Home", "password1", &operation));
        CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    }
    host_wifi_port_gate(HOST_WIFI_PORT_STOP, true);
    CHECK(connectivity_manager_suspend(50U) == ESP_ERR_TIMEOUT);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_STOP, TEST_TIMEOUT_MS));
    CHECK(connectivity_manager_resume(50U) != ESP_OK);
    host_wifi_port_release_gate(HOST_WIFI_PORT_STOP);
    CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_START, 2U, TEST_TIMEOUT_MS));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.ipv4_address && !status.connected_ssid[0]);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STARTED);
    if (connected)
    {
        CHECK(_wait_scan_operation(0U, true));
    }
    else
    {
        CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_CONNECT, 2U, TEST_TIMEOUT_MS));
        CHECK(_complete_connection(16U));
        CHECK(_wait_terminal(operation, ESP_OK, false));
        CHECK(_terminal_observer_count(operation, ESP_OK, false) == 1U);
    }
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_dirty_radio(void)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation;
    host_wifi_port_fail_next(HOST_WIFI_PORT_INIT, 1U, ESP_FAIL);
    host_wifi_port_leave_dirty_after_next_deinit();
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(connectivity_manager_request_wifi_power_on(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(!wifi_service_is_cleanup_pending());
    CHECK(_race_home());
    host_wifi_port_fail_next(HOST_WIFI_PORT_STOP, 1U, ESP_FAIL);
    host_wifi_port_fail_next(HOST_WIFI_PORT_DEINIT, 2U, ESP_FAIL);
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_FAIL, false));
    CHECK(host_wifi_port_wait_calls(HOST_WIFI_PORT_DEINIT, 5U, TEST_TIMEOUT_MS));
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(host_wifi_port_is_clean_snapshot() && host_wifi_port_credentials_are_zero());
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_preempt_completion(bool scanning, bool disable)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t operation;
    CHECK(_save_profile("Work", "password2", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(_save_profile("Home", "password1", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    const wifi_service_port_scan_record_t records[] =
    {
        {.ssid = "Home", .ssid_length = 4U, .security = WIFI_SERVICE_SECURITY_PERSONAL},
        {.ssid = "Work", .ssid_length = 4U, .security = WIFI_SERVICE_SECURITY_PERSONAL},
    };
    host_wifi_port_set_scan_records(records, 2U, false);
    CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
    CHECK(_wait_scan_operation(operation, true));
    const host_wifi_port_operation_t gate = scanning ? HOST_WIFI_PORT_SCAN_FINISH : HOST_WIFI_PORT_STOP;
    if (scanning)
    {
        host_wifi_port_gate(gate, true);
    }
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    if (!scanning)
    {
        CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
        host_wifi_port_gate(gate, true);
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_STA_DISCONNECTED,
                            WIFI_SERVICE_FAILURE_AUTHENTICATION, 0U) == ESP_OK);
    }
    CHECK(host_wifi_port_wait_gate(gate, TEST_TIMEOUT_MS));
    connectivity_manager_operation_id_t off = 0U;
    if (disable)
    {
        CHECK(connectivity_manager_request_wifi_disable(&off) == ESP_OK);
    }
    else
    {
        CHECK(connectivity_manager_cancel(operation) == ESP_OK);
        CHECK(connectivity_manager_cancel(operation) == ESP_OK);
    }
    CHECK(_manager_barrier());
    host_wifi_port_release_gate(gate);
    CHECK(_wait_terminal(operation, ESP_ERR_NOT_FINISHED, false));
    if (disable)
    {
        CHECK(_wait_terminal(off, ESP_OK, false));
        CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    }
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == (scanning ? 0U : 1U));
    CHECK(_terminal_observer_count(operation, ESP_ERR_NOT_FINISHED, false) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static atomic_bool s_block_radio;
static atomic_bool s_radio_blocked;

static void _block_radio(event_bus_msg_id_t message_id, uint32_t subtype,
                         const void *payload, size_t size, void *argument)
{
    (void)message_id;
    (void)subtype;
    (void)payload;
    (void)size;
    (void)argument;
    atomic_store(&s_radio_blocked, true);
    while (atomic_load(&s_block_radio))
    {
        _sleep_one_ms();
    }
}

static void _block_suspended_status(event_bus_msg_id_t message_id, uint32_t subtype,
                                    const void *payload, size_t size, void *argument)
{
    const connectivity_manager_status_snapshot_t *status = payload;
    if (size == sizeof(*status) && status->state == CONNECTIVITY_MANAGER_STATE_SUSPENDED)
    {
        _block_radio(message_id, subtype, payload, size, argument);
    }
}

static bool _test_suspend_after_automatic_rollback(void)
{
    CHECK(_race_init());
    CHECK(_race_home());
    atomic_store(&s_block_radio, true);
    atomic_store(&s_radio_blocked, false);
    event_bus_sub_handle_t blocker;
    CHECK(event_bus_subscribe(CONNECTIVITY_MANAGER_MSG, CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
                              _block_suspended_status, NULL, EVENT_BUS_DISPATCH_PUBLISHER, &blocker) == ESP_OK);
    CHECK(connectivity_manager_suspend(100U) == ESP_ERR_TIMEOUT);
    CHECK(atomic_load(&s_radio_blocked));
    CHECK(connectivity_manager_resume(50U) == ESP_ERR_TIMEOUT);
    atomic_store(&s_block_radio, false);
    CHECK(_wait_scan_operation(0U, true));
    CHECK(event_bus_unsubscribe_sync(blocker, TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STARTED);
    CHECK(connectivity_manager_suspend(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    wifi_service_lifecycle_t radio;
    CHECK(wifi_service_get_lifecycle(&radio) == ESP_OK);
    CHECK(radio.state == WIFI_RUNTIME_SUSPENDED && !radio.pending);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_SUSPENDED, NULL));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    CHECK(_wait_scan_operation(0U, true));
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_cancel_before_adoption(void)
{
    CHECK(_race_init());
    CHECK(_race_home());
    event_bus_sub_handle_t subscription;
    atomic_store(&s_block_radio, true);
    atomic_store(&s_radio_blocked, false);
    CHECK(event_bus_subscribe(WIFI_SERVICE_MSG, WIFI_SERVICE_MSG_SUB_TYPE_STATUS_SNAPSHOT,
                              _block_radio, NULL, EVENT_BUS_DISPATCH_PUBLISHER, &subscription) == ESP_OK);
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_GOT_IP, WIFI_SERVICE_FAILURE_NONE, 16U) == ESP_OK);
    for (unsigned count = 0U; count < TEST_TIMEOUT_MS && !atomic_load(&s_radio_blocked); ++count)
    {
        _sleep_one_ms();
    }
    CHECK(atomic_load(&s_radio_blocked));
    connectivity_manager_operation_id_t operation;
    CHECK(_request_personal_connect("Work", "password2", &operation));
    CHECK(connectivity_manager_cancel(operation) == ESP_OK);
    CHECK(_manager_barrier());
    atomic_store(&s_block_radio, false);
    CHECK(_wait_terminal(operation, ESP_ERR_NOT_FINISHED, false));
    CHECK(event_bus_unsubscribe_sync(subscription, TEST_TIMEOUT_MS) == ESP_OK);
    host_freertos_advance_ticks(301000U);
    CHECK(_manager_barrier());
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.state == CONNECTIVITY_MANAGER_STATE_IP_READY && status.ipv4_address == 16U);
    CHECK(strcmp(status.connected_ssid, "Home") == 0 && status.profile_persisted);
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 1U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_strict_connected(void)
{
    CHECK(_race_init());
    CHECK(_race_home());
    connectivity_manager_operation_id_t operation;
    const char *names[] = {"Home", "Work"};
    for (unsigned index = 0U; index < 2U; ++index)
    {
        CHECK(_save_profile(names[index], "password2", &operation));
        CHECK(_wait_terminal(operation, ESP_OK, false));
        _set_scan_record(names[index], WIFI_SERVICE_SECURITY_PERSONAL);
        CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
        CHECK(_wait_scan_operation(operation, true));
        CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
        CHECK(_complete_connection(20U + index));
        CHECK(_wait_terminal(operation, ESP_OK, false));
        connectivity_manager_status_snapshot_t status;
        CHECK(connectivity_manager_get_status(&status) == ESP_OK);
        CHECK(strcmp(status.connected_ssid, names[index]) == 0 && status.profile_persisted);
        CHECK(status.link_operation_id == operation && strcmp(status.requested_ssid, names[index]) == 0);
    }
    CHECK(host_wifi_port_call_count(HOST_WIFI_PORT_CONNECT) == 3U);
    const connectivity_manager_operation_id_t previous = operation;
    CHECK(_save_profile("Other", "password3", &operation));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.link_operation_id == previous && strcmp(status.requested_ssid, "Work") == 0);
    CHECK(connectivity_manager_request_wifi_enable(&operation) == ESP_OK);
    CHECK(_wait_scan_operation(operation, true));
    CHECK(_submit_event(WIFI_SERVICE_PORT_EVENT_SCAN_DONE, WIFI_SERVICE_FAILURE_NONE, 0U) == ESP_OK);
    CHECK(_complete_connection(22U));
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.link_operation_id == operation && strcmp(status.requested_ssid, "Other") == 0);
    CHECK(strcmp(status.connected_ssid, "Work") == 0 && strcmp(status.ssid, "Work") == 0);
    CHECK(connectivity_manager_request_wifi_disable(&operation) == ESP_OK);
    CHECK(_wait_terminal(operation, ESP_OK, false));
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(status.link_operation_id == 0U && status.requested_ssid[0] == '\0');
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static void *_release_claimed_disconnect(void *argument)
{
    bool *observed = argument;
    for (unsigned attempt = 0U; attempt < TEST_TIMEOUT_MS; ++attempt)
    {
        wifi_service_lifecycle_t lifecycle;
        if (wifi_service_get_lifecycle(&lifecycle) == ESP_OK && lifecycle.pending &&
                lifecycle.control == WIFI_CONTROL_SUSPEND && lifecycle.generation != 0U)
        {
            *observed = true;
            break;
        }
        _sleep_one_ms();
    }
    host_wifi_port_release_gate(HOST_WIFI_PORT_STOP);
    return NULL;
}

static bool _test_claimed_disconnect_standby(void)
{
    CHECK(_race_init());
    CHECK(_race_home());
    host_wifi_port_gate(HOST_WIFI_PORT_STOP, true);
    connectivity_manager_operation_id_t removal;
    CHECK(connectivity_manager_request_forget_network("Home", 4U, &removal) == ESP_OK);
    CHECK(host_wifi_port_wait_gate(HOST_WIFI_PORT_STOP, TEST_TIMEOUT_MS));
    bool observed = false;
    pthread_t releaser;
    CHECK(pthread_create(&releaser, NULL, _release_claimed_disconnect, &observed) == 0);
    const esp_err_t suspended = connectivity_manager_suspend(TEST_TIMEOUT_MS);
    CHECK(pthread_join(releaser, NULL) == 0 && observed);
    CHECK(suspended == ESP_OK && _wait_terminal(removal, ESP_OK, false));
    CHECK(connectivity_manager_resume(TEST_TIMEOUT_MS) == ESP_OK);
    connectivity_manager_status_snapshot_t status;
    CHECK(connectivity_manager_get_status(&status) == ESP_OK);
    CHECK(!status.saved_profile && !status.wifi_enabled && !status.ipv4_address);
    CHECK(_terminal_observer_count(removal, ESP_OK, false) == 1U);
    CHECK(_terminal_observer_count(removal, ESP_ERR_NOT_FINISHED, false) == 0U);
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _test_off_during_ui_backpressure(void)
{
    CHECK(_race_init());
    connectivity_manager_operation_id_t connect;
    CHECK(_request_personal_connect("Home", "password1", &connect));
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_CONNECTING));
    atomic_store(&s_block_ui_dispatch, true);
    connectivity_manager_operation_id_t scans[CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH];
    for (unsigned index = 0U; index < CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH; ++index)
    {
        CHECK(connectivity_manager_request_scan(&scans[index]) == ESP_OK);
        CHECK(_wait_scan_operation(scans[index], false));
    }
    connectivity_manager_operation_id_t off;
    CHECK(connectivity_manager_request_wifi_disable(&off) == ESP_OK);
    CHECK(_wait_wifi_service_status(WIFI_SERVICE_STATE_SUSPENDED));
    CHECK(host_wifi_port_state() == WIFI_SERVICE_PORT_STATE_STOPPED);
    CHECK(_terminal_observer_count(off, ESP_OK, false) == 0U);
    connectivity_manager_operation_id_t rejected;
    CHECK(connectivity_manager_request_scan(&rejected) == ESP_ERR_NO_MEM);
    atomic_store(&s_block_ui_dispatch, false);
    CHECK(_wait_terminal(off, ESP_OK, false));
    CHECK(_terminal_observer_count(connect, ESP_ERR_NOT_FINISHED, false) == 1U);
    for (unsigned index = 0U; index < CONFIG_CONNECTIVITY_MANAGER_QUEUE_DEPTH; ++index)
    {
        CHECK(_terminal_observer_count(scans[index], ESP_ERR_INVALID_STATE, true) == 1U);
    }
    CHECK(connectivity_manager_request_wifi_disable(&off) == ESP_OK);
    CHECK(_wait_terminal(off, ESP_OK, false));
    CHECK(connectivity_manager_deinit(TEST_TIMEOUT_MS) == ESP_OK);
    return true;
}

static bool _run_pipeline(void)
{
    host_freertos_reset_controls();
    host_wifi_port_reset();
    host_nv_storage_reset();
    CHECK(app_manager_mailbox_init() == ESP_OK);
    CHECK(event_bus_init() == ESP_OK);
    CHECK(app_manager_get_ui_dispatch_fn(&s_real_ui_dispatch) == ESP_OK);
    CHECK(s_real_ui_dispatch != NULL);
    CHECK(event_bus_register_ui_dispatch(
              _test_ui_dispatch, EVENT_BUS_MAX_PENDING_UI_BATCHES) == ESP_OK);
    event_bus_sub_handle_t status_terminal_subscription =
        EVENT_BUS_SUB_HANDLE_INVALID;
    event_bus_sub_handle_t scan_terminal_subscription =
        EVENT_BUS_SUB_HANDLE_INVALID;
    event_bus_sub_handle_t scan_ui_subscription =
        EVENT_BUS_SUB_HANDLE_INVALID;
    CHECK(event_bus_subscribe(
              CONNECTIVITY_MANAGER_MSG,
              CONNECTIVITY_MANAGER_MSG_SUB_TYPE_STATUS_SNAPSHOT,
              _terminal_status_event, NULL, EVENT_BUS_DISPATCH_PUBLISHER,
              &status_terminal_subscription) == ESP_OK);
    CHECK(event_bus_subscribe(
              CONNECTIVITY_MANAGER_MSG,
              CONNECTIVITY_MANAGER_MSG_SUB_TYPE_SCAN_SNAPSHOT,
              _terminal_scan_event, NULL, EVENT_BUS_DISPATCH_PUBLISHER,
              &scan_terminal_subscription) == ESP_OK);
    CHECK(event_bus_subscribe(
              CONNECTIVITY_MANAGER_MSG,
              CONNECTIVITY_MANAGER_MSG_SUB_TYPE_SCAN_SNAPSHOT,
              _scan_ui_event, NULL, EVENT_BUS_DISPATCH_UI,
              &scan_ui_subscription) == ESP_OK);

    CHECK(_test_wifi_cancel_dispositions());
    CHECK(_test_late_start(false));
    CHECK(_test_late_start(true));
    CHECK(_test_late_suspend(false));
    CHECK(_test_late_suspend(true));
    CHECK(_test_suspend_after_automatic_rollback());
    CHECK(_test_strict_start_timeout_policy());
    CHECK(_test_manual_start_failure(false));
    CHECK(_test_manual_start_failure(true));
    CHECK(_test_dirty_radio());
    CHECK(_test_preempt_completion(true, true));
    CHECK(_test_preempt_completion(true, false));
    CHECK(_test_preempt_completion(false, true));
    CHECK(_test_preempt_completion(false, false));
    CHECK(_test_cancel_before_adoption());
    CHECK(_test_strict_connected());
    CHECK(_test_claimed_disconnect_standby());
    CHECK(_test_off_during_ui_backpressure());
    CHECK(_test_radio_transition_failures());
    CHECK(_test_radio_suspend_releases_without_terminal());
    CHECK(_test_ipv4_renewal_preserves_operation());
    CHECK(_test_candidate_restart_failure_preserves_profile());
    CHECK(_test_candidate_suspend_resume(false, false, false));
    CHECK(_test_candidate_suspend_resume(true, false, false));
    CHECK(_test_candidate_suspend_resume(false, true, false));
    CHECK(_test_suspended_candidate_preemption(true, false));
    CHECK(_test_suspended_candidate_preemption(false, false));
    CHECK(_test_suspended_candidate_preemption(false, true));
    CHECK(_test_clear_persisted_profile_lifecycle());
    CHECK(_test_manager_init_resource_failures());
    CHECK(_test_operation_arbitration());
    CHECK(_test_candidate_failure_terminal(
              WIFI_SERVICE_FAILURE_AUTHENTICATION,
              CONNECTIVITY_MANAGER_FAILURE_AUTHENTICATION));
    CHECK(_test_candidate_failure_terminal(
              WIFI_SERVICE_FAILURE_ASSOCIATION_TIMEOUT,
              CONNECTIVITY_MANAGER_FAILURE_ASSOCIATION_TIMEOUT));
    CHECK(_test_candidate_failure_terminal(
              WIFI_SERVICE_FAILURE_DHCP_TIMEOUT,
              CONNECTIVITY_MANAGER_FAILURE_DHCP_TIMEOUT));
    CHECK(_test_cancel_failure_terminal());
    CHECK(_test_save_profile_does_not_connect());
    CHECK(_test_missing_profile_terminals());
    CHECK(_test_power_on_without_profile());
    CHECK(_test_power_on_with_profile());
    CHECK(_test_idle_window_activity_refresh());
    CHECK(_test_idle_window_suspend_resume());
    CHECK(_test_idle_parking_ownership());
    CHECK(_test_scan_with_policy_off_stops_radio());
    CHECK(_test_scan_suspend_resume());
    CHECK(_test_active_radio_failure_terminal());
    CHECK(_test_profile_read_failure_classification());
    host_nv_storage_reset();
    host_wifi_port_reset();
    _terminal_observer_reset();
    CHECK(connectivity_manager_init(&s_manager_config) == ESP_OK);
    CHECK(_wait_status(CONNECTIVITY_MANAGER_STATE_IDLE, NULL));
    connectivity_manager_operation_id_t save = 0U;
    CHECK(_save_profile("Example", "testpass", &save));
    CHECK(_wait_terminal(save, ESP_OK, false));
    uint8_t saved[TEST_PROFILE_BYTES];
    size_t size = 0U;
    CHECK(host_nv_storage_copy(saved, sizeof(saved), &size));
    CHECK(connectivity_manager_deinit(CONNECTIVITY_MANAGER_WAIT_FOREVER) == ESP_OK);
    CHECK(_test_invalid_profile(saved, size));
    CHECK(_test_hex_psk_recovery());
    CHECK(_test_profile_persistence_rollback());
    CHECK(_test_profile_list());
    CHECK(_test_scan_retry_standby(false));
    CHECK(_test_scan_retry_standby(true));
    CHECK(_test_retry_wait_resume(false));
    CHECK(_test_retry_wait_resume(true));
    CHECK(_test_foreground_scan_keeps_candidates());
    CHECK(_test_cancel_cycle_idle_window());
    CHECK(_test_save_during_scan_retry());
    CHECK(_test_edit_during_recovery(false));
    CHECK(_test_edit_during_recovery(true));
    CHECK(_test_save_queued_during_standby());
    CHECK(_test_saved_connect_policy());
    CHECK(_test_selection_write_failure());
    CHECK(_test_active_removal_rollback(false));
    CHECK(_test_active_removal_rollback(true));
    CHECK(_test_link_credential_changes(false));
    CHECK(_test_link_credential_changes(true));
    CHECK(_test_unsaved_link_profile_changes());
    CHECK(_test_paused_cycle_terminal());
    CHECK(_test_guarded_removal());
    CHECK(_test_recovery_window());
    CHECK(_test_shared_wifi_recovery());
    CHECK(_test_forget_store_failure_rolls_back());
    CHECK(_test_status_payload());
    CHECK(_test_status_reports_attempt_cursor());
    CHECK(_test_manager_deinit_terminal());
    CHECK(_test_terminal_outbox_deinit_barrier());
    CHECK(_test_manager_deinit_retry());
    CHECK(_test_queue_overflow());
    CHECK(_test_control_completion_generation());

    CHECK(host_wifi_port_is_clean_snapshot());
    CHECK(!host_wifi_port_thread_violation());
    CHECK(!host_wifi_port_scan_ownership_violation());
    CHECK(event_bus_unsubscribe(scan_ui_subscription) == ESP_OK);
    CHECK(event_bus_unsubscribe(scan_terminal_subscription) == ESP_OK);
    CHECK(event_bus_unsubscribe(status_terminal_subscription) == ESP_OK);
    CHECK(event_bus_unregister_ui_dispatch(_test_ui_dispatch) == ESP_OK);
    CHECK(app_manager_mailbox_deinit() == ESP_OK);
    return true;
}

int main(void)
{
    if (!_run_pipeline())
    {
        return 1;
    }
    puts("production connectivity manager pipeline tests passed");
    return 0;
}
