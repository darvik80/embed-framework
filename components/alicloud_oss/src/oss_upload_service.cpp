#include "alicloud_oss/oss_upload_service.hpp"
#include "alicloud_oss/oss_service.hpp"
#include "embed/heap.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>
#include <sys/time.h>

static const char* TAG = "oss.up";

#if defined(CONFIG_EMBED_OSS_UPLOAD_QUEUE_DEPTH)
static constexpr UBaseType_t kQueueDepth = CONFIG_EMBED_OSS_UPLOAD_QUEUE_DEPTH;
#else
static constexpr UBaseType_t kQueueDepth = 2;
#endif

namespace embed {

static_assert(sizeof(OssUploadService) <= EMBED_SERVICE_SIZE,
              "OssUploadService exceeds EMBED_SERVICE_SIZE");

OssUploadService::OssUploadService()
    : frameSlot_(&OssUploadService::onFrameReceived, this)
{}

void OssUploadService::start()
{
    queue_ = Queue::create<CameraFrame>(kQueueDepth);
    if (!queue_) {
        ESP_LOGE(TAG, "Failed to create frame queue");
        return;
    }

    auto* cam = ServiceRegistry::instance().getService<CameraService>();
    if (!cam) {
        ESP_LOGE(TAG, "CameraService not found in registry");
        return;
    }
    frameSlot_.connect(cam->onFrame);

    uploadTask_ = Task::createPinned(uploadTaskFunc, "oss_upload", 8192, this, 5, 1);

    ESP_LOGD(TAG, "start");
}

void OssUploadService::stop()
{
    frameSlot_.disconnect();

    uploadTask_.reset();

    if (queue_) {
        CameraFrame frame;
        while (queue_.receive(&frame, 0) == pdTRUE) {
            // Queued frames are heap copies (fb == nullptr).
            releaseCameraFrame(frame);
        }
        queue_.reset();
    }

    ESP_LOGD(TAG, "stop");
}

void OssUploadService::onFrameReceived(const CameraFrame& msg, void* ctx)
{
    auto* self = static_cast<OssUploadService*>(ctx);
    if (!self->queue_) {
        releaseCameraFrame(msg);
        return;
    }

    // Copy payload for upload task, then release camera FB / heap owned by Signal.
    auto* copy = static_cast<uint8_t*>(
        embed::heap::mallocPreferPsram(msg.len));
    if (!copy) {
        releaseCameraFrame(msg);
        ESP_LOGW(TAG, "alloc failed for frame copy — dropping");
        return;
    }
    memcpy(copy, msg.data, msg.len);
    releaseCameraFrame(msg);

    CameraFrame queued{copy, msg.len, msg.seq, nullptr};
    if (self->queue_.send(&queued, 0) != pdTRUE) {
        embed::heap::free(copy);
        ESP_LOGD(TAG, "q full drop seq=%lu", (unsigned long)msg.seq);
    } else {
        ESP_LOGD(TAG, "q seq=%lu", (unsigned long)msg.seq);
    }
}

void OssUploadService::uploadTaskFunc(void* arg)
{
    auto* self = static_cast<OssUploadService*>(arg);

    auto* oss = ServiceRegistry::instance().getService<OssService>();
    if (!oss) {
        ESP_LOGE(TAG, "OssService not found in registry");
        vTaskSuspend(nullptr);
        return;
    }

    while (true) {
        CameraFrame frame;
        if (self->queue_.receive(&frame, portMAX_DELAY) != pdTRUE) {
            continue;
        }

        struct timeval tv;
        gettimeofday(&tv, nullptr);
        const int64_t timestampMs =
            static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;

        char key[128];
        snprintf(key, sizeof(key), "frames/%lld_%lu.jpg",
                 static_cast<long long>(timestampMs),
                 static_cast<unsigned long>(frame.seq));

        const esp_err_t err = oss->putObject(key, frame.data, frame.len,
                                             "application/octet-stream", frame.seq);

        if (err == ESP_OK) {
            ESP_LOGD(TAG, "put %s %zu B", key, frame.len);
        } else {
            ESP_LOGW(TAG, "Upload failed for %s: %s", key, esp_err_to_name(err));
        }

        releaseCameraFrame(frame);
    }
}

} // namespace embed
