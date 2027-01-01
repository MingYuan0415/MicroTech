#include "network_service.h"

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

static void _test_offline_phone_wifi(void)
{
    network_service_reset();
    network_status_t status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_OFFLINE);
    assert(!status.phone_available);
    uint32_t generation = status.generation;

    network_service_set_phone(true, false);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    assert(status.phone_available);
    assert(!status.metered);
    assert(status.generation > generation);
    generation = status.generation;

    network_service_set_wifi(0x0A000001U);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.phone_available);
    assert(!status.metered);
    assert(status.generation > generation);
}

static void _test_duplicates_and_metering(void)
{
    network_service_reset();
    uint32_t generation = network_service_get_status().generation;
    network_status_t status;

    network_service_set_wifi(0U);
    assert(network_service_get_status().route == NETWORK_ROUTE_OFFLINE);
    assert(network_service_get_status().generation == generation);

    network_service_set_phone(true, false);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    generation = status.generation;

    network_service_set_phone(true, false);
    assert(network_service_get_status().generation == generation);

    network_service_set_phone(true, true);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    assert(status.phone_available && status.metered);
    assert(status.generation == generation);

    network_service_set_phone(true, true);
    assert(network_service_get_status().generation == generation);

    network_service_set_phone(true, false);
    status = network_service_get_status();
    assert(!status.metered);
    assert(status.generation == generation);

    network_service_set_wifi(0x0A000001U);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation > generation);
    generation = status.generation;

    network_service_set_wifi(0x0A000001U);
    assert(network_service_get_status().generation == generation);
}

static void _test_ip_change_invalidates_stale_failures(void)
{
    network_service_reset();
    network_service_set_phone(true, false);
    network_service_set_wifi(0x0A000001U);

    network_status_t status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    const uint32_t old_generation = status.generation;
    const int64_t now = 1000LL;

    network_status_t stale = network_service_acquire(now);
    assert(stale.route == NETWORK_ROUTE_WIFI);
    assert(stale.generation == old_generation);

    network_service_set_wifi(0x0A000002U);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation > old_generation);
    const uint32_t new_generation = status.generation;

    network_service_report(stale, NETWORK_RESULT_FAILURE, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == new_generation);

    network_status_t fresh = network_service_acquire(now);
    assert(fresh.route == NETWORK_ROUTE_WIFI);
    assert(fresh.generation == new_generation);
    network_service_report(fresh, NETWORK_RESULT_FAILURE, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == new_generation);
}

static void _test_wifi_down_fallback_and_phone_loss(void)
{
    network_service_reset();
    network_service_set_phone(true, false);
    network_service_set_wifi(0x0A000001U);
    network_status_t status = network_service_get_status();
    const uint32_t wifi_generation = status.generation;
    assert(status.route == NETWORK_ROUTE_WIFI);

    network_service_set_wifi(0U);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    assert(status.phone_available);
    assert(status.generation > wifi_generation);
    const uint32_t phone_generation = status.generation;

    network_service_set_phone(false, false);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_OFFLINE);
    assert(!status.phone_available);
    assert(status.generation > phone_generation);
}

static void _test_failure_streak_and_fallback(void)
{
    network_service_reset();
    network_service_set_phone(true, false);
    network_service_set_wifi(0x0A000001U);
    const int64_t now = 5000LL;
    network_status_t status = network_service_get_status();
    const uint32_t wifi_generation = status.generation;

    network_status_t request = network_service_acquire(now);
    assert(request.route == NETWORK_ROUTE_WIFI);
    network_service_report(request, NETWORK_RESULT_FAILURE, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == wifi_generation);

    request = network_service_acquire(now);
    assert(request.route == NETWORK_ROUTE_WIFI);
    network_service_report(request, NETWORK_RESULT_SUCCESS, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == wifi_generation);

    request = network_service_acquire(now);
    assert(request.route == NETWORK_ROUTE_WIFI);
    network_service_report(request, NETWORK_RESULT_FAILURE, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == wifi_generation);

    request = network_service_acquire(now);
    assert(request.route == NETWORK_ROUTE_WIFI);
    network_service_report(request, NETWORK_RESULT_IGNORED, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation == wifi_generation);

    request = network_service_acquire(now);
    assert(request.route == NETWORK_ROUTE_WIFI);
    network_service_report(request, NETWORK_RESULT_FAILURE, now);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    assert(status.phone_available);
    assert(status.generation > wifi_generation);
}

