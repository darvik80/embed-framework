#include "embed_core/metrics_service.hpp"

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
#include "embed/registry.hpp"
#include "embed_core/wifi_bridge_service.hpp"
#endif

#if CONFIG_EMBED_METRICS_ENABLE_STORAGE
#include "esp_partition.h"
#include "esp_spiffs.h"
#endif

#include <sys/time.h>

namespace embed {

static const char* TAG = "metrics";

MetricsService::~MetricsService() {
    stop();
}

void MetricsService::start() {
    intervalMs_ = CONFIG_EMBED_METRICS_INTERVAL_MS;
    ESP_LOGD(TAG, "start interval=%lums",
             static_cast<unsigned long>(intervalMs_));

    bootTimeUs_ = esp_timer_get_time();

    // Initialize CPU load baseline
#if CONFIG_EMBED_METRICS_ENABLE_CPU
    prevTotalRunTime_ = portGET_RUN_TIME_COUNTER_VALUE();
    for (BaseType_t core = 0; core < configNUM_CORES; core++) {
        prevIdleRunTime_[core] = ulTaskGetIdleRunTimeCounterForCore(core);
    }
#endif

    const esp_timer_create_args_t args = {
        .callback = timerCallback,
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "metrics_timer",
        .skip_unhandled_events = true
    };
    esp_timer_create(&args, &timer_);
    restartTimer();
}

void MetricsService::stop() {
    if (timer_) {
        esp_timer_stop(timer_);
        esp_timer_delete(timer_);
        timer_ = nullptr;
    }
}

void MetricsService::restartTimer() {
    if (!timer_) {
        return;
    }
    esp_timer_stop(timer_);
    if (!collectEnabled_) {
        return;
    }
    const uint32_t ms = intervalMs_ < 1000 ? 1000 : intervalMs_;
    esp_timer_start_periodic(timer_, static_cast<uint64_t>(ms) * 1000ULL);
}

void MetricsService::setIntervalMs(uint32_t intervalMs) {
    intervalMs_ = intervalMs < 1000 ? 1000 : intervalMs;
    restartTimer();
    ESP_LOGD(TAG, "interval=%lums", static_cast<unsigned long>(intervalMs_));
}

void MetricsService::setCollectEnabled(bool on) {
    collectEnabled_ = on;
    restartTimer();
    ESP_LOGD(TAG, "collect=%d", on ? 1 : 0);
}

bool MetricsService::registerCustomMetric(const char* name, CustomMetricCallback cb, void* ctx) {
    if (!cb) return false;

    // Check for duplicate name
    for (uint8_t i = 0; i < customMetricsCount_; i++) {
        if (customMetrics_[i].name == name) {
            ESP_LOGW(TAG, "Custom metric '%s' already registered", name);
            return false;
        }
    }

    if (customMetricsCount_ >= EMBED_MAX_CUSTOM_METRICS) {
        ESP_LOGW(TAG, "Cannot register '%s': max custom metrics (%d) reached",
                 name, EMBED_MAX_CUSTOM_METRICS);
        return false;
    }

    auto& entry = customMetrics_[customMetricsCount_];
    entry.name = name;
    entry.callback = cb;
    entry.context = ctx;
    customMetricsCount_++;

    ESP_LOGD(TAG, "metric +%s [%d/%d]",
             name, customMetricsCount_, EMBED_MAX_CUSTOM_METRICS);
    return true;
}

void MetricsService::timerCallback(void* arg) {
    auto* self = static_cast<MetricsService*>(arg);
    if (!self->collectEnabled_) {
        return;
    }
    self->collectAndEmit();
}

void MetricsService::collectAndEmit() {
    MetricsCollected msg{};

    // Timestamp: wall clock in ms, or 0 (unknown) while the clock is not
    // synchronized. Before NTP, gettimeofday() counts from 1970, so a raw value
    // would be a bogus epoch (e.g. ts=40503 after 40 s uptime).
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    constexpr int64_t kMinValidEpochSec = 1704067200; // 2024-01-01T00:00:00Z
    msg.timestamp = (tv.tv_sec >= kMinValidEpochSec)
        ? static_cast<int64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000
        : 0;

    // CPU load
#if CONFIG_EMBED_METRICS_ENABLE_CPU
    msg.cpuUsagePercent = collectCpuLoad();
#endif

    // Memory
    collectMemoryInfo(msg);

    // Storage
#if CONFIG_EMBED_METRICS_ENABLE_STORAGE
    collectStorageInfo(msg);
#endif

    // Uptime
    int64_t nowUs = esp_timer_get_time();
    msg.uptimeSeconds = static_cast<uint32_t>((nowUs - bootTimeUs_) / 1'000'000);

    // WiFi
    collectWifiInfo(msg);

    // Custom
    collectCustomMetrics(msg);

    onMetricsCollected.emit(msg);
}

uint8_t MetricsService::collectCpuLoad() {
#if CONFIG_EMBED_METRICS_ENABLE_CPU
    configRUN_TIME_COUNTER_TYPE currentTotalRunTime = portGET_RUN_TIME_COUNTER_VALUE();

    if (prevTotalRunTime_ == 0) {
        prevTotalRunTime_ = currentTotalRunTime;
        return 0;
    }

    configRUN_TIME_COUNTER_TYPE totalDelta = currentTotalRunTime - prevTotalRunTime_;
    prevTotalRunTime_ = currentTotalRunTime;

    if (totalDelta == 0) return static_cast<uint8_t>(lastCpuLoad_);

    float totalIdleFraction = 0.0f;
    for (BaseType_t core = 0; core < configNUM_CORES; core++) {
        configRUN_TIME_COUNTER_TYPE currentIdleRunTime = ulTaskGetIdleRunTimeCounterForCore(core);
        configRUN_TIME_COUNTER_TYPE idleDelta = currentIdleRunTime - prevIdleRunTime_[core];
        prevIdleRunTime_[core] = currentIdleRunTime;
        totalIdleFraction += static_cast<float>(idleDelta) / static_cast<float>(totalDelta);
    }

    float avgIdlePercent = (totalIdleFraction / configNUM_CORES) * 100.0f;
    float cpuLoad = 100.0f - avgIdlePercent;
    if (cpuLoad < 0.0f) cpuLoad = 0.0f;
    if (cpuLoad > 100.0f) cpuLoad = 100.0f;

    // Exponential moving average for smoothing
    lastCpuLoad_ = (lastCpuLoad_ * 0.7f) + (cpuLoad * 0.3f);
    return static_cast<uint8_t>(lastCpuLoad_);
#else
    return 0;
#endif
}

void MetricsService::collectMemoryInfo(MetricsCollected& msg) {
    // All 8-bit capable heaps (internal DRAM + PSRAM on ESP32-S3)
    msg.freeHeap = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    msg.minFreeHeap = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    msg.largestFreeBlock = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);

