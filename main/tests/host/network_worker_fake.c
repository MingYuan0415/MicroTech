#include "esp_heap_caps.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <assert.h>
#include <pthread.h>
#include <stdbool.h>
#include <string.h>

/* Run the actual bridge worker. Advance the scripted publisher only after
 * the worker has drained coalesced updates and returned to its wait. */
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_changed = PTHREAD_COND_INITIALIZER;
static pthread_t s_worker;
static TaskFunction_t s_entry;
static bool s_wake;
static bool s_done;
static bool s_created;
static bool s_waiting;
static bool s_started;

#if CONFIG_BLE_RUNTIME_STREAM_DIAGNOSTICS
size_t heap_caps_get_largest_free_block(unsigned caps)
{
    (void)caps;
    return 0U;
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task)
{
    (void)task;
    return 0U;
}
#endif

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    if (!s_created)
    {
        s_created = true;
        return &s_wake;
    }
    return &s_done;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore)
{
    pthread_mutex_lock(&s_lock);
    *(bool *)semaphore = true;
    pthread_cond_broadcast(&s_changed);
    if (s_started && semaphore == &s_wake && !pthread_equal(s_worker, pthread_self()))
    {
        while (!s_done && (!s_waiting || s_wake))
        {
            pthread_cond_wait(&s_changed, &s_lock);
        }
    }
    pthread_mutex_unlock(&s_lock);
    return pdTRUE;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks)
{
    assert(ticks == portMAX_DELAY);
    pthread_mutex_lock(&s_lock);
    while (!*(bool *)semaphore)
    {
        if (semaphore == &s_wake)
        {
            s_waiting = true;
            pthread_cond_broadcast(&s_changed);
        }
        pthread_cond_wait(&s_changed, &s_lock);
    }
    s_waiting = false;
    *(bool *)semaphore = false;
    pthread_mutex_unlock(&s_lock);
    return pdTRUE;
}

void vSemaphoreDelete(SemaphoreHandle_t semaphore)
{
    if (semaphore == &s_wake)
    {
        if (s_started)
        {
            assert(pthread_join(s_worker, NULL) == 0);
        }
        s_started = false;
        s_created = false;
        s_wake = false;
        s_done = false;
    }
}

static void *_network_run(void *argument)
{
    s_entry(argument);
    return NULL;
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t entry, const char *name, uint32_t stack_depth,
                                   void *argument, UBaseType_t priority, TaskHandle_t *task,
                                   BaseType_t core_id)
{
    assert(strcmp(name, "app_network") == 0 && stack_depth && priority && !task);
    assert(core_id == CONFIG_MAIN_PROJECT_TASK_CORE_ID && !s_started);
    s_entry = entry;
    s_started = true;
    assert(pthread_create(&s_worker, NULL, _network_run, argument) == 0);
    return pdPASS;
}

void vTaskDelete(TaskHandle_t task)
{
    assert(task == NULL);
}
