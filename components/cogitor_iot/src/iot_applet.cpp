#include "cogitor_iot/iot_applet.hpp"
#include "cogitor_iot/log_service.hpp"
#include "cogitor_iot/metrics_telemetry_bridge.hpp"
#include "cogitor_iot/ntp_service.hpp"

#include "embed/registry.hpp"
#include "embed_core/metrics_service.hpp"
#include "embed_core/nvs_store.hpp"

#include "cJSON.h"
#include "esp_log.h"
#include "sdkconfig.h"

#include <cstdio>
#include <cstring>

namespace cogitor::iot {

static constexpr char TAG[] = "IotApplet";
static constexpr char kNvsNs[] = "applets";
static constexpr char kNvsKey[] = "iot_cfg";

namespace {

uint32_t defaultMetricsPeriodS()
{
#if defined(CONFIG_EMBED_METRICS_INTERVAL_MS)
    const uint32_t ms = CONFIG_EMBED_METRICS_INTERVAL_MS;
    const uint32_t s = ms / 1000u;
    return s < 1 ? 1 : s;
#else
    return 10;
#endif
}

} // namespace

const char* IotApplet::levelName(int level)
{
    switch (level) {
    case 0: return "error";
    case 1: return "warn";
    case 2: return "info";
    case 3: return "debug";
    case 4: return "verbose";
    default: return "info";
    }
}

bool IotApplet::parseLevel(std::string_view s, int& out)
{
    if (s == "error" || s == "ERROR") {
        out = 0;
        return true;
    }
    if (s == "warn" || s == "WARN" || s == "warning" || s == "WARNING") {
        out = 1;
        return true;
    }
    if (s == "info" || s == "INFO") {
        out = 2;
        return true;
    }
    if (s == "debug" || s == "DEBUG") {
        out = 3;
        return true;
    }
    if (s == "verbose" || s == "VERBOSE") {
        out = 4;
        return true;
    }
    return false;
}

void IotApplet::loadConfig()
{
    cfg_.metricsPeriodS = defaultMetricsPeriodS();

    embed::NvsStore nvs;
    char buf[192]{};
    if (nvs.open(kNvsNs, NVS_READONLY) != ESP_OK) {
        return;
    }
    if (!nvs.getString(kNvsKey, buf, sizeof(buf)) || !buf[0]) {
        nvs.close();
        return;
    }
    nvs.close();

    cJSON* root = cJSON_Parse(buf);
    if (!root) {
        return;
    }
    if (const cJSON* ntp = cJSON_GetObjectItem(root, "ntpEnabled"); cJSON_IsBool(ntp)) {
        cfg_.ntpEnabled = cJSON_IsTrue(ntp);
    }
    if (const cJSON* logs = cJSON_GetObjectItem(root, "logsEnabled"); cJSON_IsBool(logs)) {
        cfg_.logsEnabled = cJSON_IsTrue(logs);
    }
    if (const cJSON* lvl = cJSON_GetObjectItem(root, "logLevel");
        cJSON_IsString(lvl) && lvl->valuestring) {
        int v = cfg_.logLevel;
        if (parseLevel(lvl->valuestring, v)) {
            cfg_.logLevel = v;
        }
    }
    if (const cJSON* m = cJSON_GetObjectItem(root, "metricsEnabled"); cJSON_IsBool(m)) {
        cfg_.metricsEnabled = cJSON_IsTrue(m);
    }
    if (const cJSON* p = cJSON_GetObjectItem(root, "metricsPeriodS"); cJSON_IsNumber(p)) {
        const int v = p->valueint;
        if (v >= 1 && v <= 3600) {
            cfg_.metricsPeriodS = static_cast<uint32_t>(v);
        }
    }
    cJSON_Delete(root);
}

esp_err_t IotApplet::saveConfig() const
{
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "{\"ntpEnabled\":%s,\"logsEnabled\":%s,\"logLevel\":\"%s\","
                  "\"metricsEnabled\":%s,\"metricsPeriodS\":%lu}",
                  cfg_.ntpEnabled ? "true" : "false", cfg_.logsEnabled ? "true" : "false",
                  levelName(cfg_.logLevel), cfg_.metricsEnabled ? "true" : "false",
                  static_cast<unsigned long>(cfg_.metricsPeriodS));

    embed::NvsStore nvs;
    esp_err_t err = nvs.open(kNvsNs, NVS_READWRITE);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs.setString(kNvsKey, buf);
    if (err == ESP_OK) {
        err = nvs.commit();
    }
    nvs.close();
    return err;
}

void IotApplet::applyConfig() const
{
    const bool running = state_ == embed::applet::State::Running;
    auto& reg = embed::ServiceRegistry::instance();

    if (auto* ntp = reg.getService<NtpService>()) {
        ntp->setEnabled(running && cfg_.ntpEnabled);
    }
    if (auto* log = reg.getService<LogService>()) {
        log->setUploadEnabled(running && cfg_.logsEnabled);
        log->setMinLevel(cfg_.logLevel);
    }
    if (auto* metrics = reg.getService<embed::MetricsService>()) {
        metrics->setIntervalMs(cfg_.metricsPeriodS * 1000u);
        metrics->setCollectEnabled(running && cfg_.metricsEnabled);
    }
    if (auto* bridge = reg.getService<MetricsTelemetryBridge>()) {
        bridge->setPublishEnabled(running && cfg_.metricsEnabled);
    }
}