    // Internal DRAM only (byte-accessible on-chip RAM)
    constexpr uint32_t kDramCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    msg.freeDram = heap_caps_get_free_size(kDramCaps);
    msg.minFreeDram = heap_caps_get_minimum_free_size(kDramCaps);
    msg.largestFreeDramBlock = heap_caps_get_largest_free_block(kDramCaps);
    msg.totalDram = heap_caps_get_total_size(kDramCaps);

    // PSRAM
    msg.freePsram = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    msg.minFreePsram = heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM);
}

void MetricsService::collectStorageInfo(MetricsCollected& msg) {
#if CONFIG_EMBED_METRICS_ENABLE_STORAGE
    size_t total = 0;
    size_t used = 0;
    if (esp_spiffs_info("storage", &total, &used) == ESP_OK) {
        msg.storageTotalBytes = total;
        msg.storageUsedBytes = used;
        return;
    }

    const esp_partition_t* partition = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    if (partition == nullptr) {
        return;
    }

    msg.storageTotalBytes = partition->size;
    msg.storageUsedBytes = 0; // partition present but FS not mounted
#endif
}

void MetricsService::collectWifiInfo(MetricsCollected& msg) {
#if defined(CONFIG_EMBED_WIFI_BACKEND_NETBRIDGE_SPI)
    auto* bridge = ServiceRegistry::instance().getService<WifiBridgeService>();
    if (!bridge || !bridge->connected()) {
        return;
    }
    msg.wifiConnected = true;
    msg.wifiRssi = bridge->rssi();

    esp_netif_t* netif = esp_netif_get_handle_from_ifkey("NETBRIDGE_DEF");
    if (netif) {
        esp_netif_ip_info_t ipInfo{};
        if (esp_netif_get_ip_info(netif, &ipInfo) == ESP_OK) {
            snprintf(msg.wifiIp.data(), msg.wifiIp.capacity() + 1,
                     IPSTR, IP2STR(&ipInfo.ip));
        }
    }
#else
    wifi_ap_record_t apInfo;
    if (esp_wifi_sta_get_ap_info(&apInfo) == ESP_OK) {
        msg.wifiConnected = true;
        msg.wifiRssi = apInfo.rssi;

        // Get IP address
        esp_netif_t* netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (netif) {
            esp_netif_ip_info_t ipInfo;
            if (esp_netif_get_ip_info(netif, &ipInfo) == ESP_OK) {
                snprintf(msg.wifiIp.data(), msg.wifiIp.capacity() + 1,
                         IPSTR, IP2STR(&ipInfo.ip));
            }
        }
    }
#endif
}

void MetricsService::collectCustomMetrics(MetricsCollected& msg) {
    msg.customMetricsCount = 0;
    for (uint8_t i = 0; i < customMetricsCount_; i++) {
        auto& reg = customMetrics_[i];
        if (reg.callback) {
            auto& entry = msg.customMetrics[msg.customMetricsCount];
            entry.name = reg.name;
            float value = 0.0f;
            reg.callback(value, reg.context);
            entry.value = value;
            msg.customMetricsCount++;
        }
    }
}

} // namespace embed
