/** @file Shared camera_service fake for simulator and cross-layer tests. */
#include "camera_service.h"
#include "camera_capabilities.h"
#include "sim_fakes_camera.h"

#include <pthread.h>
#include <string.h>

typedef enum fake_mode
{
    FAKE_MODE_NORMAL = 0,
    FAKE_MODE_MISSING,
    FAKE_MODE_START_FAILED,
    FAKE_MODE_INTERRUPTED,
    FAKE_MODE_STARTING,
} fake_mode_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static fake_mode_t s_mode = FAKE_MODE_NORMAL;
static bool s_active;
static uint32_t s_session;
static uint32_t s_next_session = 1U;
static uint32_t s_sequence;
static uint32_t s_mode_frames;
static uint32_t s_frames;
static uint32_t s_session_frames;
static uint32_t s_starts;
static uint32_t s_stops;
static uint16_t s_buffers[2][CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT];
static int s_back_index;
static bool s_borrowed;
static int s_borrowed_index = -1;
static uint32_t s_borrowed_sequence;
static bool s_mirror;
static bool s_flash_pending;

static const char *_mode_name(fake_mode_t mode)
{
    switch (mode)
    {
    case FAKE_MODE_MISSING:
        return "missing";
    case FAKE_MODE_START_FAILED:
        return "start_failed";
    case FAKE_MODE_INTERRUPTED:
        return "interrupted";
    case FAKE_MODE_STARTING:
        return "starting";
    default:
        return "normal";
    }
}

static void _fill_frame(uint16_t *pixels, uint32_t sequence)
{
    static const uint16_t bars[8] =
    {
        0xFFFFU, 0xFFE0U, 0x07FFU, 0x07E0U,
        0xF81FU, 0xF800U, 0x001FU, 0x0000U,
    };
    for (uint32_t y = 0; y < CAMERA_PREVIEW_HEIGHT; ++y)
    {
        for (uint32_t x = 0; x < CAMERA_PREVIEW_WIDTH; ++x)
        {
            pixels[y * CAMERA_PREVIEW_WIDTH + x] =
                bars[(x * 8U) / CAMERA_PREVIEW_WIDTH];
        }
    }

    const uint32_t marker_x = (sequence * 6U) % (CAMERA_PREVIEW_WIDTH - 32U);
    for (uint32_t y = 16U; y < 48U; ++y)
    {
        for (uint32_t x = marker_x; x < marker_x + 32U; ++x)
        {
            pixels[y * CAMERA_PREVIEW_WIDTH + x] = 0xFFFFU;
        }
    }

    /* Eight binary frame-number blocks along the bottom edge. */
    for (uint32_t bit = 0U; bit < 8U; ++bit)
    {
        const uint16_t color = ((sequence >> bit) & 1U) != 0U ? 0xFFFFU : 0x0000U;
        const uint32_t x0 = 40U + bit * 30U;
        for (uint32_t y = 440U; y < 464U; ++y)
        {
            for (uint32_t x = x0; x < x0 + 24U; ++x)
            {
                pixels[y * CAMERA_PREVIEW_WIDTH + x] = color;
            }
        }
    }
}

int sim_camera_fake_set_mode(const char *mode)
{
    fake_mode_t next;
    if (mode == NULL)
    {
        return -1;
    }
    if (strcmp(mode, "normal") == 0)
    {
        next = FAKE_MODE_NORMAL;
    }
    else if (strcmp(mode, "missing") == 0)
    {
        next = FAKE_MODE_MISSING;
    }
    else if (strcmp(mode, "start_failed") == 0)
    {
        next = FAKE_MODE_START_FAILED;
    }
    else if (strcmp(mode, "interrupted") == 0)
    {
        next = FAKE_MODE_INTERRUPTED;
    }
    else if (strcmp(mode, "starting") == 0)
    {
        next = FAKE_MODE_STARTING;
    }
    else
    {
        return -1;
    }

    pthread_mutex_lock(&s_lock);
    s_mode = next;
    s_mode_frames = 0U;
    pthread_mutex_unlock(&s_lock);
    return 0;
}

const char *sim_camera_fake_get_mode(void)
{
    pthread_mutex_lock(&s_lock);
    const char *name = _mode_name(s_mode);
    pthread_mutex_unlock(&s_lock);
    return name;
}

void sim_camera_fake_get_stats(sim_camera_fake_stats_t *stats)
{
    if (stats == NULL)
    {
        return;
    }
    pthread_mutex_lock(&s_lock);
    stats->active = s_active;
    stats->borrowed = s_borrowed;
    stats->frames = s_frames;
    stats->session_frames = s_session_frames;
    stats->starts = s_starts;
    stats->stops = s_stops;
    pthread_mutex_unlock(&s_lock);
}

camera_service_capabilities_t camera_service_get_capabilities(void)
{
    return SIM_MOSAICO ? camera_preview_capabilities("H2", 30U, true, true) :
           camera_preview_capabilities(NULL, 45U, false, false);
}

