#define DBG_TAG "camera_probe"
#include "mt_log.h"

#include "camera_probe.h"
#include "app_manager.h"
#include "app_manager_ids.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ROW_BYTES 640U
#define ROWS 480U
#define FRAME_BYTES (ROW_BYTES * ROWS)
#define ISP_BYTES (1280U * 960U * 2U)
#define TOKEN_LEN 32U
#define PROBE_PORT 39371

typedef enum probe_stage
{
    IDLE, ARMED, COPYING, READY, BINDING, DRAWING, COMPLETE, FAILED
} probe_stage_t;

typedef enum photo_stage
{
    NONE, WAITING, READING, SAVED
} photo_stage_t;

static atomic_int s_stage;
static atomic_int s_photo_stage;
static uint8_t *s_source;
static uint8_t *s_preview;
static uint8_t *s_panel;
static uint8_t *s_png;
static size_t s_png_size;
static char s_name[24];
static uint32_t s_sequence;
static int s_row;
static bool s_shoot;
static atomic_uint s_frames;
static atomic_uint s_ppa;
static atomic_uint s_bound;
static atomic_uint s_submitted;
static atomic_uint s_long;
static atomic_uint s_max_gap;
static int64_t s_last_submit;
static atomic_int s_target;
static atomic_int s_target_result;
static atomic_int s_trace;

int camera_probe_take_target(void)
{
    return atomic_exchange(&s_target, 0);
}

void camera_probe_target_result(bool success)
{
    s_target_result = success ? 1 : -1;
}

static void _probe_trace(const uint16_t *pixels, uint32_t sequence)
{
    /* Sample one pixel per 8x8 tile on selected frames, independently of transfers. */
    unsigned red = 0, green = 0, blue = 0, white = 0, saturated = 0;
    for (unsigned y = 4; y < ROWS; y += 8)
    {
        for (unsigned x = 4; x < 320; x += 8)
        {
            uint16_t v = pixels[y * 320 + x];
            unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
            red += r;
            green += g;
            blue += b;
            white += v == UINT16_MAX;
            saturated += r == 31 || g == 63 || b == 31;
        }
    }
    LOG_I("CAM_TRACE ms=%u seq=%u rgb=%u,%u,%u white=%u clip=%u n=2400",
          (unsigned)(esp_timer_get_time() / 1000), (unsigned)sequence,
          red * 255 / (31 * 2400), green * 255 / (63 * 2400), blue * 255 / (31 * 2400),
          white, saturated);
}

void camera_probe_source(const void *src, size_t stride, const uint16_t *preview,
                         uint32_t sequence, bool scaled)
{
    ++s_frames;
    if (scaled)
    {
        ++s_ppa;
    }
    if (s_trace > 0 && sequence % 5 == 0)
    {
        _probe_trace(preview, sequence);
        --s_trace;
    }
    int expected = ARMED;
    if (!atomic_compare_exchange_strong(&s_stage, &expected, COPYING))
    {
        return;
    }
    for (size_t i = 0; i < 960; ++i)
    {
        memcpy(s_source + i * 2560, (const uint8_t *)src + i * stride, 2560);
    }
    memcpy(s_preview, preview, FRAME_BYTES);
    s_sequence = sequence;
    s_stage = READY;
}

bool camera_probe_view(uint32_t sequence, const uint16_t *pixels)
{
    ++s_bound;
    int expected = READY;
    if (!atomic_compare_exchange_strong(&s_stage, &expected, BINDING))
    {
        return false;
    }
    if (sequence != s_sequence || memcmp(pixels, s_preview, FRAME_BYTES) != 0)
    {
        s_stage = ARMED;
        return false;
    }
    bool shoot = s_shoot;
    s_row = 0;
    s_photo_stage = shoot ? WAITING : NONE;
    s_stage = DRAWING;
    return shoot;
}

