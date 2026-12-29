#ifndef __CROSS_LAYER_RUNTIME_H__
#define __CROSS_LAYER_RUNTIME_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"

/** @brief Snapshot of one live object owned by the fake LVGL system layer. */
typedef struct host_lv_system_object_snapshot
{
    const lv_obj_t *object;
    bool visible;
    lv_obj_flag_t flags;
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
    lv_opa_t opacity;
    lv_opa_t background_opacity;
    lv_opa_t text_opacity;
    bool canvas;
    lv_color_format_t canvas_color_format;
    lv_color_t image_recolor;
    lv_opa_t image_opacity;
    uint32_t canvas_flush_count;
    uint32_t invalidation_count;
    const char *text;
    int label_long_mode;
    const char *identity;
} host_lv_system_object_snapshot_t;

/** @brief Reset all host service and LVGL fixtures. */
void host_runtime_reset(void);

/** @brief Attach a stable identity to one fake LVGL object. */
void host_lv_set_object_identity(lv_obj_t *object, const char *identity);
/** @brief Select whether the fake product supports CPU standby. */
void host_pm_set_standby_supported(bool supported);
void host_motion_set_supported(bool supported);
void host_haptics_set_supported(bool supported);
unsigned host_haptics_count(void);

uint32_t host_pm_display_hold_ms(void);

void host_onboarding_set_save_result(esp_err_t result);
/**
 * @brief Toggle all optional non-Wi-Fi service fakes.
 * @param available selects normal snapshots or unavailable responses.
 */
void host_optional_services_set_available(bool available);

/** @brief Return accepted weather refresh requests. */
unsigned host_weather_refresh_count(void);
/** @brief Return currently retained immutable weather snapshots. */
unsigned host_weather_snapshot_lease_count(void);
/** @brief Return all Weather snapshot acquisitions since the last reset. */
unsigned host_weather_snapshot_acquire_count(void);
/** @brief Select the result returned by weather manual refresh. */
void host_weather_set_refresh_result(esp_err_t result);
/** @brief Publish a new immutable weather snapshot with or without alerts. */
esp_err_t host_weather_publish(bool with_alert);
/** @brief Select dataset availability on the active weather snapshot. */
void host_weather_set_available_mask(uint32_t available_mask);
/** @brief Select current-observation freshness on the active snapshot. */
void host_weather_set_current_freshness(bool stale, bool expired);
/** @brief Select alert-dataset freshness on the active snapshot. */
void host_weather_set_alert_freshness(bool stale, bool expired);
/** @brief Replace the first alert's display type name on the active snapshot. */
void host_weather_set_alert_type_name(const char *type_name);
/** @brief Select whether the active weather snapshot's alert list is truncated. */
void host_weather_set_alert_truncated(bool truncated);
/**
 * @brief Limit the active hourly dataset.
 * @param count is the number of fixture entries to expose.
 */
void host_weather_set_hour_count(uint8_t count);
/** @brief Select hourly-forecast freshness on the active snapshot. */
void host_weather_set_hourly_freshness(bool stale, bool expired);
/** @brief Select daily-forecast freshness on the active snapshot. */
void host_weather_set_daily_freshness(bool stale, bool expired);
/** @brief Replace the active weather snapshot's display city. */
void host_weather_set_region(const char *region);
void host_weather_set_previous_location(bool previous);
void host_weather_set_city(const char *city);
/** @brief Replace the active weather snapshot's display district. */
void host_weather_set_district(const char *district);
/** @brief Toggle service-valid extreme values used by layout regression tests. */
void host_weather_set_layout_extremes(bool enabled);
/** @brief Select whether the active weather location is reused. */
void host_weather_set_location_reused(bool reused);
/** @brief Select the weather-service status and refresh retry delay. */
void host_weather_set_service_state(int state,
                                    uint32_t retry_after_seconds);
/** @brief Return whether the fake RTC alarm is currently enabled. */
bool host_time_alarm_is_enabled(void);
/**
 * @brief Override the local clock for time-dependent UI tests.
 * @param epoch is a Unix timestamp, zero for the default clock, or negative for invalid time.
 */
void host_time_set_local_epoch(int64_t epoch);
/**
 * @brief Change the clock source for a UI refresh.
 * @param quality The source to present.
 */