esp_err_t camera_service_init(const struct bsp_camera_ops *ops)
{
    (void)ops;
    pthread_mutex_lock(&s_lock);
    s_active = false;
    s_borrowed = false;
    s_borrowed_index = -1;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_deinit(void)
{
    pthread_mutex_lock(&s_lock);
    if (s_borrowed)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_active = false;
    s_session = 0U;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_start(uint32_t *session)
{
    if (session == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_lock);
    if (s_active && *session != 0U && *session == s_session)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_OK;
    }
    ++s_starts;
    if (s_mode == FAKE_MODE_MISSING)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_NOT_FOUND;
    }
    if (s_mode == FAKE_MODE_START_FAILED)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_FAIL;
    }
    if (s_active)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    s_active = true;
    s_session = s_next_session++;
    if (s_session == 0U)
    {
        s_session = s_next_session++;
    }
    s_mode_frames = 0U;
    s_session_frames = 0U;
    s_mirror = false;
    s_flash_pending = false;
    *session = s_session;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_stop(uint32_t session)
{
    pthread_mutex_lock(&s_lock);
    if (session == 0U || !s_active || session != s_session)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_OK;
    }
    if (s_borrowed)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_active = false;
    s_session = 0U;
    s_session_frames = 0U;
    ++s_stops;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_get_status(camera_service_status_t *status)
{
    if (status == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_lock);
    status->error = ESP_OK;
    if (s_mode == FAKE_MODE_MISSING)
    {
        status->state = CAMERA_SERVICE_UNAVAILABLE;
        status->error = ESP_ERR_NOT_FOUND;
    }
    else if (!s_active)
    {
        status->state = (s_mode == FAKE_MODE_START_FAILED) ?
                        CAMERA_SERVICE_ERROR : CAMERA_SERVICE_IDLE;
        if (status->state == CAMERA_SERVICE_ERROR)
        {
            status->error = ESP_FAIL;
        }
    }
    else if (s_mode == FAKE_MODE_STARTING)
    {
        status->state = CAMERA_SERVICE_STARTING;
    }
    else if (s_mode == FAKE_MODE_INTERRUPTED && s_mode_frames > 0U)
    {
        status->state = CAMERA_SERVICE_ERROR;
        status->error = ESP_FAIL;
    }
    else
    {
        status->state = CAMERA_SERVICE_STREAMING;
    }
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_acquire_preview(uint32_t session, camera_preview_t *view)
{
    if (view == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_lock);
    if (!s_active || session == 0U || session != s_session)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_mode == FAKE_MODE_MISSING || s_mode == FAKE_MODE_STARTING)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_NOT_FOUND;
    }
    if (s_mode == FAKE_MODE_INTERRUPTED && s_mode_frames > 0U)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_borrowed &&
            (view->pixels != s_buffers[s_borrowed_index] ||
             view->sequence != s_borrowed_sequence))
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_ARG;
    }

    const int index = s_back_index;
    s_back_index = 1 - s_back_index;
    const uint32_t sequence = ++s_sequence;
    uint16_t *pixels = s_buffers[index];
    _fill_frame(pixels, sequence);
    const bool flash = s_flash_pending;
    s_flash_pending = false;
    if (s_mirror)
    {
        for (uint32_t y = 0; y < CAMERA_PREVIEW_HEIGHT; ++y)
        {
            uint16_t *row = pixels + y * CAMERA_PREVIEW_WIDTH;
            for (uint32_t x = 0; x < CAMERA_PREVIEW_WIDTH / 2U; ++x)
            {
                const uint16_t tmp = row[x];
                row[x] = row[CAMERA_PREVIEW_WIDTH - 1U - x];
                row[CAMERA_PREVIEW_WIDTH - 1U - x] = tmp;
            }
        }
    }
    if (flash)
    {
        for (uint32_t i = 0; i < CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT; ++i)
        {
            uint32_t r = (pixels[i] >> 11) & 0x1FU;
            uint32_t g = (pixels[i] >> 5) & 0x3FU;
            uint32_t b = pixels[i] & 0x1FU;
            r = r + 8U < 31U ? r + 8U : 31U;
            g = g + 16U < 63U ? g + 16U : 63U;
            b = b + 8U < 31U ? b + 8U : 31U;
            pixels[i] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
    ++s_frames;
    ++s_mode_frames;
    ++s_session_frames;
    s_borrowed = true;
    s_borrowed_index = index;
    s_borrowed_sequence = sequence;
    view->pixels = pixels;
    view->sequence = sequence;
    view->flash = flash;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_release_preview(uint32_t session, camera_preview_t *view)
{
    if (view == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    pthread_mutex_lock(&s_lock);
    if (!s_active || session != s_session)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_borrowed || view->pixels != s_buffers[s_borrowed_index] ||
            view->sequence != s_borrowed_sequence)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_ARG;
    }
    s_borrowed = false;
    s_borrowed_index = -1;
    s_borrowed_sequence = 0U;
    view->pixels = NULL;
    view->sequence = 0U;
    view->flash = false;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_set_mirror(uint32_t session, bool enabled)
{
    if (!camera_service_get_capabilities().mirror)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    pthread_mutex_lock(&s_lock);
    if (session == 0U || !s_active || session != s_session ||
            s_mode != FAKE_MODE_NORMAL || s_flash_pending)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_mirror = enabled;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}

esp_err_t camera_service_request_flash(uint32_t session)
{
    if (!camera_service_get_capabilities().flash)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }
    pthread_mutex_lock(&s_lock);
    if (session == 0U || !s_active || session != s_session ||
            s_mode != FAKE_MODE_NORMAL || s_flash_pending)
    {
        pthread_mutex_unlock(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_flash_pending = true;
    pthread_mutex_unlock(&s_lock);
    return ESP_OK;
}
