#include "embed_extra/camera_service.hpp"
#include "embed/heap.hpp"
#include "esp_camera.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include <cstring>

static const char* TAG = "camera";

namespace embed {

namespace {

framesize_t framesizeFromKconfig()
{
#if defined(CONFIG_EMBED_CAMERA_FRAMESIZE_QQVGA)
    return FRAMESIZE_QQVGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_QVGA)
    return FRAMESIZE_QVGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_VGA)
    return FRAMESIZE_VGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_SVGA)
    return FRAMESIZE_SVGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_XGA)
    return FRAMESIZE_XGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_HD)
    return FRAMESIZE_HD;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_SXGA)
    return FRAMESIZE_SXGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_UXGA)
    return FRAMESIZE_UXGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_QSXGA)
    return FRAMESIZE_QSXGA;
#elif defined(CONFIG_EMBED_CAMERA_FRAMESIZE_5MP)
    return FRAMESIZE_5MP;
#else
    return FRAMESIZE_SVGA;
#endif
}

} // namespace

void CameraService::fillCameraConfig(void* cfg_ptr) {
    auto& cfg = *static_cast<camera_config_t*>(cfg_ptr);

#if defined(CONFIG_EMBED_CAMERA_BOARD_FREENOVE_S3)
    cfg.pin_pwdn     = -1;
    cfg.pin_reset    = -1;
    cfg.pin_xclk     = 15;
    cfg.pin_sccb_sda = 4;
    cfg.pin_sccb_scl = 5;
    cfg.pin_d7       = 16;
    cfg.pin_d6       = 17;
    cfg.pin_d5       = 18;
    cfg.pin_d4       = 12;
    cfg.pin_d3       = 10;
    cfg.pin_d2       = 8;
    cfg.pin_d1       = 9;
    cfg.pin_d0       = 11;
    cfg.pin_vsync    = 6;
    cfg.pin_href     = 7;
    cfg.pin_pclk     = 13;
#else // AI-Thinker ESP32-CAM
    cfg.pin_pwdn     = 32;
    cfg.pin_reset    = -1;
    cfg.pin_xclk     = 0;
    cfg.pin_sccb_sda = 26;
    cfg.pin_sccb_scl = 27;
    cfg.pin_d7       = 35;
    cfg.pin_d6       = 34;
    cfg.pin_d5       = 39;
    cfg.pin_d4       = 36;
    cfg.pin_d3       = 21;
    cfg.pin_d2       = 19;
    cfg.pin_d1       = 18;
    cfg.pin_d0       = 5;
    cfg.pin_vsync    = 25;
    cfg.pin_href     = 23;
    cfg.pin_pclk     = 22;
#endif

#ifdef CONFIG_EMBED_CAMERA_XCLK_FREQ_HZ
    cfg.xclk_freq_hz = CONFIG_EMBED_CAMERA_XCLK_FREQ_HZ;
#else
    cfg.xclk_freq_hz = 10000000;
#endif
    cfg.ledc_timer    = LEDC_TIMER_0;
    cfg.ledc_channel  = LEDC_CHANNEL_0;
    cfg.pixel_format  = PIXFORMAT_JPEG;
    cfg.frame_size    = framesizeFromKconfig();
#ifdef CONFIG_EMBED_CAMERA_JPEG_QUALITY
    cfg.jpeg_quality  = CONFIG_EMBED_CAMERA_JPEG_QUALITY;
#else
    cfg.jpeg_quality  = 10;
#endif
#ifdef CONFIG_EMBED_CAMERA_FB_COUNT
    cfg.fb_count      = CONFIG_EMBED_CAMERA_FB_COUNT;
#else
    cfg.fb_count      = 2;
#endif
    cfg.fb_location   = CAMERA_FB_IN_PSRAM;
    cfg.grab_mode     = CAMERA_GRAB_LATEST;
    cfg.sccb_i2c_port = -1;
}

void CameraService::start() {
    camera_config_t cfg = {};
    fillCameraConfig(&cfg);

    esp_err_t err = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Camera init failed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "up");

    running_ = true;
    if (embed::heap::createPreferPsram(
            captureTaskFunc, "cam_capture", 4096, this, 5, &captureTask_,
            &captureExtStack_) != pdPASS) {
        captureTask_ = nullptr;
        captureExtStack_ = false;
        running_ = false;
        ESP_LOGE(TAG, "capture task create failed");
    }
}

void CameraService::stop() {
    running_ = false;
    if (captureTask_) {
        for (int i = 0; i < 100; ++i) {
            const eTaskState st = eTaskGetState(captureTask_);
            if (st == eDeleted || st == eInvalid) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        const eTaskState st = eTaskGetState(captureTask_);
        if (st != eDeleted && st != eInvalid) {
            ESP_LOGW(TAG, "capture join timeout — force delete");
            embed::heap::deleteTask(captureTask_, captureExtStack_);
        }
        captureTask_ = nullptr;
        captureExtStack_ = false;
    }
    esp_camera_deinit();
    ESP_LOGD(TAG, "stop");
}

void CameraService::captureTaskFunc(void* arg) {
    auto* self = static_cast<CameraService*>(arg);

    while (self->running_) {
        camera_fb_t* fb = esp_camera_fb_get();
        if (!fb) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        // Copy out of driver FB so a dropped Signal cannot leak camera buffers.
        auto* copy = static_cast<uint8_t*>(
            embed::heap::mallocPreferPsram(fb->len));
        if (!copy) {
            ESP_LOGW(TAG, "frame copy OOM len=%u", static_cast<unsigned>(fb->len));
            esp_camera_fb_return(fb);
            vTaskDelay(pdMS_TO_TICKS(CONFIG_EMBED_CAMERA_CAPTURE_INTERVAL_MS));
            continue;
        }
        std::memcpy(copy, fb->buf, fb->len);
        const size_t len = fb->len;
        esp_camera_fb_return(fb);

        CameraFrame msg{copy, len, self->seq_++, nullptr};
        ESP_LOGD(TAG, "frame seq=%lu len=%zu", (unsigned long)msg.seq, msg.len);
        if (!self->onFrame.emit(msg)) {
            embed::heap::free(copy);
        }

        vTaskDelay(pdMS_TO_TICKS(CONFIG_EMBED_CAMERA_CAPTURE_INTERVAL_MS));
    }

    const bool ext = self->captureExtStack_;
    self->captureTask_ = nullptr;
    self->captureExtStack_ = false;
    embed::heap::deleteSelf(ext);
}

} // namespace embed