void host_time_set_quality(int quality);
/** @brief Return whether the fake SNTP request is owned by the clock page. */
bool host_time_sync_is_owned(void);
/** @brief Block or release the fake SNTP request inside its worker call. */
void host_time_sync_set_blocked(bool blocked);
/** @brief Return whether a blocked fake SNTP request has entered the service. */
bool host_time_sync_request_entered(void);
/**
 * @brief Publish one fake RTC alarm edge.
 * @param sequence is the nonzero alarm sequence.
 * @return ESP_OK when the event is admitted, otherwise an ESP-IDF error.
 */
esp_err_t host_time_publish_alarm(uint32_t sequence);
/** @brief Stop and join the mailbox worker task. */
void host_task_shutdown(void);

/** @brief Reset the fixed-capacity LVGL object model. */
void host_lv_reset(void);
/** @brief Return the singleton fake pointer input device. */
lv_indev_t *host_lv_pointer_indev(void);
/**
 * @brief Click the visible action containing an exact title.
 * @param title is the action label to match.
 * @return true when an action was clicked; false when not found.
 */
bool host_lv_click_action(const char *title);
/**
 * @brief Tap the visible action containing an exact title with a full event
 *        sequence matching LVGL's pointer model.
 *
 * Unlike host_lv_click_action(), this resets per-press state before emitting
 * CLICKED. Use it after a drag when the target's click guard depends on the
 * PRESSED to PRESSING transition.
 *
 * @param title is the action label to match.
 * @return true when a tap sequence was emitted; false when not found.
 */
bool host_lv_tap_action(const char *title);
/**
 * @brief Swipe up on the visible action containing an exact title.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_up_action(const char *title);
/**
 * @brief Swipe up with a horizontal wobble on the matching action.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_up_wobble_action(const char *title);
/**
 * @brief Swipe upward on the matching action with a horizontal-first arc.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_up_arc_action(const char *title);
/**
 * @brief Emit one coarse upward sample on the matching action.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_coarse_action(const char *title);
/**
 * @brief Swipe up briefly (below the close threshold) on the matching action.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_up_short_action(const char *title);
/**
 * @brief Swipe horizontally left on the matching action (page flip).
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_left_action(const char *title);
/**
 * @brief Swipe horizontally right on the matching action (page flip).
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_right_action(const char *title);
/**
 * @brief Two horizontal-dominant samples then a short upward endpoint.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_horiz_then_up_short_action(const char *title);
/**
 * @brief Two horizontal-dominant samples then an upward close endpoint.
 * @param title is the action label to match.
 * @return true when the swipe sequence was emitted; false when not found.
 */
bool host_lv_swipe_horiz_then_up_action(const char *title);
/** @brief Return how many times the fake pointer activated a scroll object. */
unsigned host_lv_scroll_takeover_count(void);
/** @brief Finish every pending fake scroll animation at its target. */
void host_lv_complete_scroll_animations(void);
/**
 * @brief Snapshot a fake object's scroll state.
 * @param object is the live fake object to snapshot.
 * @param scroll_x receives the current horizontal scroll offset.
 * @param target_x receives the pending animation target offset.
 * @param animating receives whether a scroll animation is pending.
 * @return true when the object is live and every pointer is valid.
 */
bool host_lv_object_scroll_snapshot(const lv_obj_t *object,
                                    int32_t *scroll_x,
                                    int32_t *target_x,
                                    bool *animating);
/**
 * @brief Snapshot the scroll state of the card container matching a title.
 * @param title is the button label prefix used to find the container.
 * @param scroll_x receives the current horizontal scroll offset.
 * @param target_x receives the pending animation target offset.
 * @param animating receives whether a scroll animation is pending.
 * @return true when a button with the title prefix exists; false otherwise.
 */
bool host_lv_scroll_snapshot_by_title(const char *title,
                                      int32_t *scroll_x,
                                      int32_t *target_x,
                                      bool *animating);
/** @brief Toggle the unique visible, enabled Switch and emit its change. */
bool host_lv_toggle_visible_switch(bool checked);
/** @brief Click the visible back action, if present. */
bool host_lv_click_back(void);
/** @brief Start one pointer sequence at a logical display coordinate. */
bool host_lv_touch_press(int32_t x, int32_t y);
/**
 * @brief Start one pointer sequence with an explicit live target object.
 *
 * This preserves normal pressed/move/release callback delivery while avoiding
 * a fake-layout hit test when a test already owns the semantic target.
 */
bool host_lv_touch_press_object(lv_obj_t *object, int32_t x, int32_t y);
/** @brief Move the active fake pointer sequence. */
bool host_lv_touch_move(int32_t x, int32_t y);
/** @brief Release the active fake pointer sequence. */
bool host_lv_touch_release(int32_t x, int32_t y);
/** @brief Reset the fake pointer and notify its active object. */
void host_lv_touch_reset(void);
/**
 * @brief Drag the unique visible, enabled Slider to a value.
 * @param value is clamped to the Slider's configured range.
 * @return true when LV_EVENT_VALUE_CHANGED was emitted; false otherwise.
 */