esp_err_t IotApplet::start()
{
    if (state_ == embed::applet::State::Running) {
        return ESP_OK;
    }
    loadConfig();
    state_ = embed::applet::State::Running;
    applyConfig();
    ESP_LOGI(TAG, "started ntp=%d logs=%d level=%s metrics=%d period=%lus",
             cfg_.ntpEnabled ? 1 : 0, cfg_.logsEnabled ? 1 : 0, levelName(cfg_.logLevel),
             cfg_.metricsEnabled ? 1 : 0, static_cast<unsigned long>(cfg_.metricsPeriodS));
    return ESP_OK;
}

esp_err_t IotApplet::stop()
{
    state_ = embed::applet::State::Stopped;
    applyConfig();
    ESP_LOGI(TAG, "stopped (ntp/logs/metrics paused)");
    return ESP_OK;
}

std::string IotApplet::manifestJson() const
{
    return "{\"kind\":\"builtin\",\"title\":\"Cogitor IoT Client\",\"abi\":1,"
           "\"description\":\"Cloud features over the active transport: NTP, logs, metrics\","
           "\"properties\":["
           "{\"key\":\"ntpEnabled\",\"type\":\"boolean\",\"label\":\"Sync NTP\",\"default\":true},"
           "{\"key\":\"logsEnabled\",\"type\":\"boolean\",\"label\":\"Upload logs\",\"default\":true},"
           "{\"key\":\"logLevel\",\"type\":\"enum\",\"label\":\"Log level\","
           "\"values\":[\"error\",\"warn\",\"info\",\"debug\",\"verbose\"],\"default\":\"info\"},"
           "{\"key\":\"metricsEnabled\",\"type\":\"boolean\",\"label\":\"Publish metrics\",\"default\":true},"
           "{\"key\":\"metricsPeriodS\",\"type\":\"number\",\"label\":\"Metrics period (s)\","
           "\"min\":1,\"max\":3600,\"default\":10}"
           "]}";
}

std::string IotApplet::configJson() const
{
    Config c = cfg_;
    if (state_ == embed::applet::State::Running) {
        auto& reg = embed::ServiceRegistry::instance();
        if (auto* ntp = reg.getService<NtpService>()) {
            c.ntpEnabled = ntp->enabled();
        }
        if (auto* log = reg.getService<LogService>()) {
            c.logsEnabled = log->uploadEnabled();
            c.logLevel = log->minLevel();
        }
        if (auto* metrics = reg.getService<embed::MetricsService>()) {
            c.metricsEnabled = metrics->collectEnabled();
            c.metricsPeriodS = metrics->intervalMs() / 1000u;
            if (c.metricsPeriodS < 1) {
                c.metricsPeriodS = 1;
            }
        }
    }
    char buf[192];
    std::snprintf(buf, sizeof(buf),
                  "{\"ntpEnabled\":%s,\"logsEnabled\":%s,\"logLevel\":\"%s\","
                  "\"metricsEnabled\":%s,\"metricsPeriodS\":%lu}",
                  c.ntpEnabled ? "true" : "false", c.logsEnabled ? "true" : "false",
                  levelName(c.logLevel), c.metricsEnabled ? "true" : "false",
                  static_cast<unsigned long>(c.metricsPeriodS));
    return buf;
}

esp_err_t IotApplet::setConfig(std::string_view json)
{
    if (json.empty()) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON* root = cJSON_ParseWithLength(json.data(), json.size());
    if (!root || !cJSON_IsObject(root)) {
        if (root) {
            cJSON_Delete(root);
        }
        return ESP_ERR_INVALID_ARG;
    }

    Config next = cfg_;
    bool any = false;
    const cJSON* it = nullptr;
    cJSON_ArrayForEach(it, root)
    {
        if (!it->string) {
            continue;
        }
        if (std::strcmp(it->string, "ntpEnabled") == 0) {
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.ntpEnabled = cJSON_IsTrue(it);
            any = true;
        } else if (std::strcmp(it->string, "logsEnabled") == 0) {
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.logsEnabled = cJSON_IsTrue(it);
            any = true;
        } else if (std::strcmp(it->string, "logLevel") == 0) {
            if (!cJSON_IsString(it) || !it->valuestring ||
                !parseLevel(it->valuestring, next.logLevel)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            any = true;
        } else if (std::strcmp(it->string, "metricsEnabled") == 0) {
            if (!cJSON_IsBool(it)) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.metricsEnabled = cJSON_IsTrue(it);
            any = true;
        } else if (std::strcmp(it->string, "metricsPeriodS") == 0) {
            if (!cJSON_IsNumber(it) || it->valueint < 1 || it->valueint > 3600) {
                cJSON_Delete(root);
                return ESP_ERR_INVALID_ARG;
            }
            next.metricsPeriodS = static_cast<uint32_t>(it->valueint);
            any = true;
        } else {
            cJSON_Delete(root);
            return ESP_ERR_NOT_SUPPORTED;
        }
    }
    cJSON_Delete(root);
    if (!any) {
        return ESP_ERR_INVALID_ARG;
    }

    cfg_ = next;
    const esp_err_t err = saveConfig();
    if (err != ESP_OK) {
        return err;
    }
    applyConfig();
    ESP_LOGI(TAG, "config ntp=%d logs=%d level=%s metrics=%d period=%lus",
             cfg_.ntpEnabled ? 1 : 0, cfg_.logsEnabled ? 1 : 0, levelName(cfg_.logLevel),
             cfg_.metricsEnabled ? 1 : 0, static_cast<unsigned long>(cfg_.metricsPeriodS));
    return ESP_OK;
}

void registerIotApplet(embed::applet::Runtime& rt)
{
    rt.registerFactory(std::make_unique<IotFactory>());
}

} // namespace cogitor::iot
