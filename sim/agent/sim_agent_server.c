/** @file Agent TCP JSON-RPC server (127.0.0.1, one request per line).
 *
 * Response envelope: {"id":<echo>,"ok":true,"result":{...}} or
 * {"id":<echo>,"ok":false,"error":"<message>"}.
 */
#include <arpa/inet.h>
#include <limits.h>
#include <stdatomic.h>
#include <sys/stat.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "cJSON.h"

#include "app_manager.h"
#include "app_manager_builtin.h"
#include "app_manager_navigation.h"
#include "app_manager_task_switcher.h"
#include "app_manager_types.h"
#include "esp_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

#include "sim_agent.h"
#include "sim_agent_query.h"
#include "sim_agent_tree.h"
#include "sim_backends.h"
#if SIM_MOSAICO
    #include "sim_fakes_compass.h"
#endif
#include "file_service.h"
#include "sim_sd_host.h"
#include "sd_storage_service.h"
#include "recorder_service.h"
#include "nv_storage.h"
#include "network_http_fake.h"
#include "network_runtime.h"
#include "network_service.h"
#include "app_product_config.h"
#include "connectivity_manager.h"
#include "wifi_service.h"
#include "sim_bsp.h"
#include "sim_http.h"
#include "sim_lv_adapter.h"
#include "sim_png.h"
#include "sim_time.h"
#include "time_service.h"
#include "music_service.h"
#include "music_app_internal.h"
#include "weather_service.h"
#ifdef SIM_MUSIC_REAL
    #include "music_service_internal.h"
#else
    #include "sim_fakes_music.h"
#endif
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    #include "sim_fakes_camera.h"
#endif
#if defined(MT_PRODUCT_HAS_BT_HEADSET)
    #include "host_bt_headset.h"
#endif
#include "host_device_link_service.h"
#include "host_wifi_port.h"
#include "connectivity_manager.h"

#define SIM_AGENT_LINE_MAX (256 * 1024)
/* Matches weather_service_port_retry_after(), which caps parsed headers. */
#define SIM_WEATHER_RETRY_AFTER_MAX 3600U

#include "sim_quit.h"

static _Atomic int s_listen_fd = -1;
static pthread_t s_accept_thread;
static atomic_bool s_running;
static pthread_mutex_t s_rpc_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t s_apps_snapshot_lock = PTHREAD_MUTEX_INITIALIZER;
static app_manager_page_stack_t s_music_stack_snapshot;
static char s_active_page_snapshot[APP_MANAGER_ID_BYTES];
static bool s_apps_snapshot_valid;
static char s_out_dir[256] = "shots";
#ifdef SIM_MUSIC_REAL
    static uint32_t s_sim_stream_generation;
#endif

typedef enum sim_wait_idle_result
{
    SIM_WAIT_IDLE_SETTLED = 0,
    SIM_WAIT_IDLE_TIMEOUT,
    SIM_WAIT_IDLE_PAUSED,
    SIM_WAIT_IDLE_FAILED,
} sim_wait_idle_result_t;

static sim_wait_idle_result_t _fb_state(uint64_t *hash_out,
                                        uint32_t *animations_out)
{
    const uint16_t *fb = sim_bsp_framebuffer();
    const size_t words = (size_t)SIM_BSP_H_RES * SIM_BSP_V_RES;
    uint64_t hash = UINT64_C(1469598103934665603);

    if (esp_lv_adapter_lock(-1) != ESP_OK)
    {
        return SIM_WAIT_IDLE_FAILED;
    }
    if (sim_lv_paused())
    {
        esp_lv_adapter_unlock();
        return SIM_WAIT_IDLE_PAUSED;
    }
    for (size_t i = 0; i < words; i++)
    {
        hash ^= fb[i];
        hash *= UINT64_C(1099511628211);
    }
    if (hash_out != NULL)
    {
        *hash_out = hash;
    }
    if (animations_out != NULL)
    {
        *animations_out = lv_anim_count_running();
    }
    esp_lv_adapter_unlock();
    return SIM_WAIT_IDLE_SETTLED;
}

static bool _safe_shot_name(const char *raw, char *out, size_t out_size)
{
    const char *name = ((raw != NULL) && (raw[0] != '\0')) ? raw : "agent.png";

    if ((strchr(name, '/') != NULL) || (strchr(name, '\\') != NULL) ||
            (strstr(name, "..") != NULL))
    {
        return false;
    }
    snprintf(out, out_size, "%s", name);
    return true;
}

static bool _number_in_range(const cJSON *item, double minimum,
                             double maximum)
{
    return cJSON_IsNumber(item) && (item->valuedouble >= minimum) &&
           (item->valuedouble <= maximum);
}

static bool _integer_in_range(const cJSON *item, double minimum,
                              double maximum)
{
    return _number_in_range(item, minimum, maximum) &&
           (item->valuedouble == (double)(int32_t)item->valuedouble);
}

static bool _layer_name_valid(const char *layer)
{
    return (layer != NULL) &&
           ((strcmp(layer, "screen") == 0) ||
            (strcmp(layer, "top") == 0) ||
            (strcmp(layer, "sys") == 0) ||
            (strcmp(layer, "bottom") == 0));
}

static bool _path_from_json(const cJSON *value, int32_t *path,
                            size_t *path_len)
{
    if (!cJSON_IsArray(value))
    {
        return false;
    }
    const size_t count = (size_t)cJSON_GetArraySize(value);
    if (count > 64U)
    {
        return false;
    }
    for (size_t i = 0U; i < count; i++)
    {
        const cJSON *item = cJSON_GetArrayItem(value, (int)i);
        if (!_number_in_range(item, 0.0, INT32_MAX) ||
                (item->valuedouble != (double)(int32_t)item->valuedouble))
        {
            return false;
        }
        path[i] = (int32_t)item->valuedouble;
    }
    *path_len = count;
    return true;
}

static void _merge_object(cJSON *target, const cJSON *source)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, source)
    {
        if (item->string != NULL)
        {
            cJSON *copy = cJSON_Duplicate(item, true);
            if (copy != NULL)
            {
                cJSON_AddItemToObject(target, item->string, copy);
            }
        }
    }
}

static bool _optional_bool(const cJSON *item)
{
    return (item == NULL) || cJSON_IsBool(item);
}

static bool _optional_uint32_in_range(const cJSON *item, uint32_t maximum)
{
    if (item == NULL)
    {
        return true;
    }
    if (!cJSON_IsNumber(item) || item->valuedouble < 0.0 ||
            item->valuedouble > (double)maximum)
    {
        return false;
    }
    const uint32_t value = (uint32_t)item->valuedouble;
    return item->valuedouble == (double)value;
}

/** @brief Seed a scrollable album with one corrupt image and a native-size wallpaper. */
static esp_err_t _sim_album_fixture(void)
{
    sd_storage_service_usage_t usage = {0};
    esp_err_t err = sd_storage_service_usage_acquire(SD_STORAGE_SERVICE_USAGE_MAINTENANCE, &usage);
    if (err != ESP_OK)
    {
        return err;
    }
    const char *root = host_sd_directory();
    char path[128];
    snprintf(path, sizeof(path), "%s/DCIM", root);
    const size_t screen = (size_t)SIM_BSP_H_RES * SIM_BSP_V_RES;
    uint16_t *pixels = malloc((screen > 160U * 120U ? screen : 160U * 120U) * sizeof(*pixels));
    if (!pixels || (mkdir(path, 0775) != 0 && errno != EEXIST))
    {
        err = ESP_FAIL;
        goto done;
    }
    /* Distinct thumbnails and a damaged file for scrolling and recovery tests. */
    for (int i = 1; i <= 24; ++i)
    {
        snprintf(path, sizeof(path), "%s/DCIM/View%02d.png", root, i);
        if (access(path, F_OK) == 0)
        {
            continue;
        }
        if (i == 22)
        {
            FILE *file = fopen(path, "wb");
            if (file == NULL || fclose(file) != 0)
            {
                err = ESP_FAIL;
                break;
            }
            continue;
        }
        const bool wallpaper = i == 23;
        const int width = wallpaper ? SIM_BSP_H_RES : 160;
        const int height = wallpaper ? SIM_BSP_V_RES : 120;
        for (int py = 0; py < height; ++py)
        {
            const int y = py * 120 / height;
            const int dy = (py - 32 * height / 120) * 160 / width;
            for (int px = 0; px < width; ++px)
            {
                const int x = px * 160 / width;
                int dx = x - 28 - i * 37 % 104;
                uint16_t sky = (uint16_t)(((9 + i * 7 % 20) << 11) |
                                          ((18 + y / 3) << 5) | (14 + i * 5 % 17));
                uint16_t color = dx * dx + dy * dy < 256 ? 0xffceU : sky;
                if (y > 48 + abs(x - i * 13 % 160) / 2) color = 0x52caU;
                if (y > 64 + abs(x - i * 29 % 160) / 3) color = 0x2187U;
                if (y > 96) color = 0x1104U;
                pixels[py * width + px] = color;
            }
        }
        if (sim_png_save_rgb565(path, pixels, width, height, wallpaper ? 1 : 2) != 0)
        {
            err = ESP_FAIL;
            break;
        }
    }
    (void)sd_storage_service_note_content_change(&usage);
done:
    free(pixels);
    (void)sd_storage_service_usage_release(&usage);
    return err;
}

/** @brief Seed bounded, real UTF-8 files for storage UI review. */
static esp_err_t _sim_storage_fixture(void)
{
    sd_storage_service_usage_t usage = {0};
    esp_err_t result = sd_storage_service_usage_acquire(
                           SD_STORAGE_SERVICE_USAGE_MAINTENANCE, &usage);
    if (result != ESP_OK)
    {
        return result;
    }
    const char *root = host_sd_directory();
    char path[FILE_SERVICE_PATH_BYTES];
    static const char *const directories[] =
    {
        "审查目录", "审查目录/空目录", "审查目录/多层路径",
        "审查目录/多层路径/完整中文路径换行显示的子目录",
        "审查目录/多层路径/完整中文路径换行显示的子目录/另一个完整中文名称用于验证路径不截断的目录",
    };
    for (size_t index = 0U; index < sizeof(directories) / sizeof(directories[0]); ++index)
    {
        if (snprintf(path, sizeof(path), "%s/%s", root, directories[index]) >= (int)sizeof(path) ||
                (mkdir(path, 0775) != 0 && errno != EEXIST))
        {
            result = ESP_FAIL;
            goto done;
        }
    }
    for (unsigned index = 0U; index < 24U; ++index)
    {
        (void)snprintf(path, sizeof(path), "%s/审查目录/%02u_完整中文文件名称需要多行显示而不能被固定行高裁切.txt",
                       root, index);
        FILE *file = fopen(path, "wb");
        if (file == NULL)
        {
            result = ESP_FAIL;
            goto done;
        }
        const bool written = fputs("UTF-8 fixture\n", file) >= 0;
        const int closed = fclose(file);
        if (!written || closed != 0)
        {
            result = ESP_FAIL;
            goto done;
        }
    }
    (void)sd_storage_service_note_content_change(&usage);
done:
    (void)sd_storage_service_usage_release(&usage);
    return result;
}