bool host_lv_visible_slider_drag(int32_t value);
/**
 * @brief Release the unique visible, enabled Slider after a drag.
 * @return true when LV_EVENT_RELEASED was emitted; false otherwise.
 */
bool host_lv_visible_slider_release(void);
/**
 * @brief Cancel the unique visible, enabled Slider after a drag.
 * @return true when LV_EVENT_PRESS_LOST was emitted; false otherwise.
 */
bool host_lv_visible_slider_cancel(void);
/**
 * @brief Snapshot the unique visible Slider.
 * @param value receives the current Slider value.
 * @param pressed receives whether LV_STATE_PRESSED is set.
 * @param disabled receives whether LV_STATE_DISABLED is set.
 * @return true when exactly one visible Slider exists; false otherwise.
 */
bool host_lv_visible_slider_snapshot(int32_t *value, bool *pressed,
                                     bool *disabled);
/**
 * @brief Drag the Nth visible Slider (creation order) to a value.
 *
 * Surfaces with several sliders cannot use the unique-slider helpers.
 *
 * @param index is the zero-based creation-order index among visible Sliders.
 * @param value is clamped to that Slider's configured range.
 * @return true when LV_EVENT_VALUE_CHANGED was emitted; false otherwise.
 */
bool host_lv_visible_slider_at_drag(size_t index, int32_t value);
/** @brief Release the Nth visible Slider after a drag. */
bool host_lv_visible_slider_at_release(size_t index);
/** @brief Cancel the Nth visible Slider after a drag. */
bool host_lv_visible_slider_at_cancel(size_t index);
/**
 * @brief Snapshot the Nth visible Slider.
 * @return true when that Slider exists; false otherwise.
 */
bool host_lv_visible_slider_at_snapshot(size_t index, int32_t *value,
                                        bool *pressed, bool *disabled);
/** @brief Count the currently visible Sliders. */
bool host_lv_visible_slider_at_count(size_t *count);
/**
 * @brief Read the height of the control-center card on the system layer.
 *
 * The card is the only generic system-layer child that is inset from the left
 * edge and starts below the top row, which separates it from the capture band
 * and the full-panel scrim.
 *
 * @return true when such a child is visible; false otherwise.
 */
bool host_lv_sys_layer_card_height(int32_t *height);
/**
 * @brief Snapshot the control-center's sole system-layer scroll page.
 * @param snapshot receives identity, geometry and style state.
 * @param scroll_y receives the current vertical scroll offset.
 * @param scroll_bottom receives the remaining downward scroll range.
 * @return true when the page is visible and every pointer is valid.
 */
bool host_lv_sys_layer_page_snapshot(
    host_lv_system_object_snapshot_t *snapshot, int32_t *scroll_y,
    int32_t *scroll_bottom);
/**
 * @brief Snapshot the object which owns the active pointer sequence.
 * @param snapshot receives identity, geometry and style state.
 * @return true while a live pointer target exists; false otherwise.
 */
bool host_lv_pointer_target_snapshot(
    host_lv_system_object_snapshot_t *snapshot);
/**
 * @brief Snapshot the fake display's active Screen.
 * @param snapshot receives identity, geometry and style state.
 * @return true when the active Screen is live; false otherwise.
 */
bool host_lv_active_screen_snapshot(
    host_lv_system_object_snapshot_t *snapshot);
/**
 * @brief Report whether an exact label is currently visible.
 * @param text is the label text to match.
 * @return true when visible; false otherwise.
 */
bool host_lv_has_text(const char *text);
/** @brief Set the first visible text area's text in the fake page. */
bool host_lv_set_first_visible_textarea_text(const char *text);
/** @brief Set one visible text area's text by visible index. */
bool host_lv_set_visible_textarea_text(size_t index, const char *text);
/** @brief Compare the contents of a visible text area on the UI thread. */
bool host_lv_visible_textarea_matches(size_t index, const char *text);
/** @brief Count visible labels whose text exactly matches the query. */
size_t host_lv_visible_text_count(const char *text);
/** @brief Check the explicit font bound to a visible exact-text label. */
bool host_lv_text_has_font(const char *text, const lv_font_t *font);
/**
 * @brief Report whether the pending transition target contains exact text.
 * @param text is the label text to match.
 * @return true when the target Screen contains the label; false otherwise.
 */