void camera_probe_display(int x, int y, int end_x, int end_y, const void *pixels, bool last)
{
    if (last)
    {
        int64_t now = esp_timer_get_time();
        unsigned gap = (unsigned)(now - s_last_submit);
        s_last_submit = now;
        ++s_submitted;
        if (gap > 41667)
        {
            ++s_long;
        }
        if (gap > s_max_gap)
        {
            s_max_gap = gap;
        }
    }
    if (s_stage != DRAWING)
    {
        return;
    }
    int expected = DRAWING;
    if (!atomic_compare_exchange_strong(&s_stage, &expected, BINDING))
    {
        return;
    }
    /* Accept only one complete, contiguous refresh. Never splice two frames. */
    if (x != 0 || end_x != 320 || y != s_row || end_y <= y || end_y > ROWS)
    {
        s_stage = FAILED;
        return;
    }
    memcpy(s_panel + y * ROW_BYTES, pixels, (end_y - y) * ROW_BYTES);
    s_row = end_y;
    s_stage = last ? (s_row == ROWS ? COMPLETE : FAILED) : DRAWING;
}

bool camera_probe_readback(const uint16_t *input)
{
    int expected = WAITING;
    if (!atomic_compare_exchange_strong(&s_photo_stage, &expected, READING))
    {
        return false;
    }
    if (memcmp(s_preview, input, FRAME_BYTES) != 0)
    {
        s_photo_stage = NONE;
        return false;
    }
    return true;
}

void camera_probe_photo(uint8_t *data, size_t size, const char *name)
{
    s_png = data;
    s_png_size = data ? size : 0;
    strlcpy(s_name, name, sizeof(s_name));
    s_photo_stage = SAVED;
}

static bool _probe_capture(bool shoot)
{
    if (!app_manager_is_actived(APP_MANAGER_ID_CAMERA) || s_photo_stage == READING)
    {
        return false;
    }
    free(s_png);
    s_png = NULL;
    s_png_size = 0;
    s_name[0] = 0;
    s_photo_stage = NONE;
    s_shoot = shoot;
    s_stage = ARMED;
    for (int i = 0; i < 800; ++i)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (s_stage == COMPLETE && (!shoot || s_photo_stage == SAVED))
        {
            LOG_I("sample seq=%u photo=%s bytes=%u", (unsigned)s_sequence, s_name,
                  (unsigned)s_png_size);
            return true;
        }
        if (s_stage == FAILED)
        {
            break;
        }
    }
    LOG_W("incomplete stage=%d photo=%d", atomic_load(&s_stage), atomic_load(&s_photo_stage));
    /* Do not recycle storage while a producer is writing to it. */
    for (;;)
    {
        int stage = s_stage;
        if (stage != COPYING && stage != BINDING &&
                atomic_compare_exchange_strong(&s_stage, &stage, IDLE))
        {
            break;
        }
        vTaskDelay(1);
    }
    int expected = WAITING;
    atomic_compare_exchange_strong(&s_photo_stage, &expected, NONE);
    return false;
}

static bool _probe_send(int fd, const uint8_t *data, size_t size)
{
    while (size)
    {
        ssize_t n = send(fd, data, size, 0);
        if (n <= 0)
        {
            return false;
        }
        data += n;
        size -= n;
    }
    return true;
}

static bool _probe_export(int fd)
{
    const uint8_t *data[] = {s_source, s_preview, s_panel, s_png};
    const uint32_t sizes[] = {ISP_BYTES, FRAME_BYTES, FRAME_BYTES, s_png_size};
    uint32_t header[10] = {0x314d4143U, s_sequence};
    for (int i = 0; i < 4; ++i)
    {
        header[2 + i * 2] = sizes[i];
        header[3 + i * 2] = sizes[i] ? esp_rom_crc32_le(0, data[i], sizes[i]) : 0;
    }
    if (!_probe_send(fd, (const uint8_t *)header, sizeof(header)))
    {
        return false;
    }
    for (int i = 0; i < 4; ++i)
    {
        if (!_probe_send(fd, data[i], sizes[i]))
        {
            return false;
        }
    }
    return true;
}

