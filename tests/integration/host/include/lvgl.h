/** @file Minimal LVGL API model used by integration host tests. */
#ifndef __CROSS_LAYER_LVGL_H__
#define __CROSS_LAYER_LVGL_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif /* __CROSS_LAYER_LVGL_H__ */

/** @brief Opaque fake LVGL object. */
typedef struct lv_obj_t lv_obj_t;
/** @brief Opaque fake LVGL timer. */
typedef struct lv_timer_t lv_timer_t;
/** @brief Opaque fake LVGL event. */
typedef struct lv_event_t lv_event_t;
/** @brief Opaque fake LVGL event descriptor. */
typedef struct lv_event_dsc_t lv_event_dsc_t;
/** @brief Opaque fake LVGL draw layer. */
typedef struct lv_layer_t lv_layer_t;
/** @brief Fake LVGL draw area. */
typedef struct lv_area_t
{
    int32_t x1;
    int32_t y1;
    int32_t x2;
    int32_t y2;
} lv_area_t;
/** @brief Opaque fake LVGL display. */
typedef struct lv_display_t lv_display_t;
/** @brief Opaque fake LVGL input device. */
typedef struct lv_indev_t lv_indev_t;
/** @brief Fake LVGL image descriptor. */
typedef struct lv_image_dsc_t
{
    struct
    {
        uint8_t magic;
        uint8_t cf;
        uint16_t flags;
        uint16_t w;
        uint16_t h;
        uint16_t stride;
        uint16_t reserved_2;
    } header;
    uint32_t data_size;
    const uint8_t *data;
} lv_image_dsc_t;
#define LV_IMAGE_HEADER_MAGIC 0x19U
/** @brief Opaque fake LVGL chart series. */
typedef struct lv_chart_series_t lv_chart_series_t;
/** @brief Fake LVGL animation with the public timing fields used by LVGL. */
typedef struct _lv_anim_t lv_anim_t;

/** @brief Fake LVGL color formats used by Canvas and snapshot draw buffers. */
typedef enum
{
    LV_COLOR_FORMAT_UNKNOWN = 0,
    LV_COLOR_FORMAT_A8,
    LV_COLOR_FORMAT_RGB565,
    LV_COLOR_FORMAT_RGB565_SWAPPED,
} lv_color_format_t;

/** @brief Minimal LVGL result values used by draw-buffer and snapshot APIs. */
typedef enum
{
    LV_RESULT_OK = 0,
    LV_RESULT_INVALID,
} lv_result_t;

/** @brief Minimal fake LVGL image header carried by a draw buffer. */
typedef struct lv_image_header_t
{
    lv_color_format_t cf;
    uint32_t w;
    uint32_t h;
    uint32_t stride;
} lv_image_header_t;

/** @brief Minimal fake LVGL draw buffer used by Canvas. */
typedef struct lv_draw_buf_t
{
    lv_image_header_t header;
    uint32_t data_size;
    uint8_t *data;
    void *unaligned_data;
    uint32_t flush_count;
} lv_draw_buf_t;

/** @brief Logical point reported by the fake pointer input device. */
typedef struct lv_point_t
{
    int32_t x;
    int32_t y;
} lv_point_t;

/** @brief Precise (float) point used by vector widgets such as the dial. */
typedef struct lv_point_precise_t
{
    float x;
    float y;
} lv_point_precise_t;

/** @brief Precise scalar used by arc/line angle setters. */
typedef float lv_value_precise_t;

/** @brief Fake pointer input state. */
typedef enum
{
    LV_INDEV_STATE_RELEASED = 0,
    LV_INDEV_STATE_PRESSED,
} lv_indev_state_t;

/** @brief Minimal input sample consumed by a fake indev read callback. */
typedef struct lv_indev_data_t
{
    lv_point_t point;
    lv_indev_state_t state;
    uint32_t timestamp;
} lv_indev_data_t;

/** @brief Fake input-device read callback. */
typedef void (*lv_indev_read_cb_t)(lv_indev_t *indev, lv_indev_data_t *data);

/** @brief Allocate memory through the fake LVGL allocator. */
void *lv_malloc(size_t size);
/** @brief Free memory through the fake LVGL allocator. */
void lv_free(void *pointer);

/** @brief Fake LVGL font object. */
typedef struct lv_font_t
{
    uint8_t marker;
} lv_font_t;
/** @brief Fake LVGL style; models the background opacity used by snapshots. */
typedef struct lv_style_t
{
    uint32_t marker;
    uint8_t bg_opa;
    bool has_bg_opa;
} lv_style_t;

typedef uint32_t lv_color_t;
typedef int32_t lv_event_code_t;
typedef uint8_t lv_opa_t;
typedef uint16_t lv_buttonmatrix_ctrl_t;
#define LV_BUTTONMATRIX_CTRL_NO_REPEAT   0x0020U
#define LV_BUTTONMATRIX_CTRL_CHECKED     0x0100U
#define LV_BUTTONMATRIX_CTRL_CLICK_TRIG  0x0200U
#define LV_BUTTONMATRIX_CTRL_POPOVER     0x0400U
#define LV_BUTTONMATRIX_BUTTON_NONE      0xFFFFU
#define LV_KEYBOARD_CTRL_BUTTON_FLAGS \
    (LV_BUTTONMATRIX_CTRL_NO_REPEAT | LV_BUTTONMATRIX_CTRL_CLICK_TRIG | \
     LV_BUTTONMATRIX_CTRL_CHECKED)
typedef uint32_t lv_obj_flag_t;
typedef uint32_t lv_part_t;
typedef uint32_t lv_style_selector_t;
typedef uint32_t lv_state_t;
typedef uint32_t lv_dir_t;
typedef uint8_t lv_anim_enable_t;

/** @brief Fake scale mode values used by the weather page. */
typedef enum
{
    LV_SCALE_MODE_HORIZONTAL_TOP = 0x00U,
    LV_SCALE_MODE_HORIZONTAL_BOTTOM = 0x01U,
    LV_SCALE_MODE_ROUND_INNER = 0x08U,
} lv_scale_mode_t;
/** @brief Fake LVGL event callback. */
typedef void (*lv_event_cb_t)(lv_event_t *event);
/** @brief Fake LVGL timer callback. */
typedef void (*lv_timer_cb_t)(lv_timer_t *timer);
/** @brief Fake LVGL animation value callback. */
typedef void (*lv_anim_exec_xcb_t)(void *variable, int32_t value);
/** @brief Fake LVGL animation completion callback. */
typedef void (*lv_anim_completed_cb_t)(lv_anim_t *animation);
/** @brief Fake LVGL animation path callback: returns the value for act_time. */
typedef int32_t (*lv_anim_path_cb_t)(const lv_anim_t *animation);

/** @brief Minimal public LVGL animation descriptor used for fast-forwarding. */
struct _lv_anim_t
{
    void *var;
    lv_anim_exec_xcb_t exec_cb;
    int32_t start_value;
    int32_t current_value;
    int32_t end_value;
    int32_t duration;
    int32_t act_time;
    lv_anim_completed_cb_t completed_cb;
    lv_anim_path_cb_t path_cb;
    bool early_apply;
};

/** @brief LVGL 9.5 screen-load effects. */
typedef enum
{
    LV_SCREEN_LOAD_ANIM_NONE = 0,
    LV_SCREEN_LOAD_ANIM_OVER_LEFT,
    LV_SCREEN_LOAD_ANIM_OVER_RIGHT,
    LV_SCREEN_LOAD_ANIM_OVER_TOP,
    LV_SCREEN_LOAD_ANIM_OVER_BOTTOM,
    LV_SCREEN_LOAD_ANIM_MOVE_LEFT,
    LV_SCREEN_LOAD_ANIM_MOVE_RIGHT,
    LV_SCREEN_LOAD_ANIM_MOVE_TOP,
    LV_SCREEN_LOAD_ANIM_MOVE_BOTTOM,
    LV_SCREEN_LOAD_ANIM_FADE_IN,
    LV_SCREEN_LOAD_ANIM_FADE_ON = LV_SCREEN_LOAD_ANIM_FADE_IN,
    LV_SCREEN_LOAD_ANIM_FADE_OUT,
    LV_SCREEN_LOAD_ANIM_OUT_LEFT,
    LV_SCREEN_LOAD_ANIM_OUT_RIGHT,
    LV_SCREEN_LOAD_ANIM_OUT_TOP,
    LV_SCREEN_LOAD_ANIM_OUT_BOTTOM,
} lv_screen_load_anim_t;

extern const lv_font_t host_lv_default_font;

#define LV_FONT_DEFAULT (&host_lv_default_font)

#define LV_USE_CANVAS                    1
#define LV_USE_IMAGE                     1
#define LV_USE_SNAPSHOT                  1
#define LV_DRAW_BUF_ALIGN                4U
#define LV_STRIDE_AUTO                   0U
#define _HOST_LV_DRAW_BUF_BYTES_PER_PIXEL(format) \
    ((format) == LV_COLOR_FORMAT_RGB565 || \
     (format) == LV_COLOR_FORMAT_RGB565_SWAPPED ? 2U : 1U)