/** @brief Run a version-bound request through the production file worker. */
static esp_err_t _sim_storage_action(file_service_storage_action_t action)
{
    file_service_result_t result = {0};
    file_service_snapshot_t initial;
    if (file_service_get_snapshot(&initial) != ESP_OK)
    {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_err_t submit = file_service_request_storage(action, initial.generation, &result);
    if (submit != ESP_OK)
    {
        return submit;
    }
    for (unsigned attempt = 0U; attempt < 400U; ++attempt)
    {
        file_service_snapshot_t snapshot;
        if (file_service_get_snapshot(&snapshot) == ESP_OK &&
                snapshot.storage.operation_id == result.operation_id &&
                (snapshot.storage.state == FILE_SERVICE_RESULT_DONE ||
                 snapshot.storage.state == FILE_SERVICE_RESULT_FAILED))
        {
            return snapshot.storage.error;
        }
        usleep(5000);
    }
    return ESP_ERR_TIMEOUT;
}

/* The PM task may be waiting for a saver brightness change on the UI
 * mailbox. The RPC thread owns CI stepping, so waiting synchronously for
 * that same PM task would also stop the mailbox from running. */
static esp_err_t _sim_set_pm_timeout(bool standby, int32_t value)
{
    if (!sim_lv_ci_enabled())
    {
        return standby ? app_manager_pm_set_standby_delay_ms(value) :
               app_manager_pm_set_timeout_ms(value);
    }
    const esp_err_t result = standby ? app_manager_pm_set_standby_delay_ms_async(value) :
                             app_manager_pm_set_timeout_ms_async(value);
    if (result != ESP_OK)
    {
        return result;
    }
    for (unsigned attempt = 0; attempt < 200; ++attempt)
    {
        const int32_t saved = standby ? app_manager_pm_get_standby_delay_ms() :
                              app_manager_pm_get_timeout_ms();
        if (saved == value)
        {
            return ESP_OK;
        }
        if (attempt && !sim_lv_paused() && sim_lv_ci_step(33) != 0)
        {
            return ESP_FAIL;
        }
        usleep(5000);
    }
    return ESP_ERR_TIMEOUT;
}

static const char *_wait_idle_error(sim_wait_idle_result_t result)
{
    if (result == SIM_WAIT_IDLE_PAUSED)
    {
        return "adapter paused";
    }
    if (result == SIM_WAIT_IDLE_FAILED)
    {
        return "wait idle failed";
    }
    return "wait idle timed out";
}

static void _capture_apps_snapshot_on_ui(void *arg)
{
    (void)arg;
    app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
    size_t task_count = 0U;
    const bool have_tasks = app_manager_get_recent_tasks(
                                tasks, APP_MANAGER_MAX_RECENT_TASKS,
                                &task_count) == ESP_OK;
    app_manager_page_stack_t stack;
    const esp_err_t stack_result = app_manager_get_page_stack("music",
        &stack);
    (void)pthread_mutex_lock(&s_apps_snapshot_lock);
    s_active_page_snapshot[0] = '\0';
    for (size_t index = 0U; have_tasks && index < task_count; ++index)
    {
        if (tasks[index].active && tasks[index].page_id != NULL)
        {
            (void)snprintf(s_active_page_snapshot,
                           sizeof(s_active_page_snapshot), "%s",
                           tasks[index].page_id);
            break;
        }
    }
    s_apps_snapshot_valid = have_tasks && stack_result == ESP_OK;
    if (s_apps_snapshot_valid)
    {
        s_music_stack_snapshot = stack;
    }
    else
    {
        memset(&s_music_stack_snapshot, 0, sizeof(s_music_stack_snapshot));
    }
    (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
}

static bool _capture_apps_snapshot_now_ci(void)
{
    if (!sim_lv_ci_enabled() ||
            app_manager_ui_post(_capture_apps_snapshot_on_ui, NULL) != ESP_OK)
    {
        return false;
    }
    if (sim_lv_ci_step(0U) != 0)
    {
        return false;
    }
    (void)pthread_mutex_lock(&s_apps_snapshot_lock);
    const bool valid = s_apps_snapshot_valid;
    (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
    return valid;
}

static void _add_weather_status(cJSON *result)
{
    weather_service_status_snapshot_t status = {0};

    const bool initialized = weather_service_get_status(&status) == ESP_OK;
    cJSON_AddBoolToObject(result, "weather_initialized", initialized);
    if (!initialized)
    {
        cJSON_AddBoolToObject(result, "network_ready", false);
        cJSON_AddNumberToObject(result, "weather_state",
                                WEATHER_SERVICE_STATE_ERROR);
        cJSON_AddNumberToObject(result, "weather_failure",
                                WEATHER_SERVICE_FAILURE_INTERNAL);
        return;
    }
    cJSON_AddBoolToObject(result, "network_ready", status.network_ready);
    cJSON_AddNumberToObject(result, "weather_state", status.state);
    cJSON_AddNumberToObject(result, "weather_failure", status.failure);
    cJSON_AddNumberToObject(result, "weather_generation", (double)status.generation);
    const char *outcome = "pending";
    if (status.state == WEATHER_SERVICE_STATE_READY)
    {
        outcome = "ready";
    }
    else if (status.state == WEATHER_SERVICE_STATE_DEGRADED)
    {
        outcome = "degraded";
    }
    else if (status.state == WEATHER_SERVICE_STATE_RATE_LIMITED)
    {
        outcome = "rate_limited";
    }
    cJSON_AddStringToObject(result, "weather_result", outcome);
}

static sim_wait_idle_result_t _wait_idle(uint32_t timeout_ms,
        uint64_t *hash_out, uint32_t *steps_out)
{
    const uint32_t budget = (timeout_ms == 0U) ? 5000U : timeout_ms;
    uint32_t spent = 0U;
    uint32_t steps = 0U;
    uint64_t previous = 0U;
    bool have_previous = false;

    while (spent < budget)
    {
        uint64_t current;
        uint64_t after;
        uint32_t animations;
        sim_wait_idle_result_t state;

        if (sim_lv_paused())
        {
            return SIM_WAIT_IDLE_PAUSED;
        }

        if (sim_lv_ci_enabled())
        {
            if (sim_lv_ci_step(33U) != 0)
            {
                return SIM_WAIT_IDLE_FAILED;
            }
            steps++;
            spent += 33U;
            state = _fb_state(&current, NULL);
            if (state != SIM_WAIT_IDLE_SETTLED)
            {
                return state;
            }
            if (sim_lv_ci_step(33U) != 0)
            {
                return SIM_WAIT_IDLE_FAILED;
            }
            steps++;
            spent += 33U;
            state = _fb_state(&after, &animations);
        }
        else
        {
            usleep(33000U);
            spent += 33U;
            state = _fb_state(&current, NULL);
            if (state != SIM_WAIT_IDLE_SETTLED)
            {
                return state;
            }
            usleep(33000U);
            spent += 33U;
            state = _fb_state(&after, &animations);
        }
        if (state != SIM_WAIT_IDLE_SETTLED)
        {
            return state;
        }
        if (animations == 0U && have_previous &&
                previous == current && current == after)
        {
            if (sim_lv_ci_enabled())
            {
                (void)_capture_apps_snapshot_now_ci();
            }
            if (hash_out != NULL)
            {
                *hash_out = after;
            }
            if (steps_out != NULL)
            {
                *steps_out = steps;
            }
            return SIM_WAIT_IDLE_SETTLED;
        }
        previous = after;
        have_previous = true;
    }
    if (hash_out != NULL)
    {
        const sim_wait_idle_result_t state = _fb_state(hash_out, NULL);
        if (state != SIM_WAIT_IDLE_SETTLED)
        {
            return state;
        }
    }
    if (steps_out != NULL)
    {
        *steps_out = steps;
    }
    return SIM_WAIT_IDLE_TIMEOUT;
}

static const char *_product_target_name(void)
{
#ifdef MT_PRODUCT_DEVICE_PLATFORM
    if (strcmp(MT_PRODUCT_DEVICE_PLATFORM, "ESP32-S3") == 0)
    {
        return "esp32s3";
    }
    if (strcmp(MT_PRODUCT_DEVICE_PLATFORM, "ESP32-P4") == 0)
    {
        return "esp32p4";
    }
    if (strcmp(MT_PRODUCT_DEVICE_PLATFORM, "ESP32-S31") == 0)
    {
        return "esp32s31";
    }
#endif
    return CONFIG_IDF_TARGET;
}

static cJSON *_handle(cJSON *request, bool *ok)
{
    const char *method = cJSON_GetStringValue(
                             cJSON_GetObjectItemCaseSensitive(request, "method"));
    cJSON *params = cJSON_GetObjectItemCaseSensitive(request, "params");
    cJSON *result = cJSON_CreateObject();

    *ok = (method != NULL);
    if (result == NULL)
    {
        return NULL;
    }
    if (method == NULL)
    {
        *ok = false;
        cJSON_Delete(result);
        return NULL;
    }
    if (strcmp(method, "sim.ping") == 0)
    {
        cJSON_AddStringToObject(result, "version", "sim-m6");
        cJSON_AddNumberToObject(result, "agent_api_version", 2);
        cJSON_AddStringToObject(result, "product", MT_PRODUCT_NAME);
        cJSON_AddStringToObject(result, "target", _product_target_name());
        cJSON_AddStringToObject(result, "config_target", CONFIG_IDF_TARGET);
        cJSON_AddBoolToObject(result, "network_initialized",
                              network_runtime_is_ready());
        cJSON *panel = cJSON_AddObjectToObject(result, "panel");
        if (panel != NULL)
        {
            cJSON_AddNumberToObject(panel, "width", SIM_BSP_H_RES);
            cJSON_AddNumberToObject(panel, "height", SIM_BSP_V_RES);
        }
#ifdef SIM_MUSIC_REAL
        cJSON_AddStringToObject(result, "music_backend", "real");
#else
        cJSON_AddStringToObject(result, "music_backend", "fake");
#endif
        cJSON_AddNumberToObject(result, "width", SIM_BSP_H_RES);
        cJSON_AddNumberToObject(result, "height", SIM_BSP_V_RES);
        cJSON_AddNumberToObject(result, "pid", (double)getpid());
        cJSON_AddBoolToObject(result, "ci", sim_lv_ci_enabled());
        cJSON_AddNumberToObject(result, "frames",
                                (double)sim_lv_frame_count());
        _add_weather_status(result);
        /* The lifecycle query drains via the mailbox; it is only safe while the
         * worker free-runs. In CI the worker is step-gated, and while paused the
         * mailbox is not drained at all, so both cases must skip the query
         * instead of blocking the RPC thread (and s_rpc_lock) forever. */
        if (sim_lv_ci_enabled() || sim_lv_paused())
        {
            cJSON_AddNullToObject(result, "active_app");
        }
        else
        {
            const char *active_app = app_manager_get_active_app_id();
            if (active_app != NULL)
            {
                cJSON_AddStringToObject(result, "active_app", active_app);
            }
            else
            {
                cJSON_AddNullToObject(result, "active_app");
            }
        }
        cJSON_AddBoolToObject(result, "paused", sim_lv_paused());
    }
    else if (strcmp(method, "sim.step") == 0)
    {
        const cJSON *ms = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                              params, "ms") : NULL;
        const uint32_t step_ms = (ms != NULL && cJSON_IsNumber(ms))
                                 ? (uint32_t)ms->valuedouble : 33U;
        if (!sim_lv_ci_enabled())
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "not in --ci mode");
        }
        else if ((step_ms % 33U) != 0U)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "ms must be a multiple of 33");
        }
        else
        {
            (void)pthread_mutex_lock(&s_apps_snapshot_lock);
            s_apps_snapshot_valid = false;
            (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
            *ok = (sim_lv_ci_step(step_ms) == 0);
            if (*ok)
            {
                /* Once the requested virtual time has advanced, the snapshot
                 * is a diagnostic only. Do not turn a capture failure into a
                 * failed step after topology has already mutated. */
                (void)_capture_apps_snapshot_now_ci();
            }
            cJSON_AddNumberToObject(result, "frames",
                                    (double)sim_lv_frame_count());
        }
    }
    else if (strcmp(method, "sim.wait_idle") == 0)
    {
        const cJSON *to = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                              params, "timeout_ms") : NULL;
        uint64_t hash = 0U;
        uint32_t steps = 0U;
        sim_wait_idle_result_t wait_result;

        if ((to != NULL) && !_number_in_range(to, 0.0, UINT32_MAX))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid timeout_ms");
        }
        else
        {
            wait_result = _wait_idle((to != NULL) ? (uint32_t)to->valuedouble
                                     : 5000U, &hash, &steps);
            if ((wait_result == SIM_WAIT_IDLE_PAUSED) ||
                    (wait_result == SIM_WAIT_IDLE_FAILED))
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        _wait_idle_error(wait_result));
            }
            else
            {
                cJSON_AddBoolToObject(result, "idle",
                                      wait_result == SIM_WAIT_IDLE_SETTLED);
                cJSON_AddNumberToObject(result, "hash", (double)hash);
                cJSON_AddNumberToObject(result, "steps", steps);
                *ok = true;
            }
        }
    }
    else if (strcmp(method, "sim.screenshot") == 0)
    {
        const cJSON *name = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                params, "name") : NULL;
        const cJSON *wi = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                              params, "wait_idle") : NULL;
        char path[512];
        char *pixels = NULL;

        if (((name != NULL) && !cJSON_IsString(name)) || !_optional_bool(wi))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid screenshot params");
            return result;
        }
        if ((wi == NULL) || cJSON_IsTrue(wi))
        {
            const sim_wait_idle_result_t wait_result = _wait_idle(5000U, NULL,
                NULL);
            if (wait_result != SIM_WAIT_IDLE_SETTLED)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        _wait_idle_error(wait_result));
                return result;
            }
        }
        (void)mkdir(s_out_dir, 0775);
        {
            char shot_name[128];
            const char *raw = (name != NULL && cJSON_IsString(name))
                              ? name->valuestring : NULL;
            if (!_safe_shot_name(raw, shot_name, sizeof(shot_name)))
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error", "invalid name");
                return result;
            }
            snprintf(path, sizeof(path), "%s/%s", s_out_dir, shot_name);
        }
        pixels = malloc((size_t)SIM_BSP_H_RES * SIM_BSP_V_RES * 2U);
        if (pixels == NULL)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "no memory");
        }
        else
        {
            const esp_err_t lock_result = esp_lv_adapter_lock(-1);
            if (lock_result == ESP_OK)
            {
                memcpy(pixels, sim_bsp_framebuffer(),
                       (size_t)SIM_BSP_H_RES * SIM_BSP_V_RES * 2U);
                esp_lv_adapter_unlock();
                *ok = (sim_png_save_rgb565(path, (const uint16_t *)pixels,
                                           SIM_BSP_H_RES, SIM_BSP_V_RES, 1) == 0);
            }
            else
            {
                *ok = false;
            }
            free(pixels);
            if (*ok)
            {
                cJSON_AddStringToObject(result, "path", path);
            }
            else
            {
                cJSON_AddStringToObject(result, "error", "screenshot failed");
            }
        }
    }
    else if (strcmp(method, "sim.tree") == 0)
    {
        const cJSON *layers = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(
                                  params, "include_layers") :
                              NULL;
        char *tree = NULL;

        (void)esp_lv_adapter_lock(-1);
        tree = sim_agent_tree_dump_active_screen(cJSON_IsTrue(layers));
        (void)esp_lv_adapter_unlock();
        if (tree == NULL)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "tree dump failed");
        }
        else
        {
            cJSON *parsed = cJSON_Parse(tree);
            free(tree);
            if (parsed == NULL)
            {
                *ok = false;
            }
            else
            {
                cJSON_AddItemToObject(result, "tree", parsed);
            }
        }
    }
    else if (strcmp(method, "sim.find") == 0)
    {
        const cJSON *query = params != NULL ?
                             cJSON_GetObjectItemCaseSensitive(params, "query") :
                             NULL;
        const cJSON *limit_item = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "limit") : NULL;
        const cJSON *layers = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(
                                  params, "include_layers") : NULL;
        const cJSON *visible = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(
                                   params, "visible_only") : NULL;
        uint32_t limit = 20U;
        char *query_text = NULL;
        char *text = NULL;
        const char *error = NULL;

        if ((query == NULL) || !cJSON_IsObject(query) ||
                (cJSON_GetArraySize(query) == 0))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "empty query");
        }
        else if (((limit_item != NULL) &&
                  !_integer_in_range(limit_item, 1.0, 200.0)) ||
                 ((layers != NULL) && !cJSON_IsBool(layers)) ||
                 ((visible != NULL) && !cJSON_IsBool(visible)))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid find params");
        }
        else
        {
            if (limit_item != NULL)
            {
                limit = (uint32_t)limit_item->valuedouble;
            }
            query_text = cJSON_PrintUnformatted(query);
            if (query_text == NULL)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        "find serialization failed");
                return result;
            }
            (void)esp_lv_adapter_lock(-1);
            text = sim_agent_query_find_active_screen(
                       query_text, cJSON_IsTrue(layers), limit,
                       cJSON_IsTrue(visible), &error);
            (void)esp_lv_adapter_unlock();
            free(query_text);
            if (text == NULL)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        error != NULL ? error : "find failed");
            }
            else
            {
                cJSON *parsed = cJSON_Parse(text);
                free(text);
                if (parsed == NULL)
                {
                    *ok = false;
                    cJSON_AddStringToObject(result, "error",
                                            "find serialization failed");
                }
                else
                {
                    _merge_object(result, parsed);
                    cJSON_Delete(parsed);
                }
            }
        }
    }
    else if (strcmp(method, "sim.inspect") == 0)
    {
        const cJSON *layer_item = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "layer") : NULL;
        const cJSON *path_item = params != NULL ?
                                 cJSON_GetObjectItemCaseSensitive(
                                     params, "path") : NULL;
        const cJSON *depth_item = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "depth") : NULL;
        const cJSON *nodes_item = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "max_nodes") : NULL;
        const char *layer = (layer_item != NULL &&
                             cJSON_IsString(layer_item)) ?
                            layer_item->valuestring : "screen";
        int32_t path[64];
        size_t path_len = 0U;
        uint32_t depth = 3U;
        uint32_t max_nodes = 256U;
        bool truncated = false;
        char *text = NULL;
        const char *error = NULL;

        if (!_path_from_json(path_item, path, &path_len) ||
                ((layer_item != NULL) &&
                 (!cJSON_IsString(layer_item) ||
                  !_layer_name_valid(layer_item->valuestring))) ||
                ((depth_item != NULL) &&
                 !_integer_in_range(depth_item, 0.0, 16.0)) ||
                ((nodes_item != NULL) &&
                 !_integer_in_range(nodes_item, 1.0, 4096.0)))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid inspect params");
        }
        else
        {
            if (depth_item != NULL)
            {
                depth = (uint32_t)depth_item->valuedouble;
            }
            if (nodes_item != NULL)
            {
                max_nodes = (uint32_t)nodes_item->valuedouble;
            }
            (void)esp_lv_adapter_lock(-1);
            text = sim_agent_query_inspect_active_screen(
                       layer, path, path_len, depth, max_nodes, &truncated,
                       &error);
            (void)esp_lv_adapter_unlock();
            if (text == NULL)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        error != NULL ? error : "inspect failed");
            }
            else
            {
                cJSON *parsed = cJSON_Parse(text);
                free(text);
                if (parsed == NULL)
                {
                    *ok = false;
                    cJSON_AddStringToObject(result, "error",
                                            "inspect serialization failed");
                }
                else
                {
                    _merge_object(result, parsed);
                    cJSON_Delete(parsed);
                }
            }
        }
    }
    else if (strcmp(method, "sim.hit_test") == 0)
    {
        const cJSON *x = params != NULL ?
                         cJSON_GetObjectItemCaseSensitive(params, "x") : NULL;
        const cJSON *y = params != NULL ?
                         cJSON_GetObjectItemCaseSensitive(params, "y") : NULL;
        char *text = NULL;
        const char *error = NULL;

        if (!_integer_in_range(x, 0.0, SIM_BSP_H_RES - 1U) ||
                !_integer_in_range(y, 0.0, SIM_BSP_V_RES - 1U))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error",
                                    "invalid hit-test params");
        }
        else
        {
            (void)esp_lv_adapter_lock(-1);
            text = sim_agent_query_hit_test((int32_t)x->valuedouble,
                                            (int32_t)y->valuedouble,
                                            &error);
            (void)esp_lv_adapter_unlock();
            if (text == NULL)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        error != NULL ? error :
                                        "hit-test failed");
            }
            else
            {
                cJSON *parsed = cJSON_Parse(text);
                free(text);
                if (parsed == NULL)
                {
                    *ok = false;
                    cJSON_AddStringToObject(result, "error",
                                            "hit-test serialization failed");
                }
                else
                {
                    _merge_object(result, parsed);
                    cJSON_Delete(parsed);
                }
            }
        }
    }
    else if (strcmp(method, "sim.query_geometry") == 0)
    {
        const cJSON *x = params != NULL ?
                         cJSON_GetObjectItemCaseSensitive(params, "x") : NULL;
        const cJSON *y = params != NULL ?
                         cJSON_GetObjectItemCaseSensitive(params, "y") : NULL;
        const cJSON *layer_item = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "layer") : NULL;
        const cJSON *path_item = params != NULL ?
                                 cJSON_GetObjectItemCaseSensitive(
                                     params, "path") : NULL;
        const char *layer = (layer_item != NULL &&
                             cJSON_IsString(layer_item)) ?
                            layer_item->valuestring : "screen";
        int32_t path[64];
        size_t path_len = 0U;
        bool use_point = (x != NULL) || (y != NULL);
        char *text = NULL;
        const char *error = NULL;

        if ((layer_item != NULL &&
                (!cJSON_IsString(layer_item) ||
                 !_layer_name_valid(layer_item->valuestring))) ||
                (use_point && layer_item != NULL) ||
                (use_point && path_item != NULL) ||
                (use_point &&
                 (!_integer_in_range(x, 0.0, SIM_BSP_H_RES - 1U) ||
                  !_integer_in_range(y, 0.0, SIM_BSP_V_RES - 1U))))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error",
                                    "invalid geometry params");
        }
        else if (!use_point && !_path_from_json(path_item, path, &path_len))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error",
                                    "invalid geometry params");
        }
        else
        {
            (void)esp_lv_adapter_lock(-1);
            text = sim_agent_query_geometry(
                       use_point ? (int32_t)x->valuedouble : 0,
                       use_point ? (int32_t)y->valuedouble : 0,
                       use_point, layer, path, path_len, &error);
            (void)esp_lv_adapter_unlock();
            if (text == NULL)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        error != NULL ? error :
                                        "geometry failed");
            }
            else
            {
                cJSON *parsed = cJSON_Parse(text);
                free(text);
                if (parsed == NULL)
                {
                    *ok = false;
                    cJSON_AddStringToObject(result, "error",
                                            "geometry serialization failed");
                }
                else
                {
                    _merge_object(result, parsed);
                    cJSON_Delete(parsed);
                }
            }
        }
    }
    else if (strcmp(method, "sim.touch") == 0)
    {
        (void)pthread_mutex_lock(&s_apps_snapshot_lock);
        s_apps_snapshot_valid = false;
        (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
        const cJSON *action = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                  params, "action") : NULL;
        const cJSON *x = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                             params, "x") : NULL;
        const cJSON *y = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                             params, "y") : NULL;
        const char *act = cJSON_GetStringValue(action);
        const bool valid_action = (act != NULL) &&
                                  ((strcmp(act, "down") == 0) ||
                                   (strcmp(act, "move") == 0) ||
                                   (strcmp(act, "up") == 0));
        if (!valid_action || !_number_in_range(x, 0.0, SIM_BSP_H_RES - 1U) ||
                !_number_in_range(y, 0.0, SIM_BSP_V_RES - 1U))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid touch params");
        }
        else
        {
            const bool pressed = (strcmp(act, "down") == 0) ||
                                 (strcmp(act, "move") == 0);
            sim_lv_touch_update((int16_t)(int)x->valuedouble,
                                (int16_t)(int)y->valuedouble, pressed);
        }
    }
    else if (strcmp(method, "sim.key") == 0)
    {
        (void)pthread_mutex_lock(&s_apps_snapshot_lock);
        s_apps_snapshot_valid = false;
        (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
        const cJSON *button = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                  params, "button") : NULL;
        const cJSON *action = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                  params, "action") : NULL;
        const char *btn = cJSON_GetStringValue(button);
        const char *act = cJSON_GetStringValue(action);
        sim_key_t key;
        const bool valid_button = sim_bsp_parse_key(btn, &key);
        const bool valid_action = (act != NULL) &&
                                  ((strcmp(act, "press") == 0) ||
                                   (strcmp(act, "release") == 0) ||
                                   (strcmp(act, "click") == 0));
        *ok = valid_button && valid_action;
        if (*ok)
        {
            if (strcmp(act, "click") == 0)
            {
                (void)sim_bsp_key(key, SIM_KEY_ACTION_PRESS);
                (void)sim_bsp_key(key, SIM_KEY_ACTION_RELEASE);
            }
            else
            {
                (void)sim_bsp_key(key, (strcmp(act, "release") == 0)
                                  ? SIM_KEY_ACTION_RELEASE : SIM_KEY_ACTION_PRESS);
            }
        }
        else
        {
            cJSON_AddStringToObject(result, "error", "invalid key params");
        }
    }
    else if (strcmp(method, "sim.navigate") == 0)
    {
        (void)pthread_mutex_lock(&s_apps_snapshot_lock);
        s_apps_snapshot_valid = false;
        (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
        const cJSON *app = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                               params, "app") : NULL;
        const char *app_id = cJSON_GetStringValue(app);
        if (app_id == NULL)
        {
            *ok = false;
        }
        else
        {
            app_manager_nav_request_t nav =
            {
                .operation = APP_MANAGER_NAV_OP_RUN,
                .app_id = app_id,
                .transition = { .effect = APP_MANAGER_TRANSITION_NONE },
            };
            const cJSON *page = cJSON_GetObjectItemCaseSensitive(
                                    params, "page");
            if (cJSON_IsString(page))
            {
                nav.page_id = page->valuestring;
                nav.operation = APP_MANAGER_NAV_OP_OPEN_PAGE;
            }
            const cJSON *ref = cJSON_GetObjectItemCaseSensitive(
                                   params, "playlist_ref");
            if (cJSON_IsObject(ref))
            {
                music_playlist_arguments_t arguments = {0};
                const cJSON *id = cJSON_GetObjectItemCaseSensitive(ref, "id");
                const cJSON *dirid = cJSON_GetObjectItemCaseSensitive(ref,
                    "dirid");
                const cJSON *tid = cJSON_GetObjectItemCaseSensitive(ref, "tid");
                const cJSON *kind = cJSON_GetObjectItemCaseSensitive(ref,
                    "kind");
                arguments.ref.id = cJSON_IsNumber(id) ?
                                   (uint64_t)id->valuedouble : 0U;
                arguments.ref.dirid = cJSON_IsNumber(dirid) ?
                                      (uint32_t)dirid->valuedouble : 0U;
                arguments.ref.tid = cJSON_IsNumber(tid) ?
                                    (uint32_t)tid->valuedouble : 0U;
                arguments.ref.kind = cJSON_IsNumber(kind) ?
                                     (uint8_t)kind->valuedouble : 0U;
                nav.has_arguments = true;
                nav.arguments.version = APP_MANAGER_TYPED_BLOB_VERSION;
                nav.arguments.type = MUSIC_ARGUMENT_PLAYLIST;
                nav.arguments.size = sizeof(arguments);
                memcpy(nav.arguments.payload, &arguments, sizeof(arguments));
            }
            const esp_err_t res = app_manager_navigate_async(&nav, NULL, NULL);
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(res));
            }
        }
    }
    else if (strcmp(method, "sim.switcher") == 0)
    {
        /* The switcher is normally opened by a physical HOME double-press;
         * the CI harness cannot reproduce that timing reliably, so expose the
         * same gateway system command for deterministic review. */
        const cJSON *get = params != NULL ?
                           cJSON_GetObjectItemCaseSensitive(params, "get") :
                           NULL;
        if (cJSON_IsTrue(get))
        {
            cJSON_AddBoolToObject(result, "visible",
                                  app_manager_task_switcher_is_visible());
            *ok = true;
        }
        else
        {
            const cJSON *action = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "action") :
                                  NULL;
            const char *act = cJSON_GetStringValue(action);
            const bool clear_all = (act != NULL) &&
                                   (strcmp(act, "clear_all") == 0);
            const esp_err_t res = app_manager_navigation_submit_system_op(
                                      clear_all ?
                                      APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_CLEAR_ALL :
                                      APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW,
                                      NULL, NULL);
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
            }
        }
    }
    else if (strcmp(method, "sim.control_center") == 0)
    {
        /* The control center is normally opened by a top-edge pull, whose
         * timing the CI harness cannot reproduce reliably; expose the same
         * gateway system command for deterministic review. */
        const cJSON *get = params != NULL ?
                           cJSON_GetObjectItemCaseSensitive(params, "get") :
                           NULL;
        if (cJSON_IsTrue(get))
        {
            cJSON_AddBoolToObject(result, "visible",
                                  app_manager_control_center_is_visible());
            *ok = true;
        }
        else
        {
            const cJSON *action = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(
                                      params, "action") :
                                  NULL;
            const char *act = cJSON_GetStringValue(action);
            const bool want_show = (act != NULL) && (strcmp(act, "show") == 0);
            const bool want_hide = (act != NULL) && (strcmp(act, "hide") == 0);
            if (!want_show && !want_hide)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error", "invalid action");
            }
            else
            {
                /* Route both actions through the LVGL worker-owned system
                 * command and keep them idempotent: only submit when the
                 * current visibility differs from the requested state. */
                esp_err_t res = ESP_OK;
                if (want_show != app_manager_control_center_is_visible())
                {
                    res = app_manager_navigation_submit_system_op(
                              APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW,
                              NULL, NULL);
                }
                *ok = (res == ESP_OK);
                if (!*ok)
                {
                    cJSON_AddStringToObject(result, "error",
                                            esp_err_to_name(res));
                }
            }
        }
    }
    else if (strcmp(method, "sim.set_time") == 0)
    {
        const cJSON *epoch = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                 params, "epoch") : NULL;
        if (!_number_in_range(epoch, 0.0, (double)INT64_MAX - 1024.0))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid epoch");
        }
        else
        {
            const int64_t epoch_seconds = (int64_t)epoch->valuedouble;
            esp_err_t res = sim_time_set_epoch(epoch_seconds);
            if (res == ESP_OK && cJSON_IsTrue(
                        cJSON_GetObjectItemCaseSensitive(params, "trust_time")))
            {
                time_t native_epoch = (time_t)epoch_seconds;
                struct tm local_time;
                if ((int64_t)native_epoch != epoch_seconds ||
                        localtime_r(&native_epoch, &local_time) == NULL)
                {
                    res = ESP_ERR_INVALID_ARG;
                }
                else
                {
                    res = time_service_set_local(&local_time);
                }
            }
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
            }
            else
            {
                cJSON_AddNumberToObject(
                    result, "time_quality",
                    (double)time_service_get_quality());
            }
        }
    }
    else if (strcmp(method, "sim.set_power") == 0)
    {
        const cJSON *v = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                             params, "voltage") : NULL;
        const cJSON *p = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                             params, "pct") : NULL;
        const cJSON *c = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                             params, "charging") : NULL;
        const cJSON *vbus = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                params, "vbus") : NULL;
        const cJSON *full = cJSON_GetObjectItemCaseSensitive(params, "full");
        const cJSON *available = cJSON_GetObjectItemCaseSensitive(params, "available");
        const cJSON *current = cJSON_GetObjectItemCaseSensitive(params, "current_ma");
        const cJSON *eta = cJSON_GetObjectItemCaseSensitive(params, "eta_minutes");
        const cJSON *mask = cJSON_GetObjectItemCaseSensitive(params, "gauge_mask");
        const unsigned all = (1U << POWER_GAUGE_COUNT) - 1;
        if ((!v && !p && !cJSON_IsFalse(available)) ||
                (v && !_integer_in_range(v, 0, UINT16_MAX)) ||
                (p && !_integer_in_range(p, -1, 100)) ||
                (current && !_integer_in_range(current, INT16_MIN, INT16_MAX)) ||
                (eta && !_integer_in_range(eta, 0, UINT16_MAX - 1)) ||
                (mask && !_integer_in_range(mask, 0, all)) ||
                !_optional_bool(c) || !_optional_bool(vbus) ||
                !_optional_bool(full) || !_optional_bool(available))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid power params");
        }
        else
        {
            const bool charging = cJSON_IsTrue(c);
            const bool supplied = cJSON_IsTrue(vbus);
            const bool charged = cJSON_IsTrue(full);
            const int default_ma = charged ? 0 : charging ? 63 : supplied ? 0 : -86;
            sim_backends_set_power(v ? (uint16_t)v->valueint : 0U, p ? (int8_t)p->valueint : -1,
                                   charging, supplied, charged, !cJSON_IsFalse(available),
                                   current ? (int16_t)current->valueint : (int16_t)default_ma,
                                   eta ? (uint16_t)eta->valueint : charging ? 22U : 36U,
                                   mask ? (unsigned)mask->valueint : all);
        }
    }
    else if (strcmp(method, "sim.set_imu") == 0)
    {
        const cJSON *pitch = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                 params, "pitch") : NULL;
        const cJSON *roll = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                                params, "roll") : NULL;
        if (!_number_in_range(pitch, (double)INT_MIN / 100.0,
                              (double)INT_MAX / 100.0) ||
                !_number_in_range(roll, (double)INT_MIN / 100.0,
                                  (double)INT_MAX / 100.0))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid imu params");
        }
        else
        {
            sim_backends_set_imu((int)(pitch->valuedouble * 100.0),
                                 (int)(roll->valuedouble * 100.0));
        }
    }