static bool _probe_serve(const char *token)
{
    esp_netif_ip_info_t ip = {0};
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!sta || esp_netif_get_ip_info(sta, &ip) != ESP_OK || !ip.ip.addr)
    {
        LOG_W("station offline");
        return false;
    }
    struct sockaddr_in addr =
    {
        .sin_family = AF_INET, .sin_port = htons(PROBE_PORT), .sin_addr.s_addr = ip.ip.addr,
    };
    int listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener < 0)
    {
        return false;
    }
    int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    bool ok = false;
    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(listener, 1) == 0)
    {
        LOG_I("CAM_READY " IPSTR " %u", IP2STR(&ip.ip), PROBE_PORT);
        fd_set set;
        FD_ZERO(&set);
        FD_SET(listener, &set);
        struct timeval limit = {.tv_sec = 15};
        if (select(listener + 1, &set, NULL, NULL, &limit) == 1)
        {
            int fd = accept(listener, NULL, NULL);
            if (fd >= 0)
            {
                struct timeval timeout = {.tv_sec = 5};
                setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
                setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
                char bytes[TOKEN_LEN];
                size_t used = 0;
                while (used < sizeof(bytes))
                {
                    ssize_t n = recv(fd, bytes + used, sizeof(bytes) - used, 0);
                    if (n <= 0)
                    {
                        break;
                    }
                    used += n;
                }
                ok = used == TOKEN_LEN && !memcmp(bytes, token, TOKEN_LEN) && _probe_export(fd);
                close(fd);
            }
        }
    }
    close(listener);
    return ok;
}

/* A short serial-only path for inspecting a preview when the STA is offline.
 * Emit bounded lines so other console messages can be skipped by the host. */
static bool _probe_serial(void)
{
    if (!_probe_capture(false))
    {
        return false;
    }
    static const char hex[] = "0123456789abcdef";
    char line[257];
    line[256] = 0;
    LOG_I("CAM_UART seq=%u crc=%08x", (unsigned)s_sequence,
          (unsigned)esp_rom_crc32_le(0, s_preview, FRAME_BYTES));
    for (size_t pos = 0; pos < FRAME_BYTES; pos += 128)
    {
        for (size_t i = 0; i < 128; ++i)
        {
            uint8_t value = s_preview[pos + i];
            line[i * 2] = hex[value >> 4];
            line[i * 2 + 1] = hex[value & 15];
        }
        printf("CAM_DATA %06x %s\n", (unsigned)pos, line);
        if (pos % 4096 == 0)
        {
            vTaskDelay(1);
        }
    }
    return true;
}

