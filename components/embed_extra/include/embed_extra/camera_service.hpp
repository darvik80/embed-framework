#pragma once

#include "embed/embed.hpp"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdint>
#include <cstddef>
#include <cstdlib>

namespace embed {

/// A camera frame distributed via Signal.
///
/// Ownership: `data` is a SPIRAM heap buffer (fb is always null on the wire).
/// Exactly one consumer must call `releaseCameraFrame`.
/// Multiple Slot subscribers each see the same pointer — do not attach more
/// than one releasing consumer (OSS/MJPEG both release -> double-free).
struct CameraFrame {
    uint8_t*     data;  ///< Frame payload pointer
    size_t       len;   ///< Frame byte length
    uint32_t     seq;   ///< Monotonically increasing frame sequence number
    camera_fb_t* fb;    ///< Legacy; always null for CameraService emits
};
static_assert(embed::Message<CameraFrame>);

/// Release a frame buffer according to ownership rules.
inline void releaseCameraFrame(CameraFrame& frame) {
    if (frame.fb) {
        esp_camera_fb_return(frame.fb);
        frame.fb = nullptr;
        frame.data = nullptr;
    } else if (frame.data) {
        heap_caps_free(frame.data);
        frame.data = nullptr;
    }
    frame.len = 0;
}

inline void releaseCameraFrame(const CameraFrame& frame) {
    CameraFrame copy = frame;
    releaseCameraFrame(copy);
}

/// Captures JPEG frames and distributes heap-owned copies via Signal.
///
/// Camera DMA FB is returned before emit so a dropped Signal never leaks
/// driver buffers. Capture task is joined on stop() before deinit.
class CameraService : public Service {
public:
    CameraService() = default;
    ~CameraService() override = default;

    const char* serviceName() const override { return "CameraService"; }

    void start() override;
    void stop() override;

    Signal<CameraFrame> onFrame;

private:
    TaskHandle_t  captureTask_ = nullptr;
    bool          captureExtStack_ = false;
    uint32_t      seq_         = 0;
    volatile bool running_     = false;

    static void captureTaskFunc(void* arg);
    static void fillCameraConfig(void* cfg_ptr);
};

} // namespace embed