bool host_lv_transition_target_has_text(const char *text);
/** @brief Return the number of live LVGL objects excluding the root screen. */
size_t host_lv_live_object_count(void);
/** @brief Return the number of live dynamically created LVGL screens. */
size_t host_lv_live_screen_count(void);
/** @brief Return the number of live LVGL timers. */
size_t host_lv_live_timer_count(void);
/** @brief Return whether any active LVGL timer has the given period. */
bool host_lv_active_timer_with_period(uint32_t period);
/** @brief Return the number of live fake QR code objects. */
size_t host_lv_live_qrcode_count(void);
/** @brief Return how often QR payloads were rendered. */
unsigned host_lv_qrcode_update_count(void);
/** @brief Return how many deleted QR objects were scrubbed first. */
unsigned host_lv_qrcode_scrubbed_delete_count(void);
/** @brief Mark every live LVGL timer ready and run it once. */
void host_lv_timer_step(void);
/** @brief Return the number of live objects below the fake system layer. */
size_t host_lv_system_object_count(void);
/**
 * @brief Snapshot one live fake system-layer descendant by allocation order.
 * @param index is in the range [0, host_lv_system_object_count()).
 * @param snapshot receives borrowed text and current geometry/style state.
 * @return true when the indexed object exists; false otherwise.
 */
bool host_lv_system_object_snapshot(
    size_t index, host_lv_system_object_snapshot_t *snapshot);
/**
 * @brief Find a visible system-layer label with exact text.
 * @param text is the exact label text.
 * @param snapshot optionally receives its current state.
 * @return true when found; false otherwise.
 */
bool host_lv_system_label_snapshot(
    const char *text, host_lv_system_object_snapshot_t *snapshot);
/** @brief Snapshot one visible fake Label matching exact text and font. */
bool host_lv_visible_label_snapshot(
    const char *text, const lv_font_t *font,
    host_lv_system_object_snapshot_t *snapshot);
/**
 * @brief Return the vertical scroll offset of the visible label's ancestor at
 *        a requested depth.
 *
 * The forecast rows are labels nested inside a scrolling list. This helper
 * resolves the label, walks its parents, and reads the requested one so a test
 * can prove a snapshot rebuild preserved the user's list position.
 *
 * @param text is the exact visible label text.
 * @param font is the label's explicitly bound font.
 * @param depth is the number of parent hops; one is the direct parent.
 * @param scroll_y receives the resolved ancestor's vertical scroll offset.
 * @return true when the label and ancestor exist.
 */
bool host_lv_label_ancestor_scroll_y(const char *text, const lv_font_t *font,
                                     size_t depth, int32_t *scroll_y);
/**
 * @brief Return the exact top offset requested for a visible label ancestor.
 *
 * Unlike host_lv_label_ancestor_scroll_y(), this reports the value passed to
 * lv_obj_scroll_to_y() before LVGL clamps it to the content bounds.
 *
 * @param text is the exact visible label text.
 * @param font is the label's explicitly bound font.
 * @param depth is the number of parent hops; one is the direct parent.
 * @param requested_y receives the unclamped requested vertical offset.
 * @return true when the label and ancestor exist.
 */
bool host_lv_label_ancestor_requested_scroll_y(const char *text,
        const lv_font_t *font, size_t depth, int32_t *requested_y);
/**
 * @brief Read one A8 pixel from a live fake Canvas.
 * @param canvas is the Canvas identity returned by an object snapshot.
 * @param x is the zero-based Canvas-local horizontal coordinate.
 * @param y is the zero-based Canvas-local vertical coordinate.
 * @param alpha receives the stored A8 value.
 * @return true when the Canvas and coordinate are valid; false otherwise.
 */
bool host_lv_canvas_alpha_snapshot(const lv_obj_t *canvas, int32_t x,
                                   int32_t y, lv_opa_t *alpha);

/** @brief Return the fake audio service's current volume. */
uint8_t host_audio_volume(void);
/** @brief Return the transient panel level, including the current preview. */
uint8_t host_panel_brightness(void);
/** @brief Return the number of persistent brightness setter calls. */
unsigned host_brightness_commits(void);
/** @brief Apply an external brightness change while its storage write is pending. */
void host_brightness_begin_external(uint8_t brightness);
/** @brief Complete the pending external brightness change. */
void host_brightness_finish_external(void);
/** @brief Return the number of successful fake audio read calls. */
unsigned host_audio_read_count(void);
/** @brief Return the number of valid fake set-volume calls. */
unsigned host_audio_set_volume_count(void);
/** @brief Set the PCM peak returned by subsequent fake audio reads. */
void host_audio_set_read_peak(int16_t peak);
/**
 * @brief Report whether the fake audio service has a usable audio path.
 *
 * When false, the fake set/get-volume calls return ESP_ERR_INVALID_STATE,
 * mirroring the real service on a board without a codec.
 */