#if SIM_MOSAICO
    else if (strcmp(method, "sim.set_compass") == 0)
    {
        const cJSON *mode = cJSON_GetObjectItemCaseSensitive(params, "mode");
        const cJSON *heading = cJSON_GetObjectItemCaseSensitive(params, "heading");
        if (!cJSON_IsString(mode) || (heading && !cJSON_IsNumber(heading)) ||
                !sim_compass_set(mode->valuestring, heading ? heading->valuedouble : 0.0))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid compass params");
        }
    }
#endif
#if defined(MT_PRODUCT_HAS_CAMERA_APP)
    else if (strcmp(method, "sim.camera") == 0)
    {
        const cJSON *mode = params != NULL ?
                            cJSON_GetObjectItemCaseSensitive(params, "mode") : NULL;
        if (mode != NULL && (!cJSON_IsString(mode) ||
                             sim_camera_fake_set_mode(mode->valuestring) != 0))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid camera mode");
        }
        else
        {
            sim_camera_fake_stats_t stats = {0};
            sim_camera_fake_get_stats(&stats);
            cJSON_AddStringToObject(result, "mode", sim_camera_fake_get_mode());
            cJSON_AddBoolToObject(result, "active", stats.active);
            cJSON_AddBoolToObject(result, "borrowed", stats.borrowed);
            cJSON_AddNumberToObject(result, "frames", stats.frames);
            cJSON_AddNumberToObject(result, "session_frames", stats.session_frames);
            cJSON_AddNumberToObject(result, "starts", stats.starts);
            cJSON_AddNumberToObject(result, "stops", stats.stops);
        }
    }