static bool _probe_open(void)
{
    if (app_manager_screen_is_suspended())
    {
        (void)app_manager_screen_resume();
        for (int i = 0; i < 40 && app_manager_screen_is_suspended(); ++i)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    (void)app_manager_pm_notify_user_activity();
    app_manager_nav_request_t request =
    {
        .operation = APP_MANAGER_NAV_OP_RUN, .app_id = APP_MANAGER_ID_CAMERA,
    };
    return app_manager_is_actived(APP_MANAGER_ID_CAMERA) ||
           app_manager_navigate(&request, 3000) == ESP_OK;
}

static bool _probe_command(const char *line)
{
    if (!strcmp(line, "isp"))
    {
        return camera_probe_isp(0, 0, 0, 0);
    }
    if (!strncmp(line, "isp ", 4))
    {
        int red, blue, contrast, saturation;
        char extra;
        if (sscanf(line + 4, "%4d %4d %3d %3d%c", &red, &blue, &contrast, &saturation,
                   &extra) != 4 || red < 700 || red > 1500 || blue < 700 || blue > 1500 ||
                contrast < 80 || contrast > 160 || saturation < 64 || saturation > 160)
        {
            return false;
        }
        return camera_probe_isp(red, blue, contrast, saturation);
    }
    if (!strncmp(line, "ae ", 3))
    {
        char *end;
        long target = strtol(line + 3, &end, 10);
        if (*end || target < 20 || target > 100 || !app_manager_is_actived(APP_MANAGER_ID_CAMERA))
        {
            return false;
        }
        s_target_result = 0;
        s_target = (int)target;
        for (int i = 0; i < 100 && !s_target_result; ++i)
        {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        s_target = 0;
        return s_target_result > 0;
    }
    if (!strcmp(line, "trace"))
    {
        s_trace = 24;
        for (int i = 0; i < 100 && s_trace > 0; ++i)
        {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        return s_trace == 0;
    }
    if (!strcmp(line, "open"))
    {
        return _probe_open();
    }
    if (!strcmp(line, "uart"))
    {
        return _probe_serial();
    }
    if (!strcmp(line, "stats"))
    {
        LOG_I("heap=%u largest=%u internal=%u",
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
              (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
              (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        unsigned frames = s_frames, views = s_bound, submitted = s_submitted, slow = s_long;
        unsigned ppa = s_ppa;
        s_max_gap = 0;
        int64_t start = esp_timer_get_time();
        vTaskDelay(pdMS_TO_TICKS(10000));
        LOG_I("CAM_STATS us=%u published=%u views=%u submitted=%u long=%u max_us=%u ppa=%u",
              (unsigned)(esp_timer_get_time() - start), s_frames - frames, s_bound - views,
              s_submitted - submitted, s_long - slow, atomic_load(&s_max_gap), s_ppa - ppa);
        return true;
    }
    if (!strcmp(line, "close") && app_manager_is_actived(APP_MANAGER_ID_CAMERA))
    {
        s_stage = IDLE;
        app_manager_nav_request_t request = {.operation = APP_MANAGER_NAV_OP_BACK};
        return app_manager_navigate(&request, 3000) == ESP_OK;
    }
    if (strlen(line) != 5 + TOKEN_LEN || line[4] != ' ' ||
            strspn(line + 5, "0123456789abcdef") != TOKEN_LEN)
    {
        return false;
    }
    bool shoot = !strncmp(line, "shot", 4);
    if (shoot || !strncmp(line, "snap", 4))
    {
        if (!_probe_capture(shoot))
        {
            return false;
        }
    }
    else if (strncmp(line, "get1", 4) || s_stage != COMPLETE)
    {
        return false;
    }
    return _probe_serve(line + 5);
}

static void _probe_task(void *arg)
{
    (void)arg;
    char line[64];
    size_t used = 0;
    bool overflow = false;
    LOG_I("CAM_CONSOLE ready");
    for (;;)
    {
        char ch;
        if (read(STDIN_FILENO, &ch, 1) != 1)
        {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (ch == '\n' || ch == '\r')
        {
            line[used] = 0;
            if (!overflow && !strncmp(line, "cam ", 4))
            {
                bool ok = _probe_command(line + 4);
                LOG_I("CAM_DONE %s", ok ? "ok" : "fail");
            }
            used = 0;
            overflow = false;
        }
        else if (used < sizeof(line) - 1)
        {
            line[used++] = ch;
        }
        else
        {
            overflow = true;
        }
    }
}

void camera_probe_start(void)
{
    s_source = heap_caps_malloc(ISP_BYTES + FRAME_BYTES * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_source)
    {
        s_preview = s_source + ISP_BYTES;
        s_panel = s_preview + FRAME_BYTES;
        if (xTaskCreatePinnedToCore(_probe_task, "cam_probe", 6144, NULL, 3, NULL,
                                    CONFIG_MAIN_PROJECT_TASK_CORE_ID) == pdPASS)
        {
            return;
        }
        free(s_source);
    }
    LOG_E("probe unavailable");
}
