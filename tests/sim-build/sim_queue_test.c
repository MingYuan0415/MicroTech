/** @file Exercise queue ownership in the simulator's FreeRTOS port. */
#include <assert.h>

#include "sim_freertos.h"

static void _roundtrip(QueueHandle_t queue, int value)
{
    int received = -1;
    assert(xQueueSend(queue, &value, 0U) == pdTRUE);
    assert(xQueueReceive(queue, &received, 0U) == pdTRUE);
    assert(received == value);
    assert(uxQueueMessagesWaiting(queue) == 0U);
}

int main(void)
{
    StaticQueue_t storage = {0};
    uint8_t items[2U * sizeof(int)];

    assert(xQueueCreate(0U, sizeof(int)) == NULL);
    assert(xQueueCreateWithCaps(2U, 0U, 0U) == NULL);
    assert(xQueueCreateStatic(0U, sizeof(int), items, &storage) == NULL);
    for (int i = 0; i < 64; ++i)
    {
        QueueHandle_t dynamic = xQueueCreate(2U, sizeof(int));
        assert(dynamic && dynamic->dynamic && dynamic->owns_items);
        _roundtrip(dynamic, i);
        vQueueDelete(dynamic);

        QueueHandle_t caps = xQueueCreateWithCaps(2U, sizeof(int), 0U);
        assert(caps && caps->dynamic && caps->owns_items);
        _roundtrip(caps, i);
        vQueueDeleteWithCaps(caps);

        QueueHandle_t fixed = xQueueCreateStatic(2U, sizeof(int), items, &storage);
        assert(fixed == &storage && fixed->items == items);
        assert(!fixed->dynamic && !fixed->owns_items);
        assert(xQueueCreateStatic(2U, sizeof(int), items, &storage) == NULL);
        _roundtrip(fixed, i);
        vQueueDelete(fixed);
    }
    return 0;
}