#endif
    else if (strcmp(method, "sim.set_wifi") == 0)
    {
        const cJSON *state = params != NULL ?
                             cJSON_GetObjectItemCaseSensitive(params, "state") : NULL;
        const cJSON *shared = cJSON_GetObjectItemCaseSensitive(params, "phone");
        const bool phone = cJSON_IsTrue(shared);
        const char *value = cJSON_GetStringValue(state);
        const bool valid_state = (value != NULL) &&
                                 ((strcmp(value, "connected") == 0) ||
                                  (strcmp(value, "disconnected") == 0));
        if (!valid_state || (shared && !cJSON_IsBool(shared)))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid wifi state");
        }
        else
        {
            const bool connected = (strcmp(value, "connected") == 0);
            esp_err_t res = ESP_OK;
            if (app_product_config_get()->radio_enabled)
            {
                network_service_set_wifi(connected ? 1U : 0U);
                network_service_set_phone(phone, false);
                const network_status_t network = network_service_get_status();
                network_http_fake_expect(network.route == NETWORK_ROUTE_PHONE, ESP_OK);
                if (network.route == NETWORK_ROUTE_PHONE)
                {
                    res = time_service_set_network_ready(false);
                    const int64_t epoch = sim_time_port_epoch();
                    if (res == ESP_OK && epoch > 0 && epoch <= INT64_MAX / 1000)
                    {
                        res = time_service_set_phone_utc((uint64_t)epoch * 1000U);
                    }
                }
                else if (connected && time_service_get_quality() == TIME_SERVICE_QUALITY_INVALID)
                {
                    /* CI disables SNTP. Give synthetic HTTPS fixtures the
                     * injected wall clock without initiating external I/O. */
                    if (sim_lv_ci_enabled())
                    {
                        struct tm local;
                        res = time_service_get_local(&local);
                        if (res == ESP_OK)
                        {
                            res = time_service_set_local(&local);
                        }
                    }
                    else
                    {
                        res = time_service_set_network_ready(true);
                    }
                }
                if (res == ESP_OK)
                {
                    const bool usable = connected || (phone &&
                                                      time_service_get_quality() != TIME_SERVICE_QUALITY_INVALID);
                    res = weather_service_set_network_ready(usable, network.generation);
                }
            }
            else if (connected || phone)
            {
                res = ESP_ERR_NOT_SUPPORTED;
            }
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
            }
            else
            {
                _add_weather_status(result);
            }
        }
    }
    else if (strcmp(method, "sim.set_bluetooth") == 0)
    {
        device_link_service_status_t status;
        if (device_link_service_get_status(&status) != ESP_OK)
        {
            memset(&status, 0, sizeof(status));
            status.generation = 0U;
        }
        const cJSON *available = cJSON_GetObjectItemCaseSensitive(params, "available");
        const cJSON *enabled = cJSON_GetObjectItemCaseSensitive(params,
            "enabled");
        const cJSON *desired = cJSON_GetObjectItemCaseSensitive(params,
            "desired_enabled");
        const cJSON *transitioning = cJSON_GetObjectItemCaseSensitive(
                                         params, "transitioning");
        const cJSON *policy_error = cJSON_GetObjectItemCaseSensitive(
                                        params, "policy_error");
        const cJSON *bound = cJSON_GetObjectItemCaseSensitive(params, "bound");
        status.repair_needed = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "repair_needed"));
        status.binding_unknown = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "binding_unknown"));
        status.revoke_pending = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "revoke_pending"));
        const cJSON *revoke_error = cJSON_GetObjectItemCaseSensitive(params, "revoke_error");
        status.revoke_error = cJSON_IsNumber(revoke_error) ? revoke_error->valueint : ESP_OK;
        const cJSON *active = cJSON_GetObjectItemCaseSensitive(params, "active");
        const cJSON *connected = cJSON_GetObjectItemCaseSensitive(
                                     params, "client_connected");
        const cJSON *remaining = cJSON_GetObjectItemCaseSensitive(
                                     params, "window_remaining_ms");
        const cJSON *authenticated = cJSON_GetObjectItemCaseSensitive(
                                         params, "authenticated");
        const cJSON *control_ready = cJSON_GetObjectItemCaseSensitive(
                                         params, "control_ready");
        const cJSON *recovery_pending = cJSON_GetObjectItemCaseSensitive(
                                            params, "recovery_pending");
        const cJSON *fast_reconnect = cJSON_GetObjectItemCaseSensitive(
                                          params, "fast_reconnect");
        const cJSON *activity_flags = cJSON_GetObjectItemCaseSensitive(
                                          params, "activity_flags");
        status.available = !cJSON_IsFalse(available);
        status.transitioning = false;
        status.policy_error = ESP_OK;
        if (cJSON_IsBool(enabled))
        {
            status.enabled = cJSON_IsTrue(enabled);
        }
        status.desired_enabled = status.enabled;
        if (cJSON_IsBool(desired))
        {
            status.desired_enabled = cJSON_IsTrue(desired);
        }
        if (cJSON_IsBool(transitioning))
        {
            status.transitioning = cJSON_IsTrue(transitioning);
        }
        if (cJSON_IsNumber(policy_error))
        {
            status.policy_error = (int32_t)policy_error->valuedouble;
        }
        if (cJSON_IsBool(bound))
        {
            status.bound = cJSON_IsTrue(bound);
        }
        if (cJSON_IsBool(active))
        {
            status.active = cJSON_IsTrue(active);
        }
        if (cJSON_IsBool(connected))
        {
            status.client_connected = cJSON_IsTrue(connected);
        }
        if (cJSON_IsNumber(remaining))
        {
            status.window_remaining_ms = (uint32_t)remaining->valuedouble;
        }
        status.enabled = status.available && status.enabled;
        status.client_connected = status.enabled && status.client_connected;
        status.active = status.enabled && status.active;
        const bool bound_link = status.client_connected && status.bound &&
                                !status.binding_unknown && !status.revoke_pending;
        /* Legacy scenarios inject a fully usable bound ACL in one step. */
        status.recovery_pending = bound_link && !status.active &&
                                  (cJSON_IsBool(recovery_pending) ? cJSON_IsTrue(recovery_pending) :
                                   status.recovery_pending && !cJSON_IsTrue(connected) && !cJSON_IsTrue(authenticated));
        status.authenticated = bound_link && !status.recovery_pending &&
                               (cJSON_IsBool(authenticated) ? cJSON_IsTrue(authenticated) :
                                cJSON_IsTrue(connected) || status.authenticated);
        status.control_ready = status.authenticated &&
                               (cJSON_IsBool(control_ready) ? cJSON_IsTrue(control_ready) :
                                cJSON_IsTrue(connected) || status.control_ready);
        status.activity_flags = !status.authenticated ? 0U :
                                (cJSON_IsNumber(activity_flags) ? (activity_flags->valueint & 0x0F) :
                                 status.activity_flags);
        status.fast_reconnect = status.enabled && status.bound && !status.client_connected &&
                                !status.active && !status.revoke_pending && !status.binding_unknown &&
                                (cJSON_IsBool(fast_reconnect) ? cJSON_IsTrue(fast_reconnect) :
                                 status.fast_reconnect && !cJSON_IsBool(connected));
        status.state = status.client_connected ? DEVICE_LINK_SERVICE_STATE_CONNECTED :
                       status.active ? DEVICE_LINK_SERVICE_STATE_WINDOW :
                       status.enabled ? DEVICE_LINK_SERVICE_STATE_ADVERTISING :
                       DEVICE_LINK_SERVICE_STATE_DISABLED;
        status.pending_confirmation = false;
        status.confirmation_token = 0U;
        status.generation = status.generation + 1U;
        *ok = (host_device_link_service_publish_status(&status) == ESP_OK);