void host_audio_set_available(bool available);
/** @brief Fail the next valid fake set-volume call. */
void host_audio_fail_next_volume(void);
/** @brief Simulate a bridge which updates the cache before reporting failure. */
void host_audio_fail_after_volume(void);
/** @brief Reject the next mute request without changing the accepted state. */
void host_audio_fail_next_mute(void);
/** @brief Publish a volume shortcut and revoke any active editor revision. */
void host_volume_shortcut(uint8_t volume);

/** @brief Report whether a speaker volume record has been stored. */
bool host_nv_volume_present(void);
/** @brief Return the stored speaker volume record. */
uint8_t host_nv_volume(void);
/** @brief Return the number of fake persisted-volume writes. */
unsigned host_nv_volume_set_count(void);
/** @brief Forget the stored speaker volume and clear the write counter. */
void host_nv_clear_volume(void);
/** @brief Fail the next current-owner release, retaining its lease in ERROR. */
void host_audio_fail_next_release(void);

/** @brief Music immutable resources exposed by the host-service fake. */
typedef enum host_music_resource
{
    HOST_MUSIC_RESOURCE_HOME = 0,
    HOST_MUSIC_RESOURCE_PLAYLIST,
    HOST_MUSIC_RESOURCE_QUEUE,
    HOST_MUSIC_RESOURCE_LYRIC,
    HOST_MUSIC_RESOURCE_QR,
    HOST_MUSIC_RESOURCE_IMAGE,
    HOST_MUSIC_RESOURCE_COUNT,
} host_music_resource_t;

/** @brief Reset the Music fake to a logged-in READY service with no content. */
void host_music_reset(void);
/**
 * @brief Seed one complete Music catalog, player, lyric, QR, and image set.
 *
 * Every immutable payload is retained by the fake until reset. Successful
 * acquisitions are opt-in so the default service remains empty and idle.
 */
void host_music_seed_success(void);
/** @brief Reject the next Music acquire call for a resource with NOT_FOUND. */
void host_music_fail_next_acquire(int resource, esp_err_t result);
/** @brief Delay Music acquisitions until this many calls have failed. */
void host_music_delay_acquire(int resource, unsigned attempts);
/** @brief Return the active Music lease count for one resource. */
unsigned host_music_active_lease_count(int resource);
/** @brief Return accepted Music lease acquisitions for one resource. */
unsigned host_music_acquire_count(int resource);
/** @brief Return released Music leases for one resource. */
unsigned host_music_release_count(int resource);
/** @brief Select one player state and failure for lifecycle assertions. */
void host_music_set_player_state(int state, int failure);
/** @brief Make subsequent player-status reads fail with INVALID_STATE. */
void host_music_set_status_read_error(bool enabled);
/** @brief Return accepted Music login cancellations. */
unsigned host_music_login_cancel_count(void);

/** @brief Reset the Recorder fake to its default unavailable snapshot. */
void host_recorder_reset(void);
/** @brief Seed an active recording with a deterministic duration. */
void host_recorder_seed_recording(uint32_t duration_ms);
/** @brief Make subsequent Recorder snapshot reads fail while false. */
void host_recorder_set_available(bool available);
/** @brief Select whether the seeded service reports an operation in flight. */
void host_recorder_set_operation_pending(bool pending);
/** @brief Complete the in-flight operation with a new state and duration. */
void host_recorder_complete_operation(int state, uint32_t duration_ms);
/** @brief Reject the next admitted Recorder command with this result. */
void host_recorder_fail_next_command(esp_err_t result);
/** @brief Return all Recorder command admissions since reset. */
unsigned host_recorder_command_count(void);
/** @brief Return Recorder start admissions since reset. */
unsigned host_recorder_start_count(void);
/** @brief Return Recorder pause admissions since reset. */
unsigned host_recorder_pause_count(void);
/** @brief Return Recorder resume admissions since reset. */
unsigned host_recorder_resume_count(void);
/** @brief Return Recorder stop admissions since reset. */
unsigned host_recorder_stop_count(void);

#endif /* __CROSS_LAYER_RUNTIME_H__ */