#define LV_DRAW_BUF_STRIDE(width, format) \
    ((uint32_t)(width) * _HOST_LV_DRAW_BUF_BYTES_PER_PIXEL((format)))
#define LV_DRAW_BUF_SIZE(width, height, format) \
    (LV_DRAW_BUF_STRIDE((width), (format)) * (uint32_t)(height))
#define LV_DRAW_BUF_DEFINE_STATIC(name, width, height, format) \
    static uint8_t buf_##name[LV_DRAW_BUF_SIZE((width), (height), (format))]; \
    static lv_draw_buf_t name = \
    { \
        .header = \
        { \
            .cf = (format), \
            .w = (width), \
            .h = (height), \
            .stride = LV_DRAW_BUF_STRIDE((width), (format)), \
        }, \
        .data_size = sizeof(buf_##name), \
        .data = buf_##name, \
        .unaligned_data = buf_##name, \
    }
#define LV_DRAW_BUF_INIT_STATIC(name) \
    do \
    { \
        (name).data = buf_##name; \
        (name).unaligned_data = buf_##name; \
        (name).flush_count = 0U; \
    } while (0)

typedef int lv_text_align_t;

typedef int lv_align_t;
#define LV_ALIGN_TOP_LEFT             0
#define LV_ALIGN_TOP_RIGHT            2
#define LV_ALIGN_BOTTOM_RIGHT         6
#define LV_ALIGN_CENTER               1
#define LV_ALIGN_TOP_MID              3
#define LV_ALIGN_LEFT_MID             4
#define LV_ALIGN_RIGHT_MID            8
#define LV_ALIGN_OUT_TOP_MID          5
#define LV_ALIGN_BOTTOM_MID          7
#define LV_ALIGN_BOTTOM_LEFT          4
#define LV_ALIGN_OUT_BOTTOM_LEFT      5
#define LV_ALIGN_OUT_LEFT_MID          17
#define LV_ALIGN_OUT_RIGHT_MID         20
#define LV_IMAGE_ALIGN_TOP_LEFT       1
#define LV_IMAGE_ALIGN_TILE           11
#define LV_IMAGE_ALIGN_COVER          12
#define LV_IMAGE_ALIGN_STRETCH        13
#define LV_ANIM_OFF                   0
#define LV_ANIM_ON                    1
#define LV_BAR_MODE_RANGE             1
#define LV_CHART_AXIS_PRIMARY_Y       0
#define LV_CHART_TYPE_LINE            0
#define LV_DIR_NONE                   0
#define LV_DIR_LEFT                   4
#define LV_DIR_RIGHT                  8
#define LV_DIR_TOP                    16
#define LV_DIR_BOTTOM                 32
#define LV_DIR_HOR                    (LV_DIR_LEFT | LV_DIR_RIGHT)
#define LV_DIR_VER                    (LV_DIR_TOP | LV_DIR_BOTTOM)
#define LV_DIR_ALL                    (LV_DIR_HOR | LV_DIR_VER)
#define LV_EVENT_ALL                  0
#define LV_EVENT_PREPROCESS           0x8000
#define LV_EVENT_CLICKED              1
#define LV_EVENT_VALUE_CHANGED        2
#define LV_EVENT_RELEASED             3
#define LV_EVENT_SCREEN_UNLOAD_START  4
#define LV_EVENT_SCREEN_LOAD_START    5
#define LV_EVENT_SCREEN_LOADED        6
#define LV_EVENT_SCREEN_UNLOADED      7
#define LV_EVENT_PRESSED              8
#define LV_EVENT_PRESSING             9
#define LV_EVENT_PRESS_LOST           10
#define LV_EVENT_INDEV_RESET          11
#define LV_EVENT_CANCEL               12
#define LV_EVENT_FOCUSED              21
#define LV_EVENT_READY                22
#define LV_EVENT_SIZE_CHANGED         23
#define LV_EVENT_DELETE               13
#define LV_EVENT_SHORT_CLICKED        14
#define LV_EVENT_LONG_PRESSED         15
#define LV_EVENT_LONG_PRESSED_REPEAT  16
#define LV_EVENT_GESTURE              17
#define LV_EVENT_GESTURE_UP           24
#define LV_EVENT_GESTURE_DOWN         25
#define LV_EVENT_GESTURE_LEFT         26
#define LV_EVENT_GESTURE_RIGHT        27
#define LV_EVENT_SCROLL_BEGIN         18
#define LV_EVENT_SCROLL_END           19
#define LV_EVENT_SCROLL               20
#define LV_EVENT_COVER_CHECK          28
#define LV_EVENT_DRAW_MAIN            33
typedef int lv_flex_flow_t;
typedef int lv_flex_align_t;
#define LV_FLEX_ALIGN_START           0
#define LV_FLEX_ALIGN_CENTER          1
#define LV_FLEX_ALIGN_SPACE_BETWEEN   2
#define LV_FLEX_ALIGN_SPACE_EVENLY    3
#define LV_FLEX_ALIGN_END             4
#define LV_FLEX_FLOW_COLUMN           0
#define LV_FLEX_FLOW_ROW              1
#define LV_FLEX_FLOW_ROW_WRAP         2
#define LV_LABEL_LONG_DOT             0
#define LV_LABEL_LONG_WRAP            1
#define LV_LABEL_LONG_SCROLL_CIRCULAR 2
#define LV_LABEL_LONG_CLIP            3
#define LV_LABEL_LONG_SCROLL          4
#define LV_BORDER_SIDE_TOP            0x02
#define LV_BORDER_SIDE_LEFT           0x04
#define LV_ROLLER_MODE_NORMAL         0
#define LV_ROLLER_MODE_INFINITE       1
#define LV_OBJ_FLAG_HIDDEN            (1U << 0)
#define LV_OBJ_FLAG_CLICKABLE         (1U << 1)
#define LV_OBJ_FLAG_CLICK_FOCUSABLE   (1U << 2)
#define LV_OBJ_FLAG_SCROLLABLE        (1U << 4)
#define LV_OBJ_FLAG_SCROLL_ELASTIC    (1U << 5)
#define LV_OBJ_FLAG_SCROLL_MOMENTUM   (1U << 6)
#define LV_OBJ_FLAG_SCROLL_CHAIN_HOR  (1U << 8)
#define LV_OBJ_FLAG_SCROLL_CHAIN_VER  (1U << 9)
#define LV_OBJ_FLAG_SCROLL_CHAIN      \
    (LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_SCROLL_CHAIN_VER)
#define LV_OBJ_FLAG_SCROLL_WITH_ARROW (1U << 11)
#define LV_OBJ_FLAG_SNAPPABLE         (1U << 12)
#define LV_OBJ_FLAG_PRESS_LOCK        (1U << 13)
#define LV_OBJ_FLAG_EVENT_BUBBLE      (1U << 14)
#define LV_OBJ_FLAG_GESTURE_BUBBLE    (1U << 15)
#define LV_OBJ_FLAG_IGNORE_LAYOUT     (1U << 17)
#define LV_OBJ_FLAG_FLOATING          (1U << 18)
#define LV_OBJ_FLAG_OVERFLOW_VISIBLE  (1U << 20)
#define LV_OBJ_FLAG_USER_1            (1U << 27)
#define LV_OPA_TRANSP                 0
#define LV_OPA_10                     26
#define LV_OPA_20                     51
#define LV_OPA_40                     102
#define LV_OPA_60                     153
#define LV_OPA_80                     204
#define LV_OPA_COVER                  255
#define LV_PART_MAIN                  0
#define LV_PART_INDICATOR             1
#define LV_PART_KNOB                  2
#define LV_PART_SELECTED              3
#define LV_PART_ITEMS                 4
#define LV_PART_CURSOR                5
#define LV_PART_TEXTAREA_PLACEHOLDER  6
#define LV_PART_SCROLLBAR             7
#define LV_SCROLLBAR_MODE_AUTO        0
#define LV_SCROLLBAR_MODE_OFF         1
#define LV_SIZE_CONTENT               (-1)

#define LV_RADIUS_CIRCLE              32767
#define LV_STATE_PRESSED              1
#define LV_STATE_FOCUSED              (1U << 3)
#define LV_STATE_CHECKED              (1U << 5)
#define LV_STATE_DISABLED             (1U << 7)
#define LV_TEXT_ALIGN_LEFT           2
#define LV_TEXT_ALIGN_CENTER          0
#define LV_TEXT_ALIGN_RIGHT           1

#define HOST_LV_PCT_BASE              INT32_C(0x40000000)
#define LV_PCT(value)                 (HOST_LV_PCT_BASE + (value))

#define LV_SYMBOL_EYE_OPEN  "eye"
#define LV_SYMBOL_AUDIO     "audio"
#define LV_SYMBOL_BELL      "bell"
#define LV_SYMBOL_BATTERY_EMPTY "battery_empty"
#define LV_SYMBOL_BATTERY_1 "battery_1"
#define LV_SYMBOL_BATTERY_2 "battery_2"
#define LV_SYMBOL_BATTERY_3 "battery_3"
#define LV_SYMBOL_BATTERY_FULL "battery_full"
#define LV_SYMBOL_BACKSPACE "backspace"
#define LV_SYMBOL_BLUETOOTH "bluetooth"
#define LV_SYMBOL_CLOSE     "close"
#define LV_SYMBOL_DUMMY     " "
#define LV_SYMBOL_EDIT      "edit"
#define LV_SYMBOL_CHARGE    "charge"
#define LV_SYMBOL_GPS       "gps"
#define LV_SYMBOL_HOME      "home"
#define LV_SYMBOL_IMAGE     "image"
#define LV_SYMBOL_KEYBOARD  "keyboard"
#define LV_SYMBOL_UP    "up"
#define LV_SYMBOL_EYE_CLOSE    "eye_close"
#define LV_SYMBOL_LEFT      "left"
#define LV_SYMBOL_NEW_LINE  "newline"
#define LV_SYMBOL_LIST      "list"
#define LV_SYMBOL_FILE      "file"
#define LV_SYMBOL_LOOP      "loop"
#define LV_SYMBOL_MUTE      "mute"
#define LV_SYMBOL_OK        "ok"
#define LV_SYMBOL_MINUS     "minus"
#define LV_SYMBOL_PLUS      "plus"
#define LV_SYMBOL_PAUSE     "pause"
#define LV_SYMBOL_PLAY      "play"
#define LV_SYMBOL_PREV      "previous"
#define LV_SYMBOL_NEXT      "next"
#define LV_SYMBOL_DOWN      "down"
#define LV_SYMBOL_POWER     "power"
#define LV_SYMBOL_REFRESH   "refresh"
#define LV_SYMBOL_RIGHT     "right"
#define LV_SYMBOL_SAVE      "save"
#define LV_SYMBOL_SHUFFLE   "shuffle"
#define LV_SYMBOL_SD_CARD   "sd-card"
#define LV_SYMBOL_SETTINGS  "settings"
#define LV_SYMBOL_STOP      "stop"
#define LV_SYMBOL_TRASH     "trash"
#define LV_SYMBOL_VOLUME_MAX "volume-max"
#define LV_SYMBOL_WARNING   "warning"
#define LV_SYMBOL_WIFI      "wifi"

/** @brief Return the fake active screen. */
lv_obj_t *lv_screen_active(void);
/** @brief Return the singleton fake display. */
lv_display_t *lv_display_get_default(void);
void lv_display_set_color_format(lv_display_t *display, lv_color_format_t format);
lv_color_format_t lv_display_get_color_format(lv_display_t *display);
void lv_draw_rgb565_swap(void *buffer, uint32_t pixels);
/** @brief Return the active screen for the fake display. */
lv_obj_t *lv_display_get_screen_active(lv_display_t *display);
/** @brief Return the top layer for the fake display. */
lv_obj_t *lv_display_get_layer_top(lv_display_t *display);
/** @brief Return the system layer for the fake display. */
lv_obj_t *lv_display_get_layer_sys(lv_display_t *display);
/** @brief Return the fake display's logical horizontal resolution. */
int32_t lv_display_get_horizontal_resolution(const lv_display_t *display);
/** @brief Return the fake display's logical vertical resolution. */
int32_t lv_display_get_vertical_resolution(const lv_display_t *display);
/** @brief Load a fake screen immediately. */
void lv_screen_load(lv_obj_t *screen);
/** @brief Load a fake screen with an LVGL 9.5 screen transition. */
void lv_screen_load_anim(lv_obj_t *screen, lv_screen_load_anim_t animation,
                         uint32_t time, uint32_t delay, bool auto_delete);
/** @brief Return the persistent fake top layer. */
lv_obj_t *lv_layer_top(void);
/** @brief Return the persistent fake system layer. */
lv_obj_t *lv_layer_sys(void);
/** @brief Create a fake generic object. */
lv_obj_t *lv_obj_create(lv_obj_t *parent);
/** @brief Create a fake button. */
lv_obj_t *lv_button_create(lv_obj_t *parent);
/** @brief Create a fake label. */
lv_obj_t *lv_label_create(lv_obj_t *parent);
/** @brief Create a fake slider. */
lv_obj_t *lv_slider_create(lv_obj_t *parent);
/** @brief Create a fake Switch object. */
lv_obj_t *lv_switch_create(lv_obj_t *parent);
/** @brief Create a fake progress bar. */
lv_obj_t *lv_bar_create(lv_obj_t *parent);
/** @brief Create a fake line chart. */
lv_obj_t *lv_chart_create(lv_obj_t *parent);
/** @brief Create a fake tileview. */
lv_obj_t *lv_tileview_create(lv_obj_t *parent);
/** @brief Add a fake tile to a tileview. */
lv_obj_t *lv_tileview_add_tile(lv_obj_t *tileview, uint8_t col_id,
                               uint8_t row_id, lv_dir_t direction);
/** @brief Select a fake tile by grid position. */
void lv_tileview_set_tile_by_index(lv_obj_t *tileview, uint32_t col_id,
                                   uint32_t row_id, lv_anim_enable_t anim_en);
/** @brief Return the active fake tile. */
lv_obj_t *lv_tileview_get_tile_active(lv_obj_t *tileview);
/** @brief Create a fake scale. */
lv_obj_t *lv_scale_create(lv_obj_t *parent);
void lv_scale_set_mode(lv_obj_t *scale, lv_scale_mode_t mode);
void lv_scale_set_total_tick_count(lv_obj_t *scale, uint32_t count);
void lv_scale_set_major_tick_every(lv_obj_t *scale, uint32_t every);
void lv_scale_set_label_show(lv_obj_t *scale, bool show);
void lv_scale_set_range(lv_obj_t *scale, int32_t minimum, int32_t maximum);
void lv_scale_set_angle_range(lv_obj_t *scale, uint32_t angle);
void lv_scale_set_rotation(lv_obj_t *scale, int32_t rotation);
void lv_scale_set_line_needle_value(lv_obj_t *scale, lv_obj_t *needle,
                                    int32_t length, int32_t value);
/** @brief Create a fake Canvas. */
lv_obj_t *lv_canvas_create(lv_obj_t *parent);
/** @brief Create a fake QR code object. */
lv_obj_t *lv_qrcode_create(lv_obj_t *parent);
void lv_qrcode_set_size(lv_obj_t *object, int32_t size);
void lv_qrcode_set_dark_color(lv_obj_t *object, lv_color_t color);
void lv_qrcode_set_light_color(lv_obj_t *object, lv_color_t color);
void lv_qrcode_set_quiet_zone(lv_obj_t *object, bool enabled);
lv_result_t lv_qrcode_update(lv_obj_t *object, const void *data,
                             uint32_t data_length);
/** @brief Create a fake Image. */
lv_obj_t *lv_image_create(lv_obj_t *parent);
/** @brief Bind a static fake draw buffer to a Canvas. */
void lv_canvas_set_draw_buf(lv_obj_t *canvas, lv_draw_buf_t *draw_buf);
/** @brief Fill a fake Canvas or QR code and scrub QR payload state. */
void lv_canvas_fill_bg(lv_obj_t *canvas, lv_color_t color, lv_opa_t opacity);
/** @brief Bind a fake Image to a draw buffer or other source. */
void lv_image_set_src(lv_obj_t *image, const void *source);
/** @brief No-op image cache invalidation for layout-only host tests. */
static inline void lv_image_cache_drop(const void *src)
{
    (void)src;
}
/** @brief No-op image scaling for layout-only host tests. */
static inline void lv_image_set_scale(lv_obj_t *image, uint32_t scale)
{
    (void)image;
    (void)scale;
}
/** @brief No-op image content alignment for layout-only host tests. */
static inline void lv_image_set_antialias(lv_obj_t *image, bool antialias)
{
    (void)image;
    (void)antialias;
}

static inline void lv_image_set_inner_align(lv_obj_t *image, int align)
{
    (void)image;
    (void)align;
}
/** @brief Initialize a caller-owned fake draw buffer. */
lv_result_t lv_draw_buf_init(lv_draw_buf_t *draw_buf, uint32_t width,
                             uint32_t height, lv_color_format_t color_format,
                             uint32_t stride, void *data, uint32_t data_size);
/** @brief Calculate the fake byte stride for a draw buffer width. */
uint32_t lv_draw_buf_width_to_stride(uint32_t width,
                                     lv_color_format_t color_format);
/** @brief Flush a fake draw buffer after direct pixel writes. */
void lv_draw_buf_flush_cache(lv_draw_buf_t *draw_buf, const void *area);
/** @brief Capture a fake object into an existing RGB draw buffer. */
lv_result_t lv_snapshot_take_to_draw_buf(lv_obj_t *object,
        lv_color_format_t color_format,
        lv_draw_buf_t *draw_buf);
/** @brief Delete a fake object. */
void lv_obj_delete(lv_obj_t *object);
/** @brief No-op deferred delete post for layout-only host tests. */
static inline void lv_obj_delete_async(lv_obj_t *object)
{
    (void)object;
}
/** @brief Delete all children from a fake object. */
void lv_obj_clean(lv_obj_t *object);
/** @brief Register a fake event callback. */
lv_event_dsc_t *lv_obj_add_event_cb(lv_obj_t *object,
                                    lv_event_cb_t callback,
                                    lv_event_code_t code, void *user_data);
/** @brief Remove one fake object event descriptor. */
bool lv_obj_remove_event_dsc(lv_obj_t *object, lv_event_dsc_t *descriptor);
/** @brief Remove all fake callbacks matching callback and user data. */
uint32_t lv_obj_remove_event_cb_with_user_data(lv_obj_t *object,
        lv_event_cb_t callback, void *user_data);
/** @brief Remove all fake callbacks matching callback. */
uint32_t lv_obj_remove_event_cb(lv_obj_t *object,
                                lv_event_cb_t callback);
/** @brief Add behavior flags to a fake object. */
void lv_obj_add_flag(lv_obj_t *object, lv_obj_flag_t flags);
/** @brief Remove behavior flags from a fake object. */
void lv_obj_remove_flag(lv_obj_t *object, lv_obj_flag_t flags);
/** @brief Set opaque fake object user data. */
void lv_obj_set_user_data(lv_obj_t *object, void *user_data);
/** @brief Return opaque fake object user data. */
void *lv_obj_get_user_data(lv_obj_t *object);
/** @brief Return whether all requested fake object flags are set. */
bool lv_obj_has_flag(const lv_obj_t *object, lv_obj_flag_t flags);
typedef int lv_obj_class_t;
extern const lv_obj_class_t lv_button_class;
extern const lv_obj_class_t lv_switch_class;
bool lv_obj_has_class(const lv_obj_t *object, const lv_obj_class_t *type);
/** @brief Set one of the four user-reserved fake object flags. */
static inline void lv_obj_set_user_flag(lv_obj_t *object, uint32_t bit,
                                        bool enabled)
{
    const uint32_t flag = (uint32_t)1U << (27U + bit);
    if (enabled)
    {
        lv_obj_add_flag(object, flag);
    }
    else
    {
        lv_obj_remove_flag(object, flag);
    }
}
/** @brief Read one of the four user-reserved fake object flags. */
static inline bool lv_obj_get_user_flag(lv_obj_t *object, uint32_t bit)
{
    return lv_obj_has_flag(object, (uint32_t)1U << (27U + bit));
}
/* LVGL 9.6 dedicated per-flag setters/is_ helpers on the fake object. */
#define MT_FAKE_FLAG_SETTER(name, flag) \
    static inline void lv_obj_set_##name(lv_obj_t *object, bool en) \
    { \
        if (en) \
        { \
            lv_obj_add_flag(object, flag); \
        } \
        else \
        { \
            lv_obj_remove_flag(object, flag); \
        } \
    }
MT_FAKE_FLAG_SETTER(hidden, LV_OBJ_FLAG_HIDDEN)
MT_FAKE_FLAG_SETTER(clickable, LV_OBJ_FLAG_CLICKABLE)
MT_FAKE_FLAG_SETTER(click_focusable, LV_OBJ_FLAG_CLICK_FOCUSABLE)
MT_FAKE_FLAG_SETTER(scrollable, LV_OBJ_FLAG_SCROLLABLE)
MT_FAKE_FLAG_SETTER(scroll_elastic, LV_OBJ_FLAG_SCROLL_ELASTIC)
MT_FAKE_FLAG_SETTER(scroll_momentum, LV_OBJ_FLAG_SCROLL_MOMENTUM)
MT_FAKE_FLAG_SETTER(scroll_chain, LV_OBJ_FLAG_SCROLL_CHAIN)
MT_FAKE_FLAG_SETTER(scroll_chain_hor, LV_OBJ_FLAG_SCROLL_CHAIN_HOR)
MT_FAKE_FLAG_SETTER(scroll_chain_ver, LV_OBJ_FLAG_SCROLL_CHAIN_VER)
MT_FAKE_FLAG_SETTER(scroll_with_arrow, LV_OBJ_FLAG_SCROLL_WITH_ARROW)
MT_FAKE_FLAG_SETTER(snappable, LV_OBJ_FLAG_SNAPPABLE)
MT_FAKE_FLAG_SETTER(press_lock, LV_OBJ_FLAG_PRESS_LOCK)
MT_FAKE_FLAG_SETTER(event_bubble, LV_OBJ_FLAG_EVENT_BUBBLE)
MT_FAKE_FLAG_SETTER(gesture_bubble, LV_OBJ_FLAG_GESTURE_BUBBLE)
MT_FAKE_FLAG_SETTER(ignore_layout, LV_OBJ_FLAG_IGNORE_LAYOUT)
MT_FAKE_FLAG_SETTER(floating, LV_OBJ_FLAG_FLOATING)
MT_FAKE_FLAG_SETTER(overflow_visible, LV_OBJ_FLAG_OVERFLOW_VISIBLE)
#undef MT_FAKE_FLAG_SETTER
#define MT_FAKE_FLAG_IS(name, flag) \
    static inline bool lv_obj_is_##name(const lv_obj_t *object) \
    { \
        return lv_obj_has_flag(object, flag); \
    }
MT_FAKE_FLAG_IS(hidden, LV_OBJ_FLAG_HIDDEN)
MT_FAKE_FLAG_IS(clickable, LV_OBJ_FLAG_CLICKABLE)
MT_FAKE_FLAG_IS(scrollable, LV_OBJ_FLAG_SCROLLABLE)
MT_FAKE_FLAG_IS(overflow_visible, LV_OBJ_FLAG_OVERFLOW_VISIBLE)
#undef MT_FAKE_FLAG_IS
/* The forecast page needs a real vertical offset model to prove that a
 * snapshot rebuild preserves the user's list position. Keep these out of the
 * inline no-op set so tests can observe the actual value. */
void lv_obj_scroll_to_y(lv_obj_t *object, int32_t y, int anim);
void lv_obj_scroll_to_view(lv_obj_t *object, int anim);
void lv_obj_scroll_to_view_recursive(lv_obj_t *object, int anim);
/** @brief Add state flags to a fake object. */
void lv_obj_add_state(lv_obj_t *object, lv_state_t state);
void lv_obj_set_state(lv_obj_t *object, lv_state_t state, bool value);
/** @brief Remove state flags from a fake object. */
void lv_obj_remove_state(lv_obj_t *object, lv_state_t state);
/** @brief Return whether all requested fake object states are set. */
bool lv_obj_has_state(const lv_obj_t *object, lv_state_t state);
/** @brief Return whether a fake object remains valid. */
bool lv_obj_is_valid(const lv_obj_t *object);
/** @brief Return a fake object's parent. */
lv_obj_t *lv_obj_get_parent(const lv_obj_t *object);
/** @brief Reparent a fake object, moving it to the top of the new siblings. */
void lv_obj_set_parent(lv_obj_t *object, lv_obj_t *parent);
/** @brief Return a fake object's display. */
lv_display_t *lv_obj_get_display(const lv_obj_t *object);
/** @brief Return a child in fake display stacking order. */
lv_obj_t *lv_obj_get_child(const lv_obj_t *object, int32_t index);
/** @brief Return a fake object's direct child count. */
uint32_t lv_obj_get_child_count(const lv_obj_t *object);
/** @brief Resolve pending fake layouts. */
void lv_obj_update_layout(const lv_obj_t *object);
/** @brief Move an object within its fake parent stacking order. */
void lv_obj_move_to_index(lv_obj_t *object, int32_t index);
/** @brief Set a fake object's position. */
void lv_obj_set_pos(lv_obj_t *object, int32_t x, int32_t y);
/** @brief Set a fake object's horizontal position. */
void lv_obj_set_x(lv_obj_t *object, int32_t x);
/** @brief Set a fake object's vertical position. */
void lv_obj_set_y(lv_obj_t *object, int32_t y);
/** @brief Return a fake object's horizontal position. */
int32_t lv_obj_get_x(const lv_obj_t *object);
/** @brief Return a fake object's vertical position. */
int32_t lv_obj_get_y(const lv_obj_t *object);
/** @brief Set a fake object's dimensions. */
void lv_obj_set_size(lv_obj_t *object, int32_t width, int32_t height);
/** @brief Set a fake object's width. */
void lv_obj_set_width(lv_obj_t *object, int32_t width);
/** @brief Set a fake object's height. */
void lv_obj_set_height(lv_obj_t *object, int32_t height);
/** @brief Return a fake object's width. */
int32_t lv_obj_get_width(const lv_obj_t *object);
/** @brief Return a fake object's width style value. */
int32_t lv_obj_get_style_width(const lv_obj_t *object, lv_part_t part);
/** @brief Return a fake object's column gap style value. */
int32_t lv_obj_get_style_pad_column(const lv_obj_t *object, lv_part_t part);
/** @brief Read the main object's edge padding. */
int32_t lv_obj_get_style_pad_left(const lv_obj_t *object, lv_part_t part);
int32_t lv_obj_get_style_pad_right(const lv_obj_t *object, lv_part_t part);
int32_t lv_obj_get_style_pad_top(const lv_obj_t *object, lv_part_t part);
int32_t lv_obj_get_style_pad_bottom(const lv_obj_t *object, lv_part_t part);
/** @brief Return a fake object's content width (its width). */
int32_t lv_obj_get_content_width(const lv_obj_t *object);
/** @brief Coarse glyph advance: nine pixels per glyph, as lv_text_get_size. */
/** @brief Fake line height; matches the coarse lv_text_get_size model. */
static inline int32_t lv_font_get_line_height(const lv_font_t *font)
{
    (void)font;
    return 28;
}
int32_t lv_font_get_glyph_width(const lv_font_t *font, uint32_t letter,
                                uint32_t letter_next);
/** @brief Return the font recorded for a fake object. */
const lv_font_t *lv_obj_get_style_text_font(const lv_obj_t *object,
        lv_style_selector_t selector);
/** @brief Return a fake object's text letter spacing (always zero). */
int32_t lv_obj_get_style_text_letter_space(const lv_obj_t *object,
        lv_style_selector_t selector);
/** @brief Return a fake object's height. */
int32_t lv_obj_get_height(const lv_obj_t *object);
/** @brief Fill the fake object's absolute coordinates. */
void lv_obj_get_coords(const lv_obj_t *object, lv_area_t *coords);
/** @brief Return a fake area width. */
int32_t lv_area_get_width(const lv_area_t *area);
/** @brief Return a fake area height. */
int32_t lv_area_get_height(const lv_area_t *area);
/** @brief Fake draw descriptor base. */
typedef struct lv_draw_dsc_base_t
{
    lv_layer_t *layer;
} lv_draw_dsc_base_t;
/** @brief Image source passed by a custom drawing callback. */
typedef struct lv_draw_image_dsc_t
{
    const void *src;
} lv_draw_image_dsc_t;
/** @brief Initialize the fake image draw descriptor. */
static inline void lv_draw_image_dsc_init(lv_draw_image_dsc_t *dsc)
{
    dsc->src = NULL;
}
/** @brief Layout tests leave pixel drawing to the simulator. */
static inline void lv_draw_image(lv_layer_t *layer, const lv_draw_image_dsc_t *dsc,
                                 const lv_area_t *coords)
{
    (void)layer;
    (void)dsc;
    (void)coords;
}
/** @brief Compass needle geometry. Pixel drawing belongs to the simulator. */
typedef struct lv_draw_triangle_dsc_t
{
    lv_point_precise_t p[3];
    lv_color_t color;
} lv_draw_triangle_dsc_t;

/** @brief Initialize a fake triangle descriptor. */
static inline void lv_draw_triangle_dsc_init(lv_draw_triangle_dsc_t *dsc)
{
    *dsc = (lv_draw_triangle_dsc_t)
    {
        0
    };
}

/** @brief Ignore pixel output in the layout fixture. */
static inline void lv_draw_triangle(lv_layer_t *layer, const lv_draw_triangle_dsc_t *dsc)
{
    (void)layer;
    (void)dsc;
}

/** @brief Line geometry for battery trends. */
typedef struct lv_draw_line_dsc_t
{
    lv_point_precise_t p1;
    lv_point_precise_t p2;
    lv_color_t color;
    int32_t width;
    bool round_start;
    bool round_end;
} lv_draw_line_dsc_t;

/** @brief Initialize the fake line descriptor. */
static inline void lv_draw_line_dsc_init(lv_draw_line_dsc_t *dsc)
{
    *dsc = (lv_draw_line_dsc_t)
    {
        0
    };
}

/** @brief Leave pixel output to the simulator. */
static inline void lv_draw_line(lv_layer_t *layer, const lv_draw_line_dsc_t *dsc)
{
    (void)layer;
    (void)dsc;
}

/** @brief Fake rectangle draw descriptor used by the weather background. */
typedef struct lv_draw_rect_dsc_t
{
    lv_draw_dsc_base_t base;
    int32_t radius;
    lv_opa_t bg_opa;
    lv_color_t bg_color;
} lv_draw_rect_dsc_t;
/** @brief Initialize a fake rectangle draw descriptor. */
void lv_draw_rect_dsc_init(lv_draw_rect_dsc_t *dsc);
/** @brief No-op rectangle draw for layout-only host tests. */
void lv_draw_rect(lv_layer_t *layer, const lv_draw_rect_dsc_t *dsc,
                  const lv_area_t *coords);
/** @brief Set a fake object's inherited opacity. */
void lv_obj_set_style_opa(lv_obj_t *object, lv_opa_t opacity,
                          lv_style_selector_t selector);
/** @brief Return a fake object's inherited opacity. */
lv_opa_t lv_obj_get_style_opa(const lv_obj_t *object, lv_part_t part);
/** @brief Set a fake object's background opacity. */
void lv_obj_set_style_bg_opa(lv_obj_t *object, lv_opa_t opacity,
                             lv_style_selector_t selector);
/** @brief Return a fake object's background opacity. */
lv_opa_t lv_obj_get_style_bg_opa(const lv_obj_t *object, lv_part_t part);
/** @brief Set a fake object's text opacity. */
void lv_obj_set_style_text_opa(lv_obj_t *object, lv_opa_t opacity,
                               lv_style_selector_t selector);
/** @brief Set the recolor used to render an A8 Canvas. */
void lv_obj_set_style_image_recolor(lv_obj_t *object, lv_color_t color,
                                    lv_style_selector_t selector);
/** @brief Set the recolor opacity used to render an image. */
void lv_obj_set_style_image_recolor_opa(lv_obj_t *object, lv_opa_t opacity,
                                        lv_style_selector_t selector);
/** @brief Set the fixed image opacity used to render a Canvas. */
void lv_obj_set_style_image_opa(lv_obj_t *object, lv_opa_t opacity,
                                lv_style_selector_t selector);
/** @brief Return a fake object's image opacity. */
lv_opa_t lv_obj_get_style_image_opa(const lv_obj_t *object, lv_part_t part);
/** @brief Remove all fake object styles. */
void lv_obj_remove_style_all(lv_obj_t *object);
/** @brief Record invalidation of a fake object. */
void lv_obj_invalidate(lv_obj_t *object);

/** @brief Layout-only tests record invalidation at object granularity. */
static inline lv_result_t lv_obj_invalidate_area(const lv_obj_t *object, const lv_area_t *area)
{
    (void)area;
    lv_obj_invalidate((lv_obj_t *)object);
    return LV_RESULT_OK;
}

/** @brief Return a fake event code. */
lv_event_code_t lv_event_get_code(lv_event_t *event);
/** @brief Return fake event user data. */
void *lv_event_get_user_data(lv_event_t *event);
/** @brief Return the fake event target. */
lv_obj_t *lv_event_get_target(lv_event_t *event);
/** @brief Return the fake event target as an object. */
lv_obj_t *lv_event_get_target_obj(lv_event_t *event);
/** @brief Return a fake event's current target as an object. */
lv_obj_t *lv_event_get_current_target_obj(lv_event_t *event);
/** @brief Return the fake draw layer for a draw event. */
lv_layer_t *lv_event_get_layer(lv_event_t *event);
/** @brief Return the input device which generated a pointer event. */
lv_indev_t *lv_event_get_indev(lv_event_t *event);
/** @brief Return the fake event parameter. */
void *lv_event_get_param(lv_event_t *event);
/** @brief Stop dispatching the current fake event to later callbacks. */
void lv_event_stop_processing(lv_event_t *event);
/** @brief The host fixture dispatches events to the target only. */
static inline void lv_event_stop_bubbling(lv_event_t *event)
{
    (void)event;
}

/** @brief Return the input device currently dispatching an event. */
lv_indev_t *lv_indev_active(void);
/** @brief Return the object currently owning the active pointer press. */
lv_obj_t *lv_indev_get_active_obj(void);
/** @brief Register a callback on a fake input device. */
lv_event_dsc_t *lv_indev_add_event_cb(lv_indev_t *indev,
                                      lv_event_cb_t callback,
                                      lv_event_code_t code, void *user_data);
/** @brief Remove matching callbacks from a fake input device. */
uint32_t lv_indev_remove_event_cb_with_user_data(lv_indev_t *indev,
        lv_event_cb_t callback,
        void *user_data);
/** @brief Set the fake input device read callback. */
void lv_indev_set_read_cb(lv_indev_t *indev, lv_indev_read_cb_t read_cb);
/** @brief Return the fake input device read callback. */
lv_indev_read_cb_t lv_indev_get_read_cb(lv_indev_t *indev);
/** @brief Return the fake pointer's current logical point. */
void lv_indev_get_point(const lv_indev_t *indev, lv_point_t *point);
/** @brief Hit-test a subtree like LVGL's public indev search. */
lv_obj_t *lv_indev_search_obj(lv_obj_t *object, lv_point_t *point);
/** @brief Return the fake pointer's latest movement vector. */
void lv_indev_get_vect(const lv_indev_t *indev, lv_point_t *vector);
/** @brief Return the fake pointer's active scroll object. */
lv_obj_t *lv_indev_get_scroll_obj(const lv_indev_t *indev);
/** @brief Return the fake pointer's current state. */
lv_indev_state_t lv_indev_get_state(const lv_indev_t *indev);
/** @brief Reset the fake input device and its active object. */
void lv_indev_reset(lv_indev_t *indev, lv_obj_t *object);
/** @brief Consume input events until the pointer is released. */
void lv_indev_wait_release(lv_indev_t *indev);
/** @brief Suppress widget delivery of the current input event. */
void lv_indev_stop_processing(lv_indev_t *indev);

/** @brief Set fake label text. */
void lv_label_set_text(lv_obj_t *label, const char *text);
/** @brief Return fake label text. */
const char *lv_label_get_text(const lv_obj_t *label);
/** @brief Virtual milliseconds advanced one second per host_lv_timer_step(). */
uint32_t lv_tick_get(void);
/** @brief Return elapsed ticks across timer rollover. */
static inline uint32_t lv_tick_elaps(uint32_t previous)
{
    return lv_tick_get() - previous;
}
/** @brief Set formatted fake label text. */
void lv_label_set_text_fmt(lv_obj_t *label, const char *format, ...);
/** @brief Record a fake label's overflow mode. */
void lv_label_set_long_mode(lv_obj_t *label, int mode);
/** @brief Record an explicitly assigned fake text font. */
void lv_obj_set_style_text_font(lv_obj_t *object, const lv_font_t *font,
                                lv_style_selector_t selector);
/** @brief Set fake progress-bar range. */
void lv_bar_set_range(lv_obj_t *bar, int32_t minimum, int32_t maximum);
/** @brief Set fake progress-bar value. */
void lv_bar_set_value(lv_obj_t *bar, int32_t value, int animation);
/** @brief Set the fake range-bar start value. */
void lv_bar_set_start_value(lv_obj_t *bar, int32_t value, int animation);
/** @brief Select the fake progress-bar mode. */
void lv_bar_set_mode(lv_obj_t *bar, int mode);
/** @brief Select a fake chart type. */
void lv_chart_set_type(lv_obj_t *chart, int type);
/** @brief Set the number of fake chart points. */
void lv_chart_set_point_count(lv_obj_t *chart, uint32_t count);
/** @brief Set the fake chart's vertical range. */
void lv_chart_set_axis_range(lv_obj_t *chart, int axis, int32_t minimum,
                             int32_t maximum);
/** @brief Configure fake chart division lines. */
void lv_chart_set_div_line_count(lv_obj_t *chart, uint32_t horizontal,
                                 uint32_t vertical);
/** @brief Add a fake chart series. */
lv_chart_series_t *lv_chart_add_series(lv_obj_t *chart, lv_color_t color,
                                       int axis);
/** @brief Append a value to a fake chart series. */
void lv_chart_set_next_value(lv_obj_t *chart, lv_chart_series_t *series,
                             int32_t value);
/** @brief Set fake slider range. */
void lv_slider_set_range(lv_obj_t *slider, int32_t minimum, int32_t maximum);
/** @brief Set fake slider value. */
void lv_slider_set_value(lv_obj_t *slider, int32_t value, int animation);
/** @brief Return fake slider value. */
int32_t lv_slider_get_value(lv_obj_t *slider);

/** @brief Create a periodic fake LVGL timer. */
lv_timer_t *lv_timer_create(lv_timer_cb_t callback, uint32_t period,
                            void *user_data);
/** @brief Delete a fake LVGL timer. */
void lv_timer_delete(lv_timer_t *timer);
/** @brief Pause a fake LVGL timer. */
void lv_timer_pause(lv_timer_t *timer);
/** @brief Resume a fake LVGL timer. */
void lv_timer_resume(lv_timer_t *timer);
/** @brief Set a fake LVGL timer's period. */
void lv_timer_set_period(lv_timer_t *timer, uint32_t period);
/** @brief Mark a fake LVGL timer ready to run. */
void lv_timer_ready(lv_timer_t *timer);
/** @brief Return fake timer user data. */
void *lv_timer_get_user_data(lv_timer_t *timer);
/** @brief Reset a fake LVGL timer's elapsed interval. */
void lv_timer_reset(lv_timer_t *timer);

/** @brief Find a running fake animation for a variable. */
lv_anim_t *lv_anim_get(void *variable, lv_anim_exec_xcb_t execute_callback);
/** @brief Delete matching fake animations. */
bool lv_anim_delete(void *variable, lv_anim_exec_xcb_t execute_callback);
/** @brief Initialize a generic fake animation descriptor. */
void lv_anim_init(lv_anim_t *animation);
/** @brief Set a generic fake animation target variable. */
void lv_anim_set_var(lv_anim_t *animation, void *variable);
/** @brief Set a generic fake animation value callback. */
void lv_anim_set_exec_cb(lv_anim_t *animation,
                         lv_anim_exec_xcb_t execute_callback);
/** @brief Set generic fake animation endpoints. */
void lv_anim_set_values(lv_anim_t *animation, int32_t start_value,
                        int32_t end_value);
/** @brief Set generic fake animation duration. */
void lv_anim_set_duration(lv_anim_t *animation, uint32_t duration);
/** @brief Set generic fake animation completion callback. */
void lv_anim_set_completed_cb(lv_anim_t *animation,
                              lv_anim_completed_cb_t completed_callback);
/** @brief Select whether a generic animation applies its initial value. */
void lv_anim_set_early_apply(lv_anim_t *animation, bool enabled);
/** @brief Select the interpolation path of a generic fake animation. */
void lv_anim_set_path_cb(lv_anim_t *animation, lv_anim_path_cb_t path_callback);
/** @brief Linear fake animation path. */
int32_t lv_anim_path_linear(const lv_anim_t *animation);
/** @brief Ease-in fake animation path. */
int32_t lv_anim_path_ease_in(const lv_anim_t *animation);
/** @brief Ease-out fake animation path. */
int32_t lv_anim_path_ease_out(const lv_anim_t *animation);
/** @brief Start a generic fake animation or return NULL on injected failure. */
lv_anim_t *lv_anim_start(const lv_anim_t *animation);
/** @brief Refresh and complete fake animations whose active time elapsed. */
void lv_anim_refr_now(void);

/** @brief Host-only object state used to inspect snapshot overlays. */
typedef struct host_lv_object_snapshot
{
    const lv_obj_t *object;
    const lv_obj_t *parent;
    bool live;
    bool image;
    const void *image_source;
    lv_obj_flag_t flags;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    lv_opa_t opacity;
    lv_opa_t background_opacity;
} host_lv_object_snapshot_t;

/** @brief Host-only heap-capability allocation request captured by the fake. */
typedef struct host_lv_snapshot_allocation_call
{
    size_t alignment;
    size_t count;
    size_t size;
    uint32_t caps;
    bool succeeded;
} host_lv_snapshot_allocation_call_t;

/** @brief Configure host-only failures for snapshot-transition tests. */
void host_lv_snapshot_fail_next_allocations(unsigned count);
void host_lv_snapshot_fail_allocation_after(unsigned successful_allocations);
void host_lv_snapshot_fail_next_draw_buffer_initializations(unsigned count);
void host_lv_snapshot_fail_next_captures(unsigned count);
void host_lv_snapshot_fail_capture_after(unsigned successful_captures);
void host_lv_snapshot_fail_next_object_creations(unsigned count);
void host_lv_snapshot_fail_object_creation_after(unsigned successful_creations);
void host_lv_snapshot_fail_next_animation_starts(unsigned count);
/** @brief Fail upcoming native screen-animation starts before activation. */
void host_lv_fail_next_screen_animation_starts(unsigned count);
/** @brief Fail upcoming screen object creations without affecting children. */
void host_lv_fail_next_screen_creations(unsigned count);
void host_lv_snapshot_fail_next_screen_loads(unsigned count);
/** @brief Fail one screen load after the requested successful loads. */
void host_lv_fail_screen_load_after(unsigned successful_loads);
/** @brief Return host-only snapshot capture information. */
size_t host_lv_snapshot_capture_count(void);
bool host_lv_snapshot_capture_at(size_t index, const lv_obj_t **object,
                                 bool *input_blocked, bool *object_active);
/** @brief Return snapshot overlay children in display stacking order. */
size_t host_lv_object_child_count(const lv_obj_t *parent);
bool host_lv_object_child_snapshot(const lv_obj_t *parent, size_t index,
                                   host_lv_object_snapshot_t *snapshot);
/** @brief Return the number of live host-only generic animations. */
size_t host_lv_generic_animation_count(void);
/** @brief Return the number of generic animations successfully started. */
size_t host_lv_generic_animation_start_count(void);
/** @brief Return the number of generic animations that reached completion. */
size_t host_lv_generic_animation_completion_count(void);
/** @brief Return the value applied immediately before a generic completion. */
bool host_lv_generic_animation_completion_value_at(size_t index,
        int32_t *value);
/** @brief Advance all host-only generic animations by a fixed time span. */
void host_lv_advance_generic_animations(uint32_t elapsed_ms);
/** @brief Complete all host-only generic animations synchronously. */
void host_lv_complete_generic_animations(void);
/** @brief Host heap-capability compatibility for snapshot buffer ownership. */
void *host_lv_heap_caps_aligned_calloc(size_t alignment, size_t count,
                                       size_t size, uint32_t caps);
void host_lv_heap_caps_free(void *pointer);
/** @brief Return the number of live snapshot PSRAM allocations. */
size_t host_lv_snapshot_live_allocation_count(void);
/** @brief Return bytes held by live snapshot PSRAM allocations. */
size_t host_lv_snapshot_live_allocation_bytes(void);
/** @brief Return the number of snapshot allocation requests captured. */
size_t host_lv_snapshot_allocation_call_count(void);
/** @brief Return one captured snapshot allocation request. */
bool host_lv_snapshot_allocation_call_at(
    size_t index, host_lv_snapshot_allocation_call_t *call);

/** @brief Convert a host RGB value to the fake LVGL color type. */
static inline lv_color_t lv_color_hex(uint32_t color)
{
    return color;
}

/** @brief Return the fake LVGL black color. */
static inline lv_color_t lv_color_black(void)
{
    return 0U;
}

/** @brief Return the fake LVGL white color. */
static inline lv_color_t lv_color_white(void)
{
    return UINT32_C(0xFFFFFF);
}

/**
 * @brief Generate no-op LVGL compatibility functions for layout-only tests.
 * @note Generated names intentionally mirror the external LVGL API.
 */
#define HOST_LV_NOOP_2(name, type1, type2) \
    static inline void name(type1 first, type2 second) \
    { \
        (void)first; \
        (void)second; \
    }

#define HOST_LV_NOOP_3(name, type1, type2, type3) \
    static inline void name(type1 first, type2 second, type3 third) \
    { \
        (void)first; \
        (void)second; \
        (void)third; \
    }

#define HOST_LV_NOOP_4(name, type1, type2, type3, type4) \
    static inline void name(type1 first, type2 second, type3 third, type4 fourth) \
    { \
        (void)first; \
        (void)second; \
        (void)third; \
        (void)fourth; \
    }

/** @brief Select a fake object's flex flow for scroll-bound calculations. */
void lv_obj_set_flex_flow(lv_obj_t *object, int flow);
/** @brief Record a fake object's flex-grow factor. */
void lv_obj_set_flex_grow(lv_obj_t *object, int grow);
void lv_obj_set_scroll_dir(lv_obj_t *object, int dir);
/** @brief Return the fake object's scroll direction. */
int lv_obj_get_scroll_dir(const lv_obj_t *object);
/** @brief Return the fake object's horizontal scroll offset. */
int32_t lv_obj_get_scroll_x(const lv_obj_t *object);
/** @brief Return the fake object's bounded vertical scroll offset. */
int32_t lv_obj_get_scroll_y(const lv_obj_t *object);
/** @brief Return the fake object's remaining downward scroll range. */
int32_t lv_obj_get_scroll_bottom(const lv_obj_t *object);
/** @brief Set the positive viewport height used for fake flex scroll bounds. */
void host_lv_set_layout_viewport_height(int32_t height);
/** @brief Return the exact vertical target passed to the latest scroll call. */
bool host_lv_object_requested_scroll_y(const lv_obj_t *object,
                                       int32_t *scroll_y);
/** @brief Scroll the fake object; anim == 0 applies instantly. */
void lv_obj_scroll_to_x(lv_obj_t *object, int32_t x, int anim);
/** @brief Return the fake scroll animation target and current offset. */
void lv_obj_get_scroll_end(lv_obj_t *object, lv_point_t *end);
/** @brief Stop any pending fake scroll animation. */
void lv_obj_stop_scroll_anim(const lv_obj_t *object);
/** @brief Return whether the fake object has a pending scroll animation. */
bool lv_obj_is_scrolling(const lv_obj_t *object);
HOST_LV_NOOP_2(lv_obj_set_scrollbar_mode, lv_obj_t *, int)
HOST_LV_NOOP_2(lv_textarea_set_password_bullet, lv_obj_t *, const char *)
HOST_LV_NOOP_3(lv_obj_set_style_bg_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_border_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_border_post, lv_obj_t *, bool, int)
HOST_LV_NOOP_3(lv_obj_set_style_border_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_border_side, lv_obj_t *, int, int)
void lv_obj_set_style_pad_all(lv_obj_t *object, int32_t pad, int selector);
void lv_obj_set_style_pad_bottom(lv_obj_t *object, int32_t pad,
                                 int selector);
void lv_obj_set_style_pad_column(lv_obj_t *object, int32_t pad,
                                 int selector);
HOST_LV_NOOP_3(lv_obj_set_style_pad_gap, lv_obj_t *, int32_t, int)
void lv_obj_set_style_pad_left(lv_obj_t *object, int32_t pad, int selector);
void lv_obj_set_style_pad_right(lv_obj_t *object, int32_t pad, int selector);
HOST_LV_NOOP_3(lv_obj_set_style_width, lv_obj_t *, int32_t, int)
void lv_obj_set_style_pad_row(lv_obj_t *object, int32_t pad, int selector);
void lv_obj_set_style_pad_top(lv_obj_t *object, int32_t pad, int selector);
HOST_LV_NOOP_3(lv_obj_set_style_radius, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_translate_y, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_shadow_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_shadow_opa, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_obj_set_style_outline_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_outline_pad, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_outline_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_outline_opa, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_obj_fade_out, lv_obj_t *, uint32_t, uint32_t)
HOST_LV_NOOP_3(lv_obj_fade_in, lv_obj_t *, uint32_t, uint32_t)
HOST_LV_NOOP_3(lv_obj_set_style_transform_height, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_transform_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_text_align, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_obj_set_style_text_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_text_line_space, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_text_letter_space, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_anim_duration, lv_obj_t *, uint32_t, int)
void lv_obj_set_style_max_height(lv_obj_t *object, int32_t height,
                                 int selector);
HOST_LV_NOOP_3(lv_obj_set_style_max_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_min_width, lv_obj_t *, int32_t, int)
void lv_obj_set_style_min_height(lv_obj_t *object, int32_t height,
                                 int selector);
HOST_LV_NOOP_3(lv_obj_set_style_arc_rounded, lv_obj_t *, bool, int)
HOST_LV_NOOP_4(lv_obj_align, lv_obj_t *, int, int32_t, int32_t)
HOST_LV_NOOP_2(lv_obj_set_align, lv_obj_t *, int)
HOST_LV_NOOP_4(lv_obj_set_flex_align, lv_obj_t *, int, int, int)
void lv_obj_set_style_pad_hor(lv_obj_t *object, int32_t pad, int selector);
void lv_obj_set_style_pad_ver(lv_obj_t *object, int32_t pad, int selector);
HOST_LV_NOOP_3(lv_obj_set_style_border_opa, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_obj_set_style_clip_corner, lv_obj_t *, bool, int)
HOST_LV_NOOP_3(lv_obj_set_style_arc_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_arc_opa, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_obj_set_style_arc_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_3(lv_obj_remove_style, lv_obj_t *, const void *, int)
HOST_LV_NOOP_3(lv_arc_set_bg_angles, lv_obj_t *, int, int)
HOST_LV_NOOP_3(lv_arc_set_angles, lv_obj_t *, int, int)
HOST_LV_NOOP_2(lv_arc_set_rotation, lv_obj_t *, int)
HOST_LV_NOOP_3(lv_line_set_points, lv_obj_t *, const lv_point_precise_t *, uint32_t)
HOST_LV_NOOP_3(lv_line_set_points_mutable, lv_obj_t *, lv_point_precise_t *, uint32_t)
HOST_LV_NOOP_3(lv_obj_set_style_line_width, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_length, lv_obj_t *, int32_t, int)
HOST_LV_NOOP_3(lv_roller_set_options, lv_obj_t *, const char *, int)
HOST_LV_NOOP_2(lv_roller_set_visible_row_count, lv_obj_t *, int)
HOST_LV_NOOP_3(lv_roller_set_selected, lv_obj_t *, uint32_t, int)
HOST_LV_NOOP_3(lv_obj_set_style_line_color, lv_obj_t *, lv_color_t, int)
HOST_LV_NOOP_2(lv_obj_set_ext_click_area, lv_obj_t *, int32_t)
/** @brief Apply the modelled subset of a shared style to a fake object. */
void lv_obj_add_style(lv_obj_t *object, const lv_style_t *style,
                      lv_style_selector_t selector);
static inline void lv_style_init(lv_style_t *style)
{
    if (style != NULL)
    {
        style->bg_opa = 0U;
        style->has_bg_opa = false;
    }
}
HOST_LV_NOOP_2(lv_style_set_bg_color, lv_style_t *, lv_color_t)
static inline void lv_style_set_bg_opa(lv_style_t *style, int opacity)
{
    if (style != NULL)
    {
        style->bg_opa = (uint8_t)opacity;
        style->has_bg_opa = true;
    }
}
HOST_LV_NOOP_2(lv_style_set_border_color, lv_style_t *, lv_color_t)
HOST_LV_NOOP_2(lv_style_set_border_opa, lv_style_t *, int)
HOST_LV_NOOP_2(lv_style_set_border_width, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_border_side, lv_style_t *, int)
HOST_LV_NOOP_2(lv_style_set_pad_all, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_bottom, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_column, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_gap, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_left, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_right, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_row, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_pad_top, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_radius, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_shadow_width, lv_style_t *, int32_t)
HOST_LV_NOOP_2(lv_style_set_text_align, lv_style_t *, int)
HOST_LV_NOOP_2(lv_style_set_text_color, lv_style_t *, lv_color_t)
HOST_LV_NOOP_2(lv_style_set_text_font, lv_style_t *, const lv_font_t *)
HOST_LV_NOOP_2(lv_style_set_text_line_space, lv_style_t *, int32_t)
lv_obj_t *lv_arc_create(lv_obj_t *parent);
lv_obj_t *lv_spinner_create(lv_obj_t *parent);
lv_obj_t *lv_line_create(lv_obj_t *parent);
lv_obj_t *lv_roller_create(lv_obj_t *parent);
/** @brief Return the fake object's index among its parent's children. */
uint32_t lv_obj_get_index(const lv_obj_t *object);
/** @brief Return the fake roller's selected option index. */
uint32_t lv_roller_get_selected(const lv_obj_t *object);
/** @brief Return the fake event's current target (same object, no bubbling). */
lv_obj_t *lv_event_get_current_target(lv_event_t *event);
/** @brief Dispatch an event to a fake object's matching bindings. */
lv_result_t lv_obj_send_event(lv_obj_t *object, lv_event_code_t code,
                              void *param);
/** @brief Align a fake object relative to another (no layout). */
static inline void lv_obj_align_to(lv_obj_t *object, const lv_obj_t *base,
                                   int align, int32_t x_ofs, int32_t y_ofs)
{
    (void)object;
    (void)base;
    (void)align;
    (void)x_ofs;
    (void)y_ofs;
}

/** @brief Async callback posted by lv_async_call. */
typedef void (*lv_async_cb_t)(void *user_data);
/** @brief Queue a fake async callback; drained by the host step pump. */
lv_result_t lv_async_call(lv_async_cb_t callback, void *user_data);
/** @brief Measure fake text: width = bytes * 9, height = 28. */
void lv_text_get_size(lv_point_t *size_res, const char *text,
                      const lv_font_t *font, int32_t letter_space,
                      int32_t line_space, int32_t max_width, int flag);
#define LV_TEXT_FLAG_NONE             0
#define LV_COORD_MAX                  32767

/** @brief Fake pinyin dictionary entry used by app_ui_ime. */
typedef struct lv_pinyin_dict_t
{
    const char *py;
    const char *py_mb;
} lv_pinyin_dict_t;

/** @brief Fake keyboard modes used by app_ui_ime. */
typedef enum lv_keyboard_mode_t
{
    LV_KEYBOARD_MODE_TEXT_LOWER = 0,
    LV_KEYBOARD_MODE_TEXT_UPPER,
    LV_KEYBOARD_MODE_SPECIAL,
    LV_KEYBOARD_MODE_NUMBER,
    LV_KEYBOARD_MODE_USER_1,
    LV_KEYBOARD_MODE_USER_2,
    LV_KEYBOARD_MODE_USER_3,
    LV_KEYBOARD_MODE_USER_4,
} lv_keyboard_mode_t;

/** @brief Fake pinyin IME modes used by app_ui_ime. */
typedef enum lv_ime_pinyin_mode_t
{
    LV_IME_PINYIN_MODE_K26 = 0,
    LV_IME_PINYIN_MODE_K9,
    LV_IME_PINYIN_MODE_K9_NUMBER,
} lv_ime_pinyin_mode_t;

#define LV_IME_PINYIN_CAND_TEXT_NUM 6

#define LV_TEXTAREA_CURSOR_LAST (-1)
/** @brief Create a fake text area. */
lv_obj_t *lv_textarea_create(lv_obj_t *parent);
/** @brief Replace a fake text area's text. */
void lv_textarea_set_text(lv_obj_t *object, const char *text);
/** @brief Append text to a fake text area. */
void lv_textarea_add_text(lv_obj_t *object, const char *text);
/** @brief Read a fake text area's text. */
const char *lv_textarea_get_text(const lv_obj_t *object);
/** @brief Set a fake text area's one-line mode. */
void lv_textarea_set_one_line(lv_obj_t *object, bool enabled);
/** @brief Set a fake text area's character limit. */
void lv_textarea_set_max_length(lv_obj_t *object, uint32_t length);
/** @brief Set a fake text area's password mode. */
void lv_textarea_set_password_mode(lv_obj_t *object, bool enabled);
/** @brief Set a fake text area's password reveal delay. */
void lv_textarea_set_password_show_time(lv_obj_t *object, uint32_t time_ms);
/** @brief Set a fake text area's placeholder. */
void lv_textarea_set_placeholder_text(lv_obj_t *object, const char *text);
/** @brief Set a fake text area's cursor position. */
void lv_textarea_set_cursor_pos(lv_obj_t *object, int32_t position);
/** @brief Read a fake text area's cursor position. */
uint32_t lv_textarea_get_cursor_pos(const lv_obj_t *object);
/** @brief Delete the character before the fake text area's cursor. */
void lv_textarea_delete_char(lv_obj_t *object);
void lv_textarea_cursor_left(lv_obj_t *object);
void lv_textarea_cursor_right(lv_obj_t *object);
/** @brief Create a fake keyboard. */
lv_obj_t *lv_keyboard_create(lv_obj_t *parent);
/** @brief Bind a fake keyboard to a text area. */
void lv_keyboard_set_textarea(lv_obj_t *keyboard, lv_obj_t *textarea);
/** @brief Set a fake keyboard's mode. */
void lv_keyboard_set_mode(lv_obj_t *keyboard, lv_keyboard_mode_t mode);
void lv_keyboard_set_map(lv_obj_t *keyboard, lv_keyboard_mode_t mode,
                         const char *const map[],
                         const lv_buttonmatrix_ctrl_t ctrl_map[]);
/** @brief Read a fake keyboard's mode. */
lv_keyboard_mode_t lv_keyboard_get_mode(const lv_obj_t *keyboard);
/** @brief Fake default keyboard event callback used as a removal marker. */
void lv_keyboard_def_event_cb(lv_event_t *event);
const char *lv_buttonmatrix_get_button_text(const lv_obj_t *object,
        uint32_t button_id);
uint32_t lv_buttonmatrix_get_selected_button(const lv_obj_t *object);
void lv_buttonmatrix_set_selected_button(lv_obj_t *object, uint32_t button_id);
/** @brief Create a fake pinyin IME. */
lv_obj_t *lv_ime_pinyin_create(lv_obj_t *parent);
/** @brief Bind a fake pinyin IME to a keyboard. */
void lv_ime_pinyin_set_keyboard(lv_obj_t *ime, lv_obj_t *keyboard);
/** @brief Assign a fake pinyin dictionary. */
void lv_ime_pinyin_set_dict(lv_obj_t *ime, lv_pinyin_dict_t *dict);
/** @brief Set a fake pinyin IME mode. */
void lv_ime_pinyin_set_mode(lv_obj_t *ime, lv_ime_pinyin_mode_t mode);
/** @brief Return a fake pinyin candidate panel. */
lv_obj_t *lv_ime_pinyin_get_cand_panel(lv_obj_t *ime);

/** @brief Center a fake object. */
static inline void lv_obj_center(lv_obj_t *object)
{
    (void)object;
}

#undef HOST_LV_NOOP_2
#undef HOST_LV_NOOP_3
#undef HOST_LV_NOOP_4

#ifdef __cplusplus
}
#endif /* __CROSS_LAYER_LVGL_H__ */

#endif