#if defined(MT_PRODUCT_HAS_BT_HEADSET)
        const cJSON *headset = cJSON_GetObjectItemCaseSensitive(params, "headset");
        if (*ok && cJSON_IsString(headset))
        {
            *ok = host_bt_headset_set(headset->valuestring);
        }
#endif
    }
    else if (strcmp(method, "sim.offer_pairing") == 0)
    {
        const cJSON *token = cJSON_GetObjectItemCaseSensitive(params, "token");
        const cJSON *passkey = cJSON_GetObjectItemCaseSensitive(params,
            "passkey");
        const device_link_confirmation_token_t use_token =
            cJSON_IsNumber(token) ? (device_link_confirmation_token_t)
            token->valuedouble : 0x1234U;
        const uint32_t use_passkey = cJSON_IsNumber(passkey) ?
                                     (uint32_t)passkey->valuedouble : 482913U;
        *ok = (host_device_link_service_offer_numeric_comparison(use_token,
            use_passkey) == ESP_OK);
    }
    else if (strcmp(method, "sim.set_wifi_profile") == 0)
    {
        /* Persist one saved network through the production manager API so UI
         * review can exercise the multi-profile list without BLE provisioning. */
        const cJSON *ssid = params != NULL ?
                            cJSON_GetObjectItemCaseSensitive(params, "ssid") : NULL;
        const char *ssid_text = cJSON_GetStringValue(ssid);
        const cJSON *password = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params,
                                    "password") : NULL;
        const char *password_text = cJSON_GetStringValue(password);
        if (ssid_text == NULL || strlen(ssid_text) == 0U ||
                strlen(ssid_text) > CONNECTIVITY_MANAGER_SSID_MAX_BYTES)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid ssid");
        }
        else
        {
            const connectivity_manager_credentials_t credentials =
            {
                .ssid = ssid_text,
                .ssid_length = strlen(ssid_text),
                .password = password_text != NULL ? password_text : "",
                .password_length = password_text != NULL ?
                strlen(password_text) : 0U,
                .security = password_text != NULL ?
                CONNECTIVITY_MANAGER_SECURITY_PERSONAL :
                CONNECTIVITY_MANAGER_SECURITY_OPEN,
            };
            connectivity_manager_operation_id_t operation = 0U;
            const esp_err_t save_result =
                connectivity_manager_request_save_profile(&credentials,
                    &operation);
            if (save_result != ESP_OK)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(save_result));
            }
            else
            {
                cJSON_AddNumberToObject(result, "operation", (double)operation);
            }
        }
    }
    else if (strcmp(method, "sim.start_wifi_sweep") == 0)
    {
        /* Drive the real fallback path so UI review can observe a sweep: the
         * connect request is issued through the production manager and the
         * executor is left attempting it, which is the state a device reports
         * while it walks the saved list. Nothing is fabricated. */
        const cJSON *ssid = params != NULL ?
                            cJSON_GetObjectItemCaseSensitive(params, "ssid") : NULL;
        const char *ssid_text = cJSON_GetStringValue(ssid);
        connectivity_manager_operation_id_t operation = 0U;
        esp_err_t sweep_result;

        if (ssid_text != NULL && strlen(ssid_text) > 0U &&
                strlen(ssid_text) <= CONNECTIVITY_MANAGER_SSID_MAX_BYTES)
        {
            sweep_result = connectivity_manager_request_connect_network(
                               ssid_text, strlen(ssid_text), &operation);
        }
        else
        {
            sweep_result = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params, "power_on")) ?
                           connectivity_manager_request_wifi_power_on(&operation) :
                           connectivity_manager_request_wifi_enable(&operation);
        }
        if (sweep_result != ESP_OK)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error",
                                    esp_err_to_name(sweep_result));
        }
        else
        {
            cJSON_AddNumberToObject(result, "operation", (double)operation);
        }
    }
    else if (strcmp(method, "sim.complete_wifi_connection") == 0)
    {
        const char *ssid = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(params, "ssid"));
        bool associated = false;
        bool address_sent = false;
        bool connected = false;
        for (unsigned attempt = 0U; ssid != NULL && attempt < 300U; ++attempt)
        {
            wifi_service_status_snapshot_t radio;
            connectivity_manager_status_snapshot_t status;
            if (wifi_service_get_status(&radio) == ESP_OK && strcmp(radio.ssid, ssid) == 0)
            {
                wifi_service_port_event_t event = {.epoch = host_wifi_port_epoch()};
                if (!associated && radio.state == WIFI_SERVICE_STATE_CONNECTING)
                {
                    event.type = WIFI_SERVICE_PORT_EVENT_STA_CONNECTED;
                    associated = wifi_service_port_submit_event(&event) == ESP_OK;
                }
                else if (!address_sent && radio.state == WIFI_SERVICE_STATE_WAITING_IP)
                {
                    event.type = WIFI_SERVICE_PORT_EVENT_GOT_IP;
                    event.ipv4_address = UINT32_C(0x0100000a);
                    address_sent = wifi_service_port_submit_event(&event) == ESP_OK;
                }
            }
            if (address_sent && connectivity_manager_get_status(&status) == ESP_OK &&
                    status.state == CONNECTIVITY_MANAGER_STATE_IP_READY &&
                    strcmp(status.connected_ssid, ssid) == 0)
            {
                connected = true;
                break;
            }
            usleep(10000U);
        }
        if (!connected)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "Wi-Fi connection did not reach IP_READY");
        }
    }
    else if (strcmp(method, "sim.set_wifi_scan") == 0)
    {
        const cJSON *records = cJSON_GetObjectItemCaseSensitive(params,
            "records");
        wifi_service_port_scan_record_t port_records[WIFI_SERVICE_MAX_SCAN_RECORDS];
        size_t count = 0U;
        bool valid = cJSON_IsArray(records);
        if (valid)
        {
            const cJSON *item = NULL;
            cJSON_ArrayForEach(item, records)
            {
                if (count >= WIFI_SERVICE_MAX_SCAN_RECORDS)
                {
                    valid = false;
                    break;
                }
                const cJSON *ssid = cJSON_GetObjectItemCaseSensitive(item,
                    "ssid");
                const char *text = cJSON_GetStringValue(ssid);
                if (text == NULL)
                {
                    valid = false;
                    break;
                }
                memset(&port_records[count], 0, sizeof(port_records[count]));
                size_t length = strlen(text);
                if (length > WIFI_SERVICE_SSID_MAX_BYTES)
                {
                    length = WIFI_SERVICE_SSID_MAX_BYTES;
                }
                memcpy(port_records[count].ssid, text, length);
                port_records[count].ssid_length = (uint8_t)length;
                const cJSON *rssi = cJSON_GetObjectItemCaseSensitive(item,
                    "rssi");
                port_records[count].rssi = cJSON_IsNumber(rssi) ?
                                           (int8_t)rssi->valuedouble : (int8_t) -55;
                const cJSON *channel = cJSON_GetObjectItemCaseSensitive(item,
                    "channel");
                port_records[count].channel = cJSON_IsNumber(channel) ?
                                              (uint8_t)channel->valuedouble : 6U;
                const cJSON *security = cJSON_GetObjectItemCaseSensitive(item,
                    "security");
                const char *sec = cJSON_GetStringValue(security);
                port_records[count].security =
                    (sec != NULL && strcmp(sec, "open") == 0) ?
                    WIFI_SERVICE_SECURITY_OPEN : WIFI_SERVICE_SECURITY_PERSONAL;
                ++count;
            }
        }
        if (valid && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params,
                "request")))
        {
            connectivity_manager_operation_id_t op = 0U;
            const esp_err_t request_result =
                connectivity_manager_request_scan(&op);
            if (request_result != ESP_OK)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(request_result));
                valid = false;
            }
        }
        if (valid)
        {
            host_wifi_port_set_scan_records(port_records, count,
                                            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(
                                                    params, "truncated")));
            const cJSON *trigger = cJSON_GetObjectItemCaseSensitive(params,
                "trigger");
            esp_err_t scan_result = ESP_OK;
            if (cJSON_IsTrue(trigger))
            {
                const cJSON *status = cJSON_GetObjectItemCaseSensitive(params,
                    "status");
                if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(params,
                        "wait_scan")))
                {
                    /* The connectivity worker picks the request up on its own
                     * cadence; keep delivering SCAN_DONE while a port scan
                     * owns the radio so the completion cannot race ahead of
                     * or miss the window. */
                    bool owned_seen = false;
                    for (int attempt = 0; attempt < 600; ++attempt)
                    {
                        if (host_wifi_port_scan_owned())
                        {
                            owned_seen = true;
                            (void)host_wifi_port_complete_scan(
                                cJSON_IsNumber(status) ?
                                (int32_t)status->valuedouble : 0);
                        }
                        else if (owned_seen)
                        {
                            break;
                        }
                        usleep(50000U);
                    }
                }
                else
                {
                    scan_result = host_wifi_port_complete_scan(
                                      cJSON_IsNumber(status) ?
                                      (int32_t)status->valuedouble : 0);
                }
            }
            cJSON_AddNumberToObject(result, "scan_owned",
                                    (double)host_wifi_port_scan_owned());
            cJSON_AddNumberToObject(result, "scan_id",
                                    (double)host_wifi_port_scan_id());
            cJSON_AddNumberToObject(result, "epoch",
                                    (double)host_wifi_port_epoch());
            if (scan_result != ESP_OK)
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(scan_result));
            }
            else if (cJSON_IsTrue(trigger))
            {
                /* Confirm the manager actually consumed the completion and
                 * cached the records before replying, so callers never race
                 * the publish cadence. */
                connectivity_manager_scan_snapshot_t done;
                bool settled = false;
                for (int attempt = 0; attempt < 200 && !settled; ++attempt)
                {
                    usleep(50000U);
                    if (connectivity_manager_get_scan_snapshot(&done) ==
                            ESP_OK && !done.running)
                    {
                        settled = true;
                    }
                }
                cJSON_AddNumberToObject(result, "settled_records",
                                        settled ?
                                        (double)done.record_count : -1.0);
            }
            else
            {
                *ok = true;
            }
        }
        else
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid scan records");
        }
    }
    else if (strcmp(method, "sim.connectivity") == 0)
    {
        connectivity_manager_status_snapshot_t status;
        connectivity_manager_scan_snapshot_t scan;
        memset(&status, 0, sizeof(status));
        memset(&scan, 0, sizeof(scan));
        const esp_err_t status_result = connectivity_manager_get_status(
                                            &status);
        const esp_err_t scan_result = connectivity_manager_get_scan_snapshot(
                                          &scan);
        if (status_result != ESP_OK || scan_result != ESP_OK)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "no snapshot");
        }
        else
        {
            cJSON_AddNumberToObject(result, "state", (double)status.state);
            cJSON_AddNumberToObject(result, "failure",
                                    (double)status.failure);
            cJSON_AddNumberToObject(result, "last_error",
                                    (double)status.last_error);
            cJSON_AddBoolToObject(result, "available", status.available);
            cJSON_AddBoolToObject(result, "radio_available",
                                  status.radio_available);
            cJSON_AddBoolToObject(result, "saved_profile",
                                  status.saved_profile);
            cJSON_AddBoolToObject(result, "wifi_enabled",
                                  status.wifi_enabled);
            cJSON_AddBoolToObject(result, "manual_hold", status.manual_hold);
            cJSON_AddNumberToObject(result, "profile_count",
                                    (double)status.profile_count);
            /* Fallback cursor: which saved network the sweep is on, and how many
             * it will visit. UINT8_MAX with total 0 means no sweep runs. */
            cJSON_AddNumberToObject(result, "attempt_index",
                                    (double)status.attempt_index);
            cJSON_AddNumberToObject(result, "attempt_ordinal",
                                    (double)status.attempt_ordinal);
            cJSON_AddNumberToObject(result, "attempt_total",
                                    (double)status.attempt_total);
            cJSON_AddNumberToObject(result, "scan_state_running",
                                    (double)scan.running);
            cJSON_AddNumberToObject(result, "scan_records",
                                    (double)scan.record_count);
            cJSON_AddNumberToObject(result, "scan_error",
                                    (double)scan.last_error);
            wifi_service_status_snapshot_t wifi_status;
            wifi_service_scan_snapshot_t wifi_scan;
            memset(&wifi_status, 0, sizeof(wifi_status));
            memset(&wifi_scan, 0, sizeof(wifi_scan));
            cJSON_AddBoolToObject(result, "wifi_available",
                                  wifi_service_is_available());
            if (wifi_service_get_status(&wifi_status) == ESP_OK)
            {
                cJSON_AddNumberToObject(result, "wifi_state",
                                        (double)wifi_status.state);
                cJSON_AddNumberToObject(result, "wifi_error",
                                        (double)wifi_status.last_error);
                cJSON_AddBoolToObject(result, "wifi_ready",
                                      wifi_status.available);
                cJSON_AddBoolToObject(result, "wifi_desired",
                                      wifi_status.desired_connected);
            }
            if (wifi_service_get_scan_snapshot(&wifi_scan) == ESP_OK)
            {
                cJSON_AddNumberToObject(result, "wifi_scan_state",
                                        (double)wifi_scan.state);
                cJSON_AddNumberToObject(result, "wifi_scan_records",
                                        (double)wifi_scan.record_count);
                cJSON_AddNumberToObject(result, "wifi_scan_error",
                                        (double)wifi_scan.last_error);
            }
        }
    }
    else if (strcmp(method, "sim.sd") == 0)
    {
        const cJSON *action = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(params,
                                  "action") : NULL;
        const char *verb = cJSON_GetStringValue(action);
        if (verb != NULL && strcmp(verb, "mount") == 0)
        {
            const esp_err_t mount_result = _sim_storage_action(
                                               FILE_SERVICE_STORAGE_MOUNT);
            *ok = mount_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", "mount failed");
                cJSON_AddNumberToObject(result, "err", (double)mount_result);
            }
        }
        else if (verb != NULL && strcmp(verb, "umount") == 0)
        {
            const esp_err_t unmount_result = _sim_storage_action(
                                                 FILE_SERVICE_STORAGE_UNMOUNT);
            /* The medium stays where it is; only the service releases it. */
            *ok = unmount_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", "umount failed");
            }
        }
        else if (verb != NULL && strcmp(verb, "format") == 0)
        {
            /* Mosaico initialization goes through the Settings confirmation. */
            const esp_err_t format_result = MT_PRODUCT_INTERNAL_STORAGE ?
                                            ESP_ERR_NOT_SUPPORTED :
                                            _sim_storage_action(FILE_SERVICE_STORAGE_FORMAT);
            *ok = format_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", "format failed");
                cJSON_AddNumberToObject(result, "err", (double)format_result);
            }
        }
        else if (verb != NULL && strcmp(verb, "fail_mount") == 0)
        {
            const cJSON *fail = cJSON_GetObjectItemCaseSensitive(params,
                "fail");
            host_sd_set_mount_failure(cJSON_IsBool(fail) &&
                                      cJSON_IsTrue(fail));
            *ok = true;
        }
        else if (verb != NULL && strcmp(verb, "fail_format") == 0)
        {
            const cJSON *fail = cJSON_GetObjectItemCaseSensitive(params,
                "fail");
            host_sd_set_format_failure(cJSON_IsBool(fail) &&
                                       cJSON_IsTrue(fail));
            *ok = true;
        }
        else if (verb != NULL && strcmp(verb, "fail_space") == 0)
        {
            const cJSON *fail = cJSON_GetObjectItemCaseSensitive(params, "fail");
            host_sd_set_space_failure(cJSON_IsTrue(fail));
            *ok = true;
        }
        else if (verb != NULL && strcmp(verb, "fault") == 0)
        {
            /* A single report is a transient the service now tolerates, so a
             * scenario that wants the confirmed state must ask for the count
             * it needs instead of relying on call juxtaposition. */
            const cJSON *count = cJSON_GetObjectItemCaseSensitive(params,
                "count");
            const int reports = cJSON_IsNumber(count) ? (int)count->valuedouble :
                                1;
            *ok = reports > 0;
            for (int report = 0; *ok && report < reports; ++report)
            {
                sd_storage_service_usage_t usage = {0};
                const esp_err_t acquired = sd_storage_service_usage_acquire(
                                               SD_STORAGE_SERVICE_USAGE_ACCESS, &usage);
                *ok = acquired == ESP_OK;
                if (*ok)
                {
                    (void)sd_storage_service_usage_report_fault(&usage, ESP_FAIL);
                    (void)sd_storage_service_usage_release(&usage);
                }
            }
        }
        else if (verb != NULL && strcmp(verb, "album") == 0)
        {
            *ok = _sim_album_fixture() == ESP_OK;
        }
        else if (verb != NULL && strcmp(verb, "fixture") == 0)
        {
            *ok = _sim_storage_fixture() == ESP_OK;
        }
        else if (verb != NULL && strcmp(verb, "record") == 0)
        {
            /* Drive the real recorder worker so lease/busy behaviour can be
             * asserted without the touch UI. */
            const cJSON *start = cJSON_GetObjectItemCaseSensitive(params,
                "start");
            const cJSON *stop = cJSON_GetObjectItemCaseSensitive(params,
                "stop");
            esp_err_t result_rec = ESP_ERR_INVALID_STATE;
            if (cJSON_IsBool(start) && cJSON_IsTrue(start))
            {
                result_rec = recorder_service_start();
            }
            else if (cJSON_IsBool(stop) && cJSON_IsTrue(stop))
            {
                result_rec = recorder_service_stop();
            }
            recorder_service_snapshot_t snap;
            memset(&snap, 0, sizeof(snap));
            (void)recorder_service_get_snapshot(&snap);
            cJSON_AddNumberToObject(result, "err", (double)result_rec);
            cJSON_AddNumberToObject(result, "state", (double)snap.state);
            cJSON_AddBoolToObject(result, "storage_ready", snap.storage_ready);
            *ok = result_rec == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(result_rec));
            }
        }
        else if (verb != NULL && strcmp(verb, "files") == 0)
        {
            file_service_snapshot_t snapshot;
            const esp_err_t snap_result = file_service_get_snapshot(&snapshot);
            cJSON_AddNumberToObject(result, "snap", (double)snap_result);
            cJSON_AddNumberToObject(result, "volume",
                                    (double)snapshot.volume);
            cJSON_AddBoolToObject(result, "space_valid",
                                  snapshot.space.valid);
            cJSON_AddNumberToObject(result, "space_total",
                                    (double)snapshot.space.total_bytes);
            cJSON_AddNumberToObject(result, "space_free",
                                    (double)snapshot.space.free_bytes);
            cJSON_AddNumberToObject(result, "space_error",
                                    (double)snapshot.space.last_error);
            cJSON_AddNumberToObject(result, "revision",
                                    (double)snapshot.revision);
            cJSON_AddBoolToObject(result, "busy", snapshot.busy);
            cJSON_AddNumberToObject(result, "generation", snapshot.generation);
            cJSON_AddBoolToObject(result, "faulted", snapshot.faulted);
            cJSON_AddNumberToObject(result, "pending", snapshot.pending_requests);
            cJSON_AddNumberToObject(result, "space_error_count",
                                    (double)host_sd_space_error_count());
            *ok = snap_result == ESP_OK;
        }
        else if (verb != NULL && strcmp(verb, "write") == 0)
        {
            const cJSON *name = cJSON_GetObjectItemCaseSensitive(params,
                "name");
            const cJSON *seconds = cJSON_GetObjectItemCaseSensitive(params,
                "seconds");
            esp_err_t result_sd = ESP_ERR_INVALID_ARG;
            sd_storage_service_usage_t usage = {0};
            if (cJSON_IsString(name) && cJSON_IsNumber(seconds) &&
                    seconds->valuedouble >= 0.0 && seconds->valuedouble <= 3600.0)
            {
                result_sd = sd_storage_service_usage_acquire(
                                SD_STORAGE_SERVICE_USAGE_MAINTENANCE, &usage);
                if (result_sd == ESP_OK)
                {
                    result_sd = host_sd_write_wav(name->valuestring,
                                                  (uint32_t)seconds->valuedouble);
                    if (result_sd == ESP_OK)
                    {
                        result_sd = sd_storage_service_note_content_change(&usage);
                    }
                    (void)sd_storage_service_usage_release(&usage);
                }
            }
            *ok = result_sd == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(result_sd));
            }
        }
        else if (verb != NULL && strcmp(verb, "svc") == 0)
        {
            recorder_service_snapshot_t snap;
            recorder_service_file_t files[RECORDER_SERVICE_MAX_FILES];
            size_t count = 0U;
            memset(&snap, 0, sizeof(snap));
            const esp_err_t snap_result = recorder_service_get_snapshot(&snap);
            const esp_err_t list_result = recorder_service_list(files,
                RECORDER_SERVICE_MAX_FILES, &count);
            cJSON_AddNumberToObject(result, "snap", (double)snap_result);
            cJSON_AddNumberToObject(result, "list", (double)list_result);
            cJSON_AddNumberToObject(result, "generation",
                                    (double)snap.generation);
            cJSON_AddNumberToObject(result, "state", (double)snap.state);
            cJSON_AddNumberToObject(result, "svc_files", (double)count);
            cJSON_AddNumberToObject(result, "operation_id", snap.operation_id);
            cJSON_AddBoolToObject(result, "operation_pending", snap.operation_pending);
            cJSON_AddNumberToObject(result, "last_error", snap.last_error);
            cJSON_AddNumberToObject(result, "storage_generation", snap.storage_generation);
            cJSON_AddNumberToObject(result, "content_revision", snap.content_revision);
            cJSON_AddNumberToObject(result, "index_generation", snap.index_generation);
            cJSON_AddNumberToObject(result, "index_revision", snap.index_revision);
            cJSON_AddBoolToObject(result, "index_valid", snap.index_valid);
            cJSON *targets = cJSON_AddArrayToObject(result, "files");
            for (size_t index = 0U; index < count && targets != NULL; ++index)
            {
                cJSON_AddItemToArray(targets, cJSON_CreateString(files[index].target.name));
            }
            *ok = true;
        }
        else if (verb != NULL && strcmp(verb, "clear") == 0)
        {
            sd_storage_service_usage_t usage = {0};
            const esp_err_t acquired = sd_storage_service_usage_acquire(
                                           SD_STORAGE_SERVICE_USAGE_MAINTENANCE, &usage);
            *ok = acquired == ESP_OK;
            if (*ok)
            {
                cJSON_AddNumberToObject(result, "removed", (double)host_sd_clear_recordings());
                (void)sd_storage_service_note_content_change(&usage);
                (void)sd_storage_service_usage_release(&usage);
            }
        }
        else if (verb != NULL && strcmp(verb, "list") == 0)
        {
            static char listed[24][SIM_SD_NAME_MAX];
            size_t listed_count = host_sd_list_recordings(listed, 24U);
            cJSON *files = cJSON_AddArrayToObject(result, "files");
            cJSON_AddBoolToObject(result, "mounted",
                                  host_sd_is_mounted());
            for (size_t index = 0U; index < listed_count &&
                    files != NULL; ++index)
            {
                cJSON_AddItemToArray(files, cJSON_CreateString(listed[index]));
            }
        }
        else
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid sd action");
        }
    }
    else if (strcmp(method, "sim.nvs") == 0)
    {
        const cJSON *action = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(params,
                                  "action") : NULL;
        const cJSON *key = params != NULL ?
                           cJSON_GetObjectItemCaseSensitive(params,
                               "key") : NULL;
        const char *verb = cJSON_GetStringValue(action);
        const char *text = cJSON_GetStringValue(key);
        if (verb != NULL && text != NULL && strcmp(verb, "set") == 0)
        {
            const cJSON *value = cJSON_GetObjectItemCaseSensitive(params,
                "value");
            *ok = cJSON_IsString(value) &&
                  nv_storage_set_str(text, value->valuestring) == ESP_OK;
        }
        else if (verb != NULL && text != NULL &&
                 strcmp(verb, "set_u8") == 0)
        {
            const cJSON *value = cJSON_GetObjectItemCaseSensitive(params,
                "value");
            *ok = cJSON_IsNumber(value) && value->valueint >= 0 &&
                  value->valueint <= UINT8_MAX &&
                  nv_storage_set_u8(text, (uint8_t)value->valueint) == ESP_OK;
        }
        else if (verb != NULL && text != NULL &&
                 strcmp(verb, "get") == 0)
        {
            char stored[128];
            size_t size = sizeof(stored);
            if (nv_storage_get_str(text, stored, &size) == ESP_OK)
            {
                cJSON_AddStringToObject(result, "value", stored);
            }
            else
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error", "nvs key missing");
            }
        }
        else if (verb != NULL && text != NULL &&
                 strcmp(verb, "get_u8") == 0)
        {
            uint8_t stored = 0U;
            if (nv_storage_get_u8(text, &stored) == ESP_OK)
            {
                cJSON_AddNumberToObject(result, "value", (double)stored);
            }
            else
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error", "nvs key missing");
            }
        }
        else if (verb != NULL && text != NULL &&
                 strcmp(verb, "erase") == 0)
        {
            *ok = nv_storage_erase_key(text) == ESP_OK;
        }
        else
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid nvs params");
        }
    }
    else if (strcmp(method, "sim.music") == 0)
    {
        const cJSON *action = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(params,
                                  "action") : NULL;
        const char *verb = cJSON_GetStringValue(action);
        if (verb == NULL)
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid music action");
        }
        else if (strcmp(verb, "fixture") == 0)
        {
#ifdef SIM_MUSIC_REAL
            *ok = false;
            cJSON_AddStringToObject(result, "error",
                                    esp_err_to_name(ESP_ERR_NOT_SUPPORTED));
#else
            const cJSON *name = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params,
                                    "name") : NULL;
            const char *fixture_name = cJSON_GetStringValue(name);
            sim_music_fixture_status_t fixture_status;
            const esp_err_t fixture_result =
                fixture_name != NULL ?
                host_music_service_set_fixture(fixture_name) :
                ESP_ERR_INVALID_ARG;
            *ok = fixture_result == ESP_OK &&
                  host_music_service_get_fixture_status(
                      &fixture_status) == ESP_OK;
            if (*ok)
            {
                cJSON_AddStringToObject(result, "fixture",
                                        fixture_status.fixture);
                cJSON_AddNumberToObject(result, "generation",
                                        (double)fixture_status.generation);
                cJSON_AddNumberToObject(result, "state",
                                        (double)fixture_status.state);
                cJSON_AddNumberToObject(result, "failure",
                                        (double)fixture_status.failure);
                cJSON_AddNumberToObject(result, "player_state",
                                        (double)fixture_status.player_state);
                cJSON_AddNumberToObject(result, "home_count",
                                        (double)fixture_status.home_count);
                cJSON_AddNumberToObject(result, "playlist_count",
                                        (double)fixture_status.playlist_count);
                cJSON_AddNumberToObject(result, "lyric_lines",
                                        (double)fixture_status.lyric_lines);
                cJSON_AddBoolToObject(result, "qr_available",
                                      fixture_status.qr_available);
            }
            else
            {
                cJSON_AddStringToObject(result, "error",
                                        fixture_name == NULL ?
                                        esp_err_to_name(
                                            ESP_ERR_INVALID_ARG) :
                                        esp_err_to_name(fixture_result));
            }