static void _test_wifi_probe_and_pinned_request(void)
{
    network_service_reset();
    network_service_set_phone(true, false);
    network_service_set_wifi(0x0A000001U);
    const int64_t fallback_time = 10000LL;

    for (int attempt = 0; attempt < 2; ++attempt)
    {
        network_status_t request = network_service_acquire(fallback_time);
        assert(request.route == NETWORK_ROUTE_WIFI);
        network_service_report(request, NETWORK_RESULT_FAILURE, fallback_time);
    }

    network_status_t status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);
    const uint32_t phone_generation = status.generation;

    network_status_t pinned_request = network_service_acquire(fallback_time);
    assert(pinned_request.route == NETWORK_ROUTE_PHONE);
    assert(pinned_request.generation == phone_generation);

    network_status_t immediate_request = network_service_acquire(fallback_time);
    assert(immediate_request.route == NETWORK_ROUTE_PHONE);

    network_status_t early_request = network_service_acquire(fallback_time + 59999LL);
    assert(early_request.route == NETWORK_ROUTE_PHONE);
    assert(network_service_get_status().route == NETWORK_ROUTE_PHONE);

    const int64_t probe_time = fallback_time + 60000LL;
    network_status_t probe_request = network_service_acquire(probe_time);
    assert(probe_request.route == NETWORK_ROUTE_WIFI);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_PHONE);

    network_status_t other_request = network_service_acquire(probe_time);
    assert(other_request.route == NETWORK_ROUTE_PHONE);
    network_status_t later_request = network_service_acquire(probe_time + 1000LL);
    assert(later_request.route == NETWORK_ROUTE_PHONE);
    assert(network_service_get_status().route == NETWORK_ROUTE_PHONE);

    network_service_report(probe_request, NETWORK_RESULT_SUCCESS, probe_time);
    status = network_service_get_status();
    assert(status.route == NETWORK_ROUTE_WIFI);
    assert(status.generation > phone_generation);
    const uint32_t wifi_generation = status.generation;

    assert(pinned_request.route == NETWORK_ROUTE_PHONE);
    assert(pinned_request.generation == phone_generation);
    assert(other_request.route == NETWORK_ROUTE_PHONE);

    network_status_t promoted_request = network_service_acquire(probe_time + 1000LL);
    assert(promoted_request.route == NETWORK_ROUTE_WIFI);
    assert(promoted_request.generation == wifi_generation);
}

static void _test_request_pause_and_idle_grace(void)
{
    network_service_reset();
    assert(!network_service_wifi_parked());
    assert(!network_service_request_wifi(1000));
    network_service_set_phone(true, false);
    network_service_set_wifi(0x0A000001U);
    const int64_t now = 1000LL;

    network_status_t first = network_service_request_begin(now);
    assert(first.route == NETWORK_ROUTE_WIFI);
    assert(!network_service_wifi_idle(true, now));

    network_status_t second = network_service_request_begin(now);
    assert(second.route == NETWORK_ROUTE_WIFI);
    network_service_request_end(first.route);
    assert(!network_service_wifi_idle(true, now));
    network_service_request_end(second.route);
    assert(network_service_wifi_idle(true, now));

    network_status_t fallback = network_service_request_begin(now);
    assert(fallback.route == NETWORK_ROUTE_PHONE);
    assert(!network_service_wifi_parked());
    assert(!network_service_request_wifi(now));
    network_service_request_end(fallback.route);
    assert(network_service_wifi_idle(true, now));

    const int64_t demand_time = 2000LL;
    network_service_set_phone(false, false);
    assert(network_service_wifi_parked());
    network_status_t offline = network_service_request_begin(demand_time);
    assert(offline.route == NETWORK_ROUTE_OFFLINE);
    network_service_request_end(offline.route);
    assert(!network_service_wifi_idle(true, demand_time + 29999LL));
    assert(!network_service_wifi_parked());
    assert(network_service_wifi_idle(true, demand_time + 30000LL));

    network_service_wifi_idle(false, demand_time + 30000LL);
    network_status_t resumed = network_service_request_begin(demand_time + 30000LL);
    assert(resumed.route == NETWORK_ROUTE_WIFI);
    network_service_request_end(resumed.route);
}

int main(void)
{
    _test_offline_phone_wifi();
    _test_duplicates_and_metering();
    _test_ip_change_invalidates_stale_failures();
    _test_wifi_down_fallback_and_phone_loss();
    _test_failure_streak_and_fallback();
    _test_wifi_probe_and_pinned_request();
    _test_request_pause_and_idle_grace();
    return 0;
}
