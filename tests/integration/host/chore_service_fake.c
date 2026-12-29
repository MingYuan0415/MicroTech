#include "chore_service.h"
#include "host_chore.h"

#include <pthread.h>
#include <string.h>

static pthread_mutex_t s_control_lock = PTHREAD_MUTEX_INITIALIZER;
static bool s_reject_next;
static bool s_defer_next;
static chore_service_job_t s_deferred_job;

static void _host_chore_run(const chore_service_job_t *job)
{
    static const atomic_bool cancelled = false;
    const chore_service_cancel_token_t token =
    {
        .requested = &cancelled,
    };
    job->run(&token, job->arg);
    if (job->release != NULL)
    {
        job->release(job->arg);
    }
}

void host_chore_reject_next(void)
{
    pthread_mutex_lock(&s_control_lock);
    s_reject_next = true;
    pthread_mutex_unlock(&s_control_lock);
}

void host_chore_defer_next(void)
{
    pthread_mutex_lock(&s_control_lock);
    s_defer_next = true;
    pthread_mutex_unlock(&s_control_lock);
}

bool host_chore_complete_deferred(void)
{
    pthread_mutex_lock(&s_control_lock);
    if (s_deferred_job.run == NULL)
    {
        pthread_mutex_unlock(&s_control_lock);
        return false;
    }
    chore_service_job_t job = s_deferred_job;
    memset(&s_deferred_job, 0, sizeof(s_deferred_job));
    pthread_mutex_unlock(&s_control_lock);

    _host_chore_run(&job);
    return true;
}

esp_err_t chore_service_submit(const chore_service_job_t *job,
                               chore_service_handle_t *handle)
{
    if (job == NULL || job->run == NULL || handle == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_control_lock);
    if (s_reject_next)
    {
        s_reject_next = false;
        pthread_mutex_unlock(&s_control_lock);
        return ESP_ERR_NO_MEM;
    }
    if (s_defer_next)
    {
        s_defer_next = false;
        if (s_deferred_job.run != NULL)
        {
            pthread_mutex_unlock(&s_control_lock);
            return ESP_ERR_NO_MEM;
        }
        s_deferred_job = *job;
        pthread_mutex_unlock(&s_control_lock);
        memset(handle, 0, sizeof(*handle));
        return ESP_OK;
    }
    pthread_mutex_unlock(&s_control_lock);

    _host_chore_run(job);
    memset(handle, 0, sizeof(*handle));
    return ESP_OK;
}

esp_err_t chore_service_cancel(chore_service_handle_t *handle,
                               uint32_t timeout_ms)
{
    (void)timeout_ms;
    if (handle == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    memset(handle, 0, sizeof(*handle));
    return ESP_OK;
}

bool chore_service_cancel_pending(const chore_service_cancel_token_t *cancel)
{
    return cancel != NULL && cancel->requested != NULL &&
           atomic_load_explicit(cancel->requested, memory_order_acquire);
}