#endif
        }
        else if (strcmp(verb, "status") == 0)
        {
            music_service_status_t status;
            music_player_status_t player;
            memset(&status, 0, sizeof(status));
            memset(&player, 0, sizeof(player));
            const esp_err_t status_result = music_service_get_status(&status);
            const esp_err_t player_result =
                music_service_get_player_status(&player);
            *ok = status_result == ESP_OK && player_result == ESP_OK;
            if (*ok)
            {
                cJSON_AddNumberToObject(result, "state", (double)status.state);
                cJSON_AddNumberToObject(result, "failure",
                                        (double)status.failure);
                cJSON_AddBoolToObject(result, "logged_in", status.logged_in);
                cJSON_AddBoolToObject(result, "qr_available",
                                      status.qr_available);
                cJSON_AddBoolToObject(result, "network_ready",
                                      status.network_ready);
                cJSON_AddBoolToObject(result, "time_ready",
                                      status.time_ready);
                cJSON_AddNumberToObject(result, "login_type",
                                        (double)status.login_type);
                cJSON_AddStringToObject(result, "qr_status",
                                        status.qr_status);
                cJSON_AddStringToObject(result, "user_id", status.user_id);
                cJSON_AddStringToObject(result, "user_name",
                                        status.user_name);
                cJSON_AddStringToObject(result, "user_avatar",
                                        status.user_avatar);
                cJSON_AddNumberToObject(result, "player_state",
                                        (double)player.state);
                cJSON_AddNumberToObject(result, "player_failure",
                                        (double)player.failure);
                cJSON_AddNumberToObject(result, "position_ms",
                                        (double)player.position_ms);
                cJSON_AddNumberToObject(result, "duration_ms",
                                        (double)player.duration_ms);
                cJSON_AddStringToObject(result, "title", player.title);
                cJSON_AddStringToObject(result, "artist", player.artist);
                cJSON_AddStringToObject(result, "songmid", player.songmid);
            }
            else
            {
                cJSON_AddStringToObject(result, "error",
                                        "music service unavailable");
            }
        }
        else if (strcmp(verb, "login") == 0)
        {
            const cJSON *type = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params,
                                    "type") : NULL;
            const char *type_text = cJSON_GetStringValue(type);
            const music_login_type_t login_type =
                (type_text != NULL && strcmp(type_text, "qq") == 0) ?
                MUSIC_LOGIN_TYPE_QQ : MUSIC_LOGIN_TYPE_WECHAT;
            const esp_err_t music_result = music_service_login_begin(
                                               login_type);
            *ok = music_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
        else if (strcmp(verb, "cancel_login") == 0)
        {
            const esp_err_t music_result = music_service_login_cancel();
            *ok = music_result == ESP_OK;
        }
