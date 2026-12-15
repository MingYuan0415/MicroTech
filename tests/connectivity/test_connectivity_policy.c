#include "connectivity_manager_internal.h"

#include <assert.h>

static const connectivity_manager_config_t s_config =
{
    .recovery_window_ms = 300000U,
    .recovery_initial_delay_ms = 10000U,
    .recovery_max_delay_ms = 60000U,
};

static void _test_cycle_end(void)
{
    const struct
    {
        manager_mode_t mode;
        manager_end_t reason;
        manager_disposition_t disposition;
        manager_phase_t phase;
    } cases[] =
    {
        {MANAGER_MODE_MANUAL, MANAGER_END_FAILURE, MANAGER_IDLE_RADIO, MANAGER_PHASE_IDLE},
        {MANAGER_MODE_MANUAL, MANAGER_END_CONNECTED, MANAGER_KEEP_LINK, MANAGER_PHASE_CONNECTED},
        {MANAGER_MODE_FOREGROUND, MANAGER_END_FAILURE, MANAGER_STOP_RADIO, MANAGER_PHASE_IDLE},
        {MANAGER_MODE_FOREGROUND, MANAGER_END_CANCELED, MANAGER_IDLE_RADIO, MANAGER_PHASE_IDLE},
        {MANAGER_MODE_AUTO, MANAGER_END_FAILURE, MANAGER_BACKOFF, MANAGER_PHASE_RECOVERY_WAIT},
        {MANAGER_MODE_AUTO, MANAGER_END_EXPIRED, MANAGER_STOP_RADIO, MANAGER_PHASE_IDLE},
        {MANAGER_MODE_AUTO, MANAGER_END_DISABLED, MANAGER_STOP_RADIO, MANAGER_PHASE_IDLE},
    };
    const manager_phase_t phases[] = {MANAGER_PHASE_SCANNING, MANAGER_PHASE_SCAN_RETRY,
                                      MANAGER_PHASE_CONNECTING, MANAGER_PHASE_WAITING_IP,
                                      MANAGER_PHASE_ATTEMPT_RETRY, MANAGER_PHASE_PAUSED
                                     };
    for (size_t index = 0U; index < sizeof(cases) / sizeof(cases[0]); ++index)
    {
        for (size_t step = 0U; step < sizeof(phases) / sizeof(phases[0]); ++step)
        {
            manager_worker_t worker = {.config = &s_config, .radio.state = WIFI_RUNTIME_READY};
            manager_begin_cycle(&worker, cases[index].mode, 0U, cases[index].mode == MANAGER_MODE_AUTO ? 0U : 1U, 0U);
            manager_transition(&worker, phases[step]);
            worker.attempt_position = 1U;
            worker.attempt_ordinal = 1U;
            assert(manager_finish_cycle(&worker, cases[index].reason, CONNECTIVITY_MANAGER_FAILURE_AP_NOT_FOUND,
                                        100U) == cases[index].disposition);
            assert(worker.phase == cases[index].phase && worker.resume_phase == MANAGER_PHASE_IDLE);
            assert(worker.cycle_operation_id == 0U && worker.attempt_position == 0U && worker.attempt_ordinal == 0U);
            assert(manager_recovering(&worker) == (cases[index].disposition == MANAGER_BACKOFF));
        }
    }
}

static void _test_deadline_wrap(void)
{
    manager_worker_t worker = {.config = &s_config};
    TickType_t now = UINT32_MAX - 5000U;
    const TickType_t deadline = now + pdMS_TO_TICKS(s_config.recovery_window_ms);
    const unsigned delays[] = {10000U, 20000U, 40000U, 60000U, 60000U, 60000U, 50000U};
    for (size_t round = 0U; round < sizeof(delays) / sizeof(delays[0]); ++round)
    {
        manager_begin_cycle(&worker, MANAGER_MODE_AUTO, 0U, 0U, now);
        assert(worker.cycle_retry_deadline == deadline);
        assert(manager_finish_cycle(&worker, MANAGER_END_FAILURE,
                                    CONNECTIVITY_MANAGER_FAILURE_LINK_LOST, now) == MANAGER_BACKOFF);
        now += pdMS_TO_TICKS(delays[round]);
        assert(worker.recovery_next_scan == now);
    }
    assert(now == deadline);
    assert(manager_finish_cycle(&worker, MANAGER_END_FAILURE,
                                CONNECTIVITY_MANAGER_FAILURE_LINK_LOST, now) == MANAGER_STOP_RADIO);
}

