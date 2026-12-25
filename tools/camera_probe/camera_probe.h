#ifndef __CAMERA_PROBE_H__
#define __CAMERA_PROBE_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Start the P4 diagnostic console after runtime initialization. */
void camera_probe_start(void);

/**
 * @brief Read or adjust the P4 ISP while the camera is streaming.
 * @param red is the red gain in thousandths, or zero for a read.
 * @param blue is the blue gain in thousandths.
 * @param contrast is the ISP contrast.
 * @param saturation is the ISP saturation.
 * @return true when the ISP reported its current settings.
 */
bool camera_probe_isp(int red, int blue, int contrast, int saturation);

/** @brief Consume a pending OV5647 target on the capture worker, or 0 if unchanged. */
int camera_probe_take_target(void);

/**
 * @brief Report the outcome of an OV5647 target change.
 * @param success indicates whether the sensor accepted the target.
 */
void camera_probe_target_result(bool success);

/**
 * @brief Snapshot one validated ISP frame before it is returned to the driver.
 * @param src is the RGB565 frame.
 * @param stride is the row size in bytes.
 * @param preview is the matching scaled image.
 * @param sequence is the sequence being published.
 * @param scaled indicates hardware scaling.
 */
void camera_probe_source(const void *src, size_t stride, const uint16_t *preview,
                         uint32_t sequence, bool scaled);

/**
 * @brief Match the borrowed frame on the LVGL worker.
 * @param sequence is the bound preview sequence.
 * @param pixels points to the borrowed image.
 * @return true for one requested shutter press.
 */
bool camera_probe_view(uint32_t sequence, const uint16_t *pixels);

/**
 * @brief Collect a successful display submission on the LVGL worker.
 * @param x is the starting column.
 * @param y is the starting row.
 * @param end_x is the exclusive right edge.
 * @param end_y is the exclusive bottom edge.
 * @param pixels is the submitted RGB565 data.
 * @param last marks the last block of this refresh.
 */
void camera_probe_display(int x, int y, int end_x, int end_y, const void *pixels, bool last);

/**
 * @brief Claim the pending SD readback in the photo worker.
 * @param input is the submitted photo.
 * @return true if the worker should read back this save.
 */
bool camera_probe_readback(const uint16_t *input);

/**
 * @brief Complete a claimed readback.
 * @param data transfers ownership of the file bytes, NULL on failure.
 * @param size is the number of bytes.
 * @param name is the new photo name.
 */
void camera_probe_photo(uint8_t *data, size_t size, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* __CAMERA_PROBE_H__ */