#ifndef SIM_MUSIC_REAL
        else if (strcmp(verb, "scan") == 0)
        {
            const esp_err_t music_result = host_music_service_login_scan();
            *ok = music_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
        else if (strcmp(verb, "confirm") == 0)
        {
            const esp_err_t music_result = host_music_service_login_confirm();
            *ok = music_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
#endif
        else if (strcmp(verb, "logout") == 0)
        {
            const esp_err_t music_result = music_service_logout();
            *ok = music_result == ESP_OK;
        }
        else if (strcmp(verb, "refresh") == 0)
        {
            const esp_err_t music_result = music_service_refresh_home(true);
            *ok = music_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
        else if (strcmp(verb, "qr_save") == 0)
        {
            const cJSON *path = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params,
                                    "path") : NULL;
            const char *path_text = cJSON_GetStringValue(path);
            char default_path[320];
            (void)snprintf(default_path, sizeof(default_path), "%s/music_qr.png",
                           s_out_dir);
            const char *output = path_text != NULL ? path_text : default_path;
            *ok = false;
#ifdef SIM_MUSIC_REAL
            music_service_lock();
            const music_image_t *image = s_music.login_qr;
            if (image != NULL)
            {
                *ok = sim_png_save_rgb565(output,
                                          (const uint16_t *)image->pixels,
                                          image->width, image->height, 3) == 0;
            }
            else
            {
                *ok = sim_png_save_frame(output, 1) == 0;
            }
            music_service_unlock();
            if (*ok)
            {
                cJSON_AddStringToObject(result, "path", output);
            }
#else
            const music_image_t *image = NULL;
            const esp_err_t music_result =
                music_service_login_qr_acquire(&image);
            *ok = music_result == ESP_OK && image != NULL;
            if (*ok)
            {
                *ok = sim_png_save_rgb565(output,
                                          (const uint16_t *)image->pixels,
                                          image->width, image->height, 3) == 0;
                cJSON_AddStringToObject(result, "path", output);
                music_service_login_qr_release(image);
            }
#endif
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", "QR image unavailable");
            }
        }
        else if (strcmp(verb, "play_pause") == 0)
        {
            const esp_err_t music_result = music_service_play_pause();
            *ok = music_result == ESP_OK;
        }
        else if (strcmp(verb, "next") == 0)
        {
            const esp_err_t music_result = music_service_next();
            *ok = music_result == ESP_OK;
        }
        else if (strcmp(verb, "prev") == 0)
        {
            const esp_err_t music_result = music_service_prev();
            *ok = music_result == ESP_OK;
        }
        else if (strcmp(verb, "stop") == 0)
        {
            const esp_err_t music_result = music_service_stop();
            *ok = music_result == ESP_OK;
        }
        else if (strcmp(verb, "set_mode") == 0)
        {
            const cJSON *mode = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params,
                                    "mode") : NULL;
            const esp_err_t music_result = cJSON_IsNumber(mode) ?
                                           music_service_set_mode(
                                               (music_play_mode_t)mode->valueint) :
                                           ESP_ERR_INVALID_ARG;
            *ok = music_result == ESP_OK;
        }
#ifdef SIM_MUSIC_REAL
        else if (strcmp(verb, "play_url") == 0)
        {
            const cJSON *url = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(params,
                                   "url") : NULL;
            const cJSON *duration = params != NULL ?
                                    cJSON_GetObjectItemCaseSensitive(params,
                                        "duration_ms") : NULL;
            const char *url_text = cJSON_GetStringValue(url);
            const esp_err_t music_result = url_text != NULL ?
                                           music_stream_play(url_text,
                                               cJSON_IsNumber(duration) ?
                                               (uint32_t)duration->valuedouble : 0U,
                                               ++s_sim_stream_generation) :
                                           ESP_ERR_INVALID_ARG;
            *ok = music_result == ESP_OK;
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
        else if (strcmp(verb, "stream_status") == 0)
        {
            music_stream_status_t stream_status;
            memset(&stream_status, 0, sizeof(stream_status));
            const esp_err_t music_result =
                music_stream_get_status(&stream_status);
            *ok = music_result == ESP_OK;
            if (*ok)
            {
                cJSON_AddNumberToObject(result, "state",
                                        (double)stream_status.state);
                cJSON_AddNumberToObject(result, "failure",
                                        (double)stream_status.failure);
                cJSON_AddNumberToObject(result, "position_ms",
                                        (double)stream_status.position_ms);
                cJSON_AddNumberToObject(result, "duration_ms",
                                        (double)stream_status.duration_ms);
                cJSON_AddBoolToObject(result, "playing",
                                      music_stream_is_playing());
            }
        }
        else if (strcmp(verb, "image") == 0)
        {
            const cJSON *url = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(params,
                                   "url") : NULL;
            const cJSON *width = params != NULL ?
                                 cJSON_GetObjectItemCaseSensitive(params,
                                     "width") : NULL;
            const cJSON *height = params != NULL ?
                                  cJSON_GetObjectItemCaseSensitive(params,
                                      "height") : NULL;
            const cJSON *token = params != NULL ?
                                 cJSON_GetObjectItemCaseSensitive(params,
                                     "token") : NULL;
            const char *url_text = cJSON_GetStringValue(url);
            const music_image_t *image = NULL;
            const esp_err_t music_result = url_text != NULL ?
                                           music_service_image_acquire(url_text,
                                               cJSON_IsNumber(width) ?
                                               (uint16_t)width->valuedouble : 200U,
                                               cJSON_IsNumber(height) ?
                                               (uint16_t)height->valuedouble : 200U,
                                               cJSON_IsNumber(token) ?
                                               (uint32_t)token->valuedouble : 1U,
                                               &image) :
                                           ESP_ERR_INVALID_ARG;
            if (music_result == ESP_ERR_NOT_FOUND)
            {
                *ok = true;
                cJSON_AddBoolToObject(result, "queued", true);
            }
            else if (music_result == ESP_OK && image != NULL)
            {
                *ok = true;
                cJSON_AddNumberToObject(result, "width", image->width);
                cJSON_AddNumberToObject(result, "height", image->height);
                cJSON_AddNumberToObject(result, "bytes",
                                        (double)image->data_size);
                music_service_image_release(image);
            }
            else
            {
                *ok = false;
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(music_result));
            }
        }