static void _test_attempts(void)
{
    manager_worker_t worker = {.config = &s_config, .profile_count = 3U, .attempt_order = {1U, 0U, 2U}};
    manager_begin_cycle(&worker, MANAGER_MODE_AUTO, 2U, 0U, 0U);
    manager_attempt_begin(&worker, 2U);
    worker.scan_matched_mask = 5U;
    assert(manager_attempt_next(&worker) == 2U);
    assert(!manager_retry_attempt(&worker, CONNECTIVITY_MANAGER_FAILURE_AUTHENTICATION, 1U));
    assert(worker.rejected_profiles == 4U && worker.attempt_order[0] == 1U);
    assert(manager_attempt_next(&worker) == 0U);
    assert(!manager_retry_attempt(&worker, CONNECTIVITY_MANAGER_FAILURE_DHCP_TIMEOUT, 2U));
    assert(manager_attempt_next(&worker) == CONNECTIVITY_MANAGER_NO_ACTIVE_PROFILE);
    manager_begin_cycle(&worker, MANAGER_MODE_FOREGROUND, 1U, 7U, 10U);
    assert(worker.rejected_profiles == 0U);
    assert(manager_retry_attempt(&worker, CONNECTIVITY_MANAGER_FAILURE_DHCP_TIMEOUT, 20U));
    manager_pause(&worker, worker.phase);
    assert(worker.resume_phase == MANAGER_PHASE_ATTEMPT_RETRY && worker.cycle_operation_id == 7U);
    manager_transition(&worker, worker.resume_phase);
    assert(manager_retry_attempt(&worker, CONNECTIVITY_MANAGER_FAILURE_LINK_LOST, 30U));
    assert(!manager_retry_attempt(&worker, CONNECTIVITY_MANAGER_FAILURE_AP_NOT_FOUND, 40U));
}

static void _test_operation_handoff(void)
{
    manager_worker_t worker = {.config = &s_config};
    manager_begin_cycle(&worker, MANAGER_MODE_FOREGROUND, 0U, 45U, 0U);
    worker.operation_kind = MANAGER_OPERATION_CONNECT;
    worker.active_command = MANAGER_COMMAND_RECONNECT;
    worker.operation_id = 45U;
    manager_cancel_intent_t intent;
    assert(manager_operation_plan(&worker, MANAGER_COMMAND_SCAN, &intent));
    assert(intent == MANAGER_CANCEL_NONE);
    assert(manager_operation_plan(&worker, MANAGER_COMMAND_DISCONNECT, &intent));
    assert(intent == MANAGER_CANCEL_END);
    manager_operation_interrupt(&worker, intent, UINT32_MAX - 10U);
    const TickType_t deadline = worker.handoff_deadline;
    manager_operation_interrupt(&worker, MANAGER_CANCEL_PAUSE, 100U);
    assert(worker.handoff_deadline == deadline && worker.cancel_intent == MANAGER_CANCEL_END);
    wifi_service_status_snapshot_t terminal =
    {
        .operation_complete = true, .operation_result = ESP_OK, .ipv4_address = 15U,
        .state = WIFI_SERVICE_STATE_IP_READY
    };
    assert(manager_operation_outcome(&worker, &terminal) == MANAGER_CANCEL_NONE);
    terminal.operation_result = ESP_FAIL;
    terminal.operation_failure = WIFI_SERVICE_FAILURE_AUTHENTICATION;
    assert(manager_operation_outcome(&worker, &terminal) == MANAGER_CANCEL_END);
    terminal.operation_failure = WIFI_SERVICE_FAILURE_DRIVER;
    assert(manager_operation_outcome(&worker, &terminal) == MANAGER_CANCEL_NONE);
    worker.pending_command_valid = true;
    worker.pending_command.type = MANAGER_COMMAND_DISCONNECT;
    assert(!manager_operation_plan(&worker, MANAGER_COMMAND_SCAN, &intent));
    assert(!manager_operation_plan(&worker, MANAGER_COMMAND_CONNECT, &intent));
    assert(manager_operation_plan(&worker, MANAGER_COMMAND_FORGET, &intent));
    manager_operation_retire(&worker);
    assert(worker.operation_id == 0U && worker.cycle_operation_id == 45U && worker.pending_command_valid);
}

int main(void)
{
    _test_operation_handoff();
    _test_cycle_end();
    _test_deadline_wrap();
    _test_attempts();
    return 0;
}