#endif
        else
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "unknown music action");
        }
    }
    else if (strcmp(method, "sim.set_weather") == 0)
    {
        const cJSON *endpoint = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params, "endpoint") : NULL;
        const cJSON *status = params != NULL ?
                              cJSON_GetObjectItemCaseSensitive(params, "status") : NULL;
        const cJSON *body = params != NULL ?
                            cJSON_GetObjectItemCaseSensitive(params, "body") : NULL;
        const cJSON *retry_after = params != NULL ?
                                   cJSON_GetObjectItemCaseSensitive(params,
                                       "retry_after_seconds") : NULL;
        const cJSON *refresh = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(params,
                                   "refresh") : NULL;
        const char *path = cJSON_GetStringValue(endpoint);
        const char *json = cJSON_GetStringValue(body);
        const bool valid_endpoint = (path != NULL) &&
                                    ((strcmp(path, "location") == 0) ||
                                     (strcmp(path, "current") == 0) ||
                                     (strcmp(path, "alerts") == 0) ||
                                     (strcmp(path, "hourly") == 0) ||
                                     (strcmp(path, "daily") == 0));
        if (!valid_endpoint || (json == NULL) ||
                ((status != NULL) && !_number_in_range(status, 100.0, 599.0)) ||
                !_optional_uint32_in_range(
                    retry_after, SIM_WEATHER_RETRY_AFTER_MAX) ||
                !_optional_bool(refresh))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid weather params");
        }
        else
        {
            char match[64];
            if (strcmp(path, "location") == 0)
            {
                snprintf(match, sizeof(match), "/api/v1/location");
            }
            else
            {
                snprintf(match, sizeof(match), "/api/v1/weather/%s", path);
            }
            *ok = (sim_http_set_response(match,
                                         (status != NULL) ? (int)status->valuedouble : 200,
                                         "application/json",
                                         (const uint8_t *)json,
                                         strlen(json),
                                         (retry_after != NULL) ?
                                         (uint32_t)retry_after->valuedouble : 0U) == 0);
            if (*ok && (refresh == NULL || cJSON_IsTrue(refresh)))
            {
                (void)weather_service_request_refresh();
            }
        }
    }
    else if (strcmp(method, "sim.pause") == 0)
    {
        const cJSON *enabled = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(params, "enabled") : NULL;
        esp_err_t res;
        if (!cJSON_IsBool(enabled))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid pause params");
        }
        else
        {
            res = cJSON_IsTrue(enabled) ? esp_lv_adapter_pause(-1)
                  : esp_lv_adapter_resume();
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
            }
        }
    }
    else if (strcmp(method, "sim.screen_off") == 0)
    {
        const esp_err_t res = app_manager_pm_request_screen_off();
        *ok = res == ESP_OK;
        if (!*ok)
        {
            cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
        }
    }
    else if (strcmp(method, "sim.pm") == 0)
    {
        const cJSON *off = params != NULL ? cJSON_GetObjectItemCaseSensitive(
                               params, "off_ms") : NULL;
        const cJSON *standby = params != NULL ?
                               cJSON_GetObjectItemCaseSensitive(params, "standby_ms") : NULL;
        const cJSON *want_get = params != NULL ?
                                cJSON_GetObjectItemCaseSensitive(params, "get") : NULL;
        const bool valid_get = (want_get == NULL) || cJSON_IsBool(want_get);
        const bool valid_off = (off == NULL) ||
                               _number_in_range(off, INT32_MIN, INT32_MAX);
        const bool valid_standby = (standby == NULL) ||
                                   _number_in_range(standby, INT32_MIN, INT32_MAX);
        const bool want_read = cJSON_IsTrue(want_get);

        if (!valid_get || !valid_off || !valid_standby ||
                (!want_read && (off == NULL) && (standby == NULL)))
        {
            *ok = false;
            cJSON_AddStringToObject(result, "error", "invalid pm params");
        }
        else if (want_read)
        {
            *ok = true;
            cJSON_AddNumberToObject(result, "pm_state",
                                    (double)app_manager_pm_get_state());
            cJSON_AddNumberToObject(result, "off_ms",
                                    (double)app_manager_pm_get_timeout_ms());
            cJSON_AddNumberToObject(result, "standby_ms",
                                    (double)app_manager_pm_get_standby_delay_ms());
        }
        else
        {
            *ok = true;
        }
        if (*ok && (off != NULL))
        {
            const esp_err_t res = _sim_set_pm_timeout(false, (int32_t)off->valuedouble);
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error",
                                        esp_err_to_name(res));
            }
        }
        if (*ok && (standby != NULL))
        {
            const esp_err_t res = _sim_set_pm_timeout(true, (int32_t)standby->valuedouble);
            *ok = (res == ESP_OK);
            if (!*ok)
            {
                cJSON_AddStringToObject(result, "error", esp_err_to_name(res));
            }
        }
    }
    else if (strcmp(method, "sim.exit") == 0)
    {
        atomic_store(&sim_quit_flag, 1);
    }
    else if (strcmp(method, "sim.apps") == 0)
    {
        extern const app_manager_app_desc_t _app_manager_apps_start[];
        extern const app_manager_app_desc_t _app_manager_apps_end[];
        cJSON *apps = cJSON_AddArrayToObject(result, "apps");

        for (const app_manager_app_desc_t *d = _app_manager_apps_start;
                d < _app_manager_apps_end && apps != NULL; d++)
        {
            cJSON *item = cJSON_CreateObject();
            if (item == NULL)
            {
                break;
            }
            cJSON_AddStringToObject(item, "app_id",
                                    d->id != NULL ? d->id : "");
            cJSON_AddStringToObject(item, "name",
                                    d->name != NULL ? d->name : "");
            cJSON_AddStringToObject(item, "root_page",
                                    d->root_page_id != NULL ?
                                    d->root_page_id : "");
            cJSON_AddItemToArray(apps, item);
        }
        cJSON *active_page = cJSON_AddStringToObject(
                                 result, "active_page", "");
        cJSON *music_pages = cJSON_AddArrayToObject(result, "music_pages");
        bool snapshot_valid = false;
        bool transitioning = false;
        if (!sim_lv_ci_enabled() && !sim_lv_paused())
        {
            app_manager_recent_task_t tasks[APP_MANAGER_MAX_RECENT_TASKS];
            size_t task_count = 0U;
            app_manager_page_stack_t stack;
            const bool tasks_valid = app_manager_get_recent_tasks(
                                         tasks, APP_MANAGER_MAX_RECENT_TASKS,
                                         &task_count) == ESP_OK;
            const bool stack_valid = app_manager_get_page_stack(
                                         "music", &stack) == ESP_OK;
            snapshot_valid = tasks_valid && stack_valid;
            if (snapshot_valid)
            {
                for (size_t index = 0U; index < task_count; ++index)
                {
                    if (tasks[index].active && tasks[index].page_id != NULL)
                    {
                        cJSON_SetValuestring(active_page,
                                             tasks[index].page_id);
                        break;
                    }
                }
                transitioning = stack.transitioning;
                for (size_t index = 0U; index < stack.page_count; ++index)
                {
                    cJSON_AddItemToArray(
                        music_pages,
                        cJSON_CreateString(stack.page_ids[index]));
                }
            }
        }
        else
        {
            if (!sim_lv_paused())
            {
                (void)app_manager_ui_post(_capture_apps_snapshot_on_ui, NULL);
            }
            (void)pthread_mutex_lock(&s_apps_snapshot_lock);
            snapshot_valid = s_apps_snapshot_valid;
            if (snapshot_valid)
            {
                cJSON_SetValuestring(active_page, s_active_page_snapshot);
                transitioning = s_music_stack_snapshot.transitioning;
                for (size_t index = 0U;
                        index < s_music_stack_snapshot.page_count; ++index)
                {
                    cJSON_AddItemToArray(
                        music_pages,
                        cJSON_CreateString(
                            s_music_stack_snapshot.page_ids[index]));
                }
            }
            (void)pthread_mutex_unlock(&s_apps_snapshot_lock);
        }
        cJSON_AddBoolToObject(result, "page_stack_valid", snapshot_valid);
        cJSON_AddBoolToObject(result, "page_stack_transitioning",
                              transitioning);
        cJSON_AddBoolToObject(result, "page_stack_stable",
                              snapshot_valid && !transitioning);
    }
    else
    {
        *ok = false;
        cJSON_AddStringToObject(result, "error", "unknown method");
    }
    return result;
}

static bool _write_all(int fd, const char *data, size_t length)
{
    size_t offset = 0U;

    while (offset < length)
    {
        const ssize_t written = write(fd, data + offset, length - offset);
        if (written > 0)
        {
            offset += (size_t)written;
        }
        else if ((written < 0) && (errno == EINTR))
        {
            continue;
        }
        else
        {
            return false;
        }
    }
    return true;
}

static bool _write_line(int fd, const char *text)
{
    return _write_all(fd, text, strlen(text)) && _write_all(fd, "\n", 1U);
}

static void *_client_thread(void *arg)
{
    int fd = (int)(intptr_t)arg;
    FILE *stream = fdopen(fd, "r+");
    char *line = malloc(SIM_AGENT_LINE_MAX);

    if ((stream == NULL) || (line == NULL))
    {
        if (stream != NULL)
        {
            fclose(stream);
        }
        else
        {
            (void)close(fd);
        }
        free(line);
        return NULL;
    }
    while (atomic_load(&s_running) &&
            fgets(line, SIM_AGENT_LINE_MAX, stream) != NULL)
    {
        cJSON *request = cJSON_Parse(line);
        cJSON *reply = cJSON_CreateObject();
        bool ok = false;
        cJSON *result = NULL;
        char *text = NULL;
        bool sent = true;

        if (reply == NULL)
        {
            cJSON_Delete(request);
            continue;
        }
        if (request == NULL)
        {
            const char *err = "{\"ok\":false,\"error\":\"invalid json\"}";
            cJSON_Delete(reply);
            if (!_write_line(fd, err))
            {
                break;
            }
            continue;
        }
        const cJSON *rid = cJSON_GetObjectItemCaseSensitive(request, "id");
        const double id_value = cJSON_IsNumber(rid) ? rid->valuedouble : 0.0;
        cJSON_AddNumberToObject(reply, "id", id_value);
        (void)pthread_mutex_lock(&s_rpc_lock);
        result = _handle(request, &ok);
        (void)pthread_mutex_unlock(&s_rpc_lock);
        if (result == NULL)
        {
            ok = false;
        }
        if (!cJSON_IsNumber(rid))
        {
            cJSON_DeleteItemFromObject(reply, "id");
        }
        cJSON_AddBoolToObject(reply, "ok", ok);
        if (ok && (result != NULL))
        {
            cJSON_AddItemToObject(reply, "result", result);
        }
        else
        {
            cJSON *error = (result != NULL) ?
                           cJSON_DetachItemFromObjectCaseSensitive(result, "error") : NULL;
            if (!cJSON_IsString(error))
            {
                cJSON_Delete(error);
                error = cJSON_CreateString((result == NULL) ? "no memory" :
                                           "invalid params");
            }
            if (error != NULL)
            {
                cJSON_AddItemToObject(reply, "error", error);
            }
            cJSON_Delete(result);
        }
        text = cJSON_PrintUnformatted(reply);
        if (text != NULL)
        {
            sent = _write_line(fd, text);
            free(text);
        }
        cJSON_Delete(request);
        cJSON_Delete(reply);
        if (!sent)
        {
            break;
        }
    }
    fclose(stream);
    free(line);
    return NULL;
}

static void *_accept_thread(void *arg)
{
    (void)arg;
    while (atomic_load(&s_running))
    {
        struct sockaddr_in peer;
        socklen_t peer_len = sizeof(peer);
        const int listen_fd = atomic_load(&s_listen_fd);
        const int fd = accept(listen_fd, (struct sockaddr *)&peer,
                              &peer_len);
        pthread_t worker;

        if (fd < 0)
        {
            if (listen_fd < 0 || !atomic_load(&s_running))
            {
                break;
            }
            usleep(20000U);
            continue;
        }
        /* Each RPC waits for the newline written after the JSON payload.
         * Send it immediately, even while the first write awaits an ACK. */
        const int no_delay = 1;
        (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &no_delay, sizeof(no_delay));
        if (pthread_create(&worker, NULL, _client_thread,
                           (void *)(intptr_t)fd) == 0)
        {
            (void)pthread_detach(worker);
        }
        else
        {
            (void)close(fd);
        }
    }
    return NULL;
}

bool sim_agent_start(int port, const char *out_dir)
{
    struct sockaddr_in addr;

    if (out_dir != NULL)
    {
        snprintf(s_out_dir, sizeof(s_out_dir), "%s", out_dir);
    }
    const int created = socket(AF_INET, SOCK_STREAM, 0);
    atomic_store(&s_listen_fd, created);
    if (created < 0)
    {
        return false;
    }
    {
        int reuse = 1;
        (void)setsockopt(created, SOL_SOCKET, SO_REUSEADDR, &reuse,
                         sizeof(reuse));
    }
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(created, (struct sockaddr *)&addr, sizeof(addr)) != 0)
    {
        (void)close(created);
        atomic_store(&s_listen_fd, -1);
        return false;
    }
    if (listen(created, 16) != 0)
    {
        (void)close(created);
        atomic_store(&s_listen_fd, -1);
        return false;
    }
    atomic_store(&s_running, true);
    if (pthread_create(&s_accept_thread, NULL, _accept_thread, NULL) != 0)
    {
        atomic_store(&s_running, false);
        (void)close(created);
        atomic_store(&s_listen_fd, -1);
        return false;
    }
    printf("agent: listening on 127.0.0.1:%d\n", port);
    return true;
}

void sim_agent_stop(void)
{
    if (atomic_load(&s_running))
    {
        atomic_store(&s_running, false);
        const int fd = atomic_exchange(&s_listen_fd, -1);
        if (fd >= 0)
        {
            (void)shutdown(fd, SHUT_RDWR);
            (void)close(fd);
        }
        (void)pthread_join(s_accept_thread, NULL);
    }
}
